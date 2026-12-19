/**
 * @file ConcurrentInternal.hpp
 * @brief Internal bounded concurrency and HTTP session orchestration for Rix.
 *
 * @details
 * Implements the shared concurrent execution core used by the HTTP and HTTPS
 * servers. It coordinates connection admission, TLS negotiation when needed,
 * persistent HTTP sessions, streaming exchanges, handler work, cancellation,
 * deadlines, shutdown, and server statistics.
 *
 * The implementation includes coroutine-based session processing and a
 * completion gate that coordinates handler notifications with suspension.
 * Connection and handler capacity remain bounded by the supplied server
 * configuration and logical message-reservation limits.
 *
 * @par Lifetime and synchronization
 * Accepted sessions and handler work retain core ownership until retirement.
 * Shared state is coordinated using mutexes, atomics, and condition variables.
 * Cancellation is cooperative; shutdown may wait for admitted work to finish.
 *
 * @par Scope
 * This is a private implementation header, not a supported application API.
 *
 * @see HttpConcurrentServer
 * @see HttpsConcurrentServer
 * @see ConcurrentServerConfig
 * @see ServerStats
 */

#if !defined(RIX_CONCURRENT_INTERNAL_HPP)
#define RIX_CONCURRENT_INTERNAL_HPP

#include "ServerInternal.hpp"

#include <vix/concurrency/ExecutionResource.hpp>
#include <vix/network/Errors.hpp>
#include <vix/tls/Errors.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <coroutine>
#include <cstdint>
#include <exception>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rix::detail
{
  using AcceptorOptions = vix::http::ServerOptions;

  struct Detached
  {
    struct promise_type
    {
      Detached get_return_object() const noexcept
      {
        return {};
      }
      std::suspend_never initial_suspend() const noexcept
      {
        return {};
      }
      std::suspend_never final_suspend() const noexcept
      {
        return {};
      }
      void return_void() const noexcept
      {
      }
      void unhandled_exception() const noexcept
      {
        std::terminate();
      }
    };
  };

  // A Vix notification resumes only after the awaiter has installed its
  // registration. The shared gate handles completion during await_suspend.
  class HandlerAwaiter
  {
  public:
    explicit HandlerAwaiter(vix::concurrency::WorkHandle<vix::http::Response> work)
        : work_(std::move(work)), gate_(std::make_shared<Gate>())
    {
    }

    bool await_ready() const noexcept
    {
      return work_.ready();
    }

    bool await_suspend(std::coroutine_handle<> continuation)
    {
      auto gate = gate_;
      auto subscribed = work_.on_ready([gate]
                                       {
        std::coroutine_handle<> ready;
        {
          std::lock_guard lock(gate->mutex);
          gate->completed = true;
          ready = gate->committed ? gate->continuation : std::coroutine_handle<>{};
        }
        if (ready)
          ready.resume(); });
      if (!subscribed)
      {
        registration_error_.emplace(subscribed.error());
        return false;
      }
      auto subscription = subscribed.take();
      if (subscription.already_ready())
        return false;
      auto registration = subscription.take_registration();
      if (!registration)
      {
        registration_error_.emplace(registration.error());
        return false;
      }
      registration_.emplace(registration.take());
      bool suspend = false;
      {
        std::lock_guard lock(gate->mutex);
        if (!gate->completed)
        {
          gate->continuation = continuation;
          gate->committed = true;
          suspend = true;
        }
      }
      return suspend;
    }

    vix::Result<vix::Completion<vix::http::Response>> await_resume()
    {
      if (registration_error_)
        return *registration_error_;
      return work_.take_completion();
    }

  private:
    struct Gate
    {
      std::mutex mutex;
      std::coroutine_handle<> continuation{};
      bool committed{};
      bool completed{};
    };
    vix::concurrency::WorkHandle<vix::http::Response> work_;
    std::shared_ptr<Gate> gate_;
    std::optional<vix::concurrency::NotificationRegistration> registration_;
    std::optional<vix::Error> registration_error_;
  };

  template <typename Session, typename Admission>
  class ConcurrentCore final
      : public std::enable_shared_from_this<ConcurrentCore<Session, Admission>>
  {
  public:
    using Acceptor = std::function<vix::Result<vix::network::Operation<Admission>>(
        vix::network::Provider &, vix::network::TcpListener &, AcceptorOptions)>;
    using Negotiator = std::function<vix::Result<vix::network::Operation<Session>>(
        vix::network::Provider &, Admission &&, AcceptorOptions)>;

    ConcurrentCore(ConcurrentServerConfig config, vix::network::Provider &&provider,
                   vix::network::TcpListener &&listener,
                   vix::concurrency::ExecutionResource &&handlers, Acceptor acceptor,
                   Negotiator negotiator, std::size_t message_reservation,
                   std::size_t admission_capacity)
        : config_(std::move(config)), provider_(std::move(provider)),
          listener_(std::move(listener)), handlers_(std::move(handlers)),
          acceptor_(std::move(acceptor)), negotiator_(std::move(negotiator)),
          message_reservation_(message_reservation),
          admission_capacity_(admission_capacity)
    {
    }

    ~ConcurrentCore()
    {
      // The serve() frame retains this object until all sessions have retired.
      if (!cleanup_started_)
        (void)close_resources();
    }

    vix::Result<vix::network::Endpoint> local_endpoint() const
    {
      {
        std::lock_guard lock(mutex_);
        if (finished_)
          return vix::Error{server_stopped, "server is closed"};
      }
      return listener_.local_endpoint();
    }

    ServerStats stats() const
    {
      std::lock_guard lock(mutex_);
      auto snapshot = stats_;
      for (const auto &[id, slot] : slots_)
      {
        const auto activity = slot->activity();
        if (activity.handshaking)
          ++snapshot.pending_tls_handshakes;
        if (activity.pending_handler)
          ++snapshot.pending_handlers;
        if (activity.running_handler)
          ++snapshot.running_handlers;
      }
      return snapshot;
    }

    void request_stop() noexcept
    {
      close_admission();
      cancellation_requested_.store(true, std::memory_order_release);
      {
        std::lock_guard lock(mutex_);
        if (!cleanup_started_ && !finished_)
          stats_.lifecycle = ServerLifecycle::CancellationRequested;
      }
      (void)session_stop_source_.request_cancel();
      // WorkHandle cancellation is cooperative. Copy bounded slot ownership
      // outside the core lock: callbacks may retire slots synchronously.
      try
      {
        std::vector<std::shared_ptr<Slot>> active;
        {
          std::lock_guard lock(mutex_);
          active.reserve(slots_.size());
          for (const auto &[id, slot] : slots_)
            active.push_back(slot);
        }
        for (const auto &slot : active)
        {
          std::optional<vix::concurrency::WorkHandle<vix::http::Response>> work;
          {
            std::lock_guard lock(slot->mutex);
            work = slot->work;
          }
          if (work)
            (void)work->request_cancel();
        }
      }
      catch (...)
      {
        // Network cancellation still retires active I/O. A handler that was
        // already running must finish before resource shutdown in any case.
      }
      changed_.notify_all();
    }

    vix::Result<void> stop(std::uint32_t wait_ms)
    {
      request_stop();
      finish_before_serve();
      return wait_finished(wait_ms);
    }

    vix::Result<void> stop_gracefully(std::uint32_t grace_ms,
                                      std::uint32_t wait_ms)
    {
      if (grace_ms > 30000)
        return vix::Error{invalid_configuration,
                          "grace period must be at most 30000 ms"};
      close_admission();
      finish_before_serve();
      if (grace_ms != 0)
      {
        std::unique_lock lock(mutex_);
        if (!cleanup_started_ && !finished_ &&
            !cancellation_requested_.load(std::memory_order_acquire))
        {
          stats_.lifecycle = ServerLifecycle::Draining;
          changed_.wait_for(lock, std::chrono::milliseconds(grace_ms), [this]
                            { return finished_ || slots_.empty() ||
                                     cancellation_requested_.load(std::memory_order_acquire); });
        }
      }
      // Accepted work that did not drain in the grace period receives the
      // same cooperative cancellation policy as an immediate stop.
      bool drained;
      {
        std::lock_guard lock(mutex_);
        drained = slots_.empty() || finished_;
      }
      if (!drained)
        request_stop();
      return wait_finished(wait_ms);
    }

  private:
    void close_admission() noexcept
    {
      stopping_.store(true, std::memory_order_release);
      {
        std::lock_guard lock(mutex_);
        if (!cleanup_started_ && !finished_ &&
            !cancellation_requested_.load(std::memory_order_acquire) &&
            stats_.lifecycle != ServerLifecycle::Draining)
          stats_.lifecycle = ServerLifecycle::AdmissionClosed;
      }
      (void)accept_stop_source_.request_cancel();
      changed_.notify_all();
    }

    void finish_before_serve()
    {
      bool cleanup_idle = false;
      {
        std::lock_guard lock(mutex_);
        if (!started_ && !cleanup_started_)
        {
          cleanup_started_ = true;
          cleanup_idle = true;
        }
      }
      if (cleanup_idle)
      {
        auto error = close_resources();
        {
          std::lock_guard lock(mutex_);
          terminal_error_ = std::move(error);
          finished_ = true;
          stats_.lifecycle = ServerLifecycle::Stopped;
        }
        changed_.notify_all();
      }
    }

    vix::Result<void> wait_finished(std::uint32_t wait_ms)
    {
      std::unique_lock lock(mutex_);
      if (!changed_.wait_for(lock, std::chrono::milliseconds(wait_ms),
                             [this]
                             { return finished_; }))
      {
        stats_.lifecycle = ServerLifecycle::IncompleteShutdown;
        return vix::Error{shutdown_incomplete,
                          "server shutdown is still waiting for accepted handlers"};
      }
      if (terminal_error_)
        return *terminal_error_;
      return vix::Result<void>::success();
    }

  public:
    vix::Result<ServerStats> serve(ConcurrentHandler handler)
    {
      if (!handler)
        return vix::Error{invalid_handler, "server handler is empty"};
      std::shared_ptr<const ConcurrentHandler> owned;
      try
      {
        owned = std::make_shared<const ConcurrentHandler>(std::move(handler));
      }
      catch (...)
      {
        return vix::Error{vix::network::resource_exhausted,
                          "cannot allocate server handler"};
      }
      {
        std::lock_guard lock(mutex_);
        if (started_)
          return vix::Error{server_already_running, "server can serve only once"};
        if (stopping_.load(std::memory_order_acquire) || cleanup_started_)
          return vix::Error{server_stopped, "server is stopping"};
        started_ = true;
        handler_ = std::move(owned);
        stats_.lifecycle = ServerLifecycle::Running;
      }

      return serve_loop();
    }

    vix::Result<ServerStats> serve_stream(StreamingHandler handler)
    {
      if (!handler)
        return vix::Error{invalid_handler, "server stream handler is empty"};
      std::shared_ptr<const StreamingHandler> owned;
      try
      {
        owned = std::make_shared<const StreamingHandler>(std::move(handler));
      }
      catch (...)
      {
        return vix::Error{vix::network::resource_exhausted,
                          "cannot allocate stream handler"};
      }
      {
        std::lock_guard lock(mutex_);
        if (started_)
          return vix::Error{server_already_running, "server can serve only once"};
        if (stopping_.load(std::memory_order_acquire) || cleanup_started_)
          return vix::Error{server_stopped, "server is stopping"};
        auto stream_limits = config_.limits;
        stream_limits.request_body_bytes = config_.max_stream_request_bytes;
        stream_limits.response_body_bytes = config_.max_stream_response_bytes;
        stream_limits.total_decoded_message_bytes =
            config_.max_stream_request_bytes + config_.limits.header_bytes +
            config_.limits.start_line_bytes + config_.limits.trailer_bytes;
        stream_limits.serialized_message_bytes =
            stream_limits.total_decoded_message_bytes + 65536;
        const auto stream_reservation = std::max(message_reservation_,
                                                 std::size_t{131072} + 2 * config_.stream_chunk_bytes);
        auto stream_capacity = admission_capacity_;
        if (config_.max_reserved_message_bytes != 0)
          stream_capacity = std::min(stream_capacity,
                                     config_.max_reserved_message_bytes / stream_reservation);
        if (stream_capacity == 0)
          return vix::Error{invalid_configuration,
                            "message budget cannot admit one streaming connection"};
        stream_limits_ = stream_limits;
        message_reservation_ = stream_reservation;
        admission_capacity_ = stream_capacity;
        stream_handler_ = std::move(owned);
        streaming_mode_ = true;
        started_ = true;
        stats_.lifecycle = ServerLifecycle::Running;
      }
      return serve_loop();
    }

  private:
    vix::Result<ServerStats> serve_loop()
    {

      std::optional<vix::Error> fatal;
      for (;;)
      {
        {
          std::unique_lock lock(mutex_);
          changed_.wait(lock, [this]
                        { return stopping_.load(std::memory_order_acquire) ||
                                 slots_.size() < admission_capacity_; });
          if (stopping_.load(std::memory_order_acquire))
            break;
        }
        AcceptorOptions options;
        options.operation.cancellation = accept_stop_source_.token();
        options.limits = streaming_mode_ ? stream_limits_ : config_.limits;
        auto prepared = acceptor_(provider_, listener_, std::move(options));
        if (!prepared)
        {
          fatal = prepared.error();
          break;
        }
        auto observed = vix::network::run(provider_, prepared.take());
        if (!observed)
        {
          fatal = observed.error();
          break;
        }
        auto completion = observed.take();
        if (completion.status() == vix::CompletionStatus::Cancelled)
        {
          if (stopping_.load(std::memory_order_acquire))
            break;
          fatal = vix::Error{operation_cancelled,
                             "accept was cancelled without server stop"};
          break;
        }
        if (completion.status() == vix::CompletionStatus::Failure)
        {
          record_accept_failure(completion.error());
          if (stopping_.load(std::memory_order_acquire))
            break;
          const auto identity = completion.error().identity();
          if (identity == vix::network::provider_stopped ||
              identity == vix::network::operation_in_progress ||
              identity == vix::network::resource_exhausted)
          {
            fatal = completion.error();
            break;
          }
          // An isolated accept error must not stop other clients. A short
          // wait prevents a persistent platform error from spinning this loop.
          std::unique_lock lock(mutex_);
          changed_.wait_for(lock, std::chrono::milliseconds(10), [this]
                            { return stopping_.load(std::memory_order_acquire); });
          continue;
        }
        auto admission = completion.take();
        if (stopping_.load(std::memory_order_acquire))
        {
          (void)admission.close();
          break;
        }
        auto deadline = vix::Deadline::try_after(vix::MonotonicClock::now(),
                                                 vix::Duration::milliseconds(config_.operation_timeout_ms));
        if (!deadline)
        {
          (void)admission.close();
          fatal = vix::Error{invalid_configuration, "cannot establish session deadline"};
          break;
        }
        std::shared_ptr<Slot> slot;
        try
        {
          slot = std::make_shared<Slot>(next_id_++, *deadline);
        }
        catch (...)
        {
          (void)admission.close();
          fatal = vix::Error{vix::network::resource_exhausted,
                             "cannot allocate accepted session"};
          break;
        }
        try
        {
          std::lock_guard lock(mutex_);
          if (stopping_.load(std::memory_order_acquire))
          {
            (void)admission.close();
            break;
          }
          slots_.emplace(slot->id, slot);
          ++stats_.accepted;
          stats_.active = slots_.size();
          stats_.peak_active = std::max(stats_.peak_active, stats_.active);
          stats_.reserved_message_bytes += message_reservation_;
          stats_.peak_reserved_message_bytes = std::max(
              stats_.peak_reserved_message_bytes, stats_.reserved_message_bytes);
        }
        catch (...)
        {
          (void)admission.close();
          fatal = vix::Error{vix::network::resource_exhausted,
                             "cannot track accepted session"};
          break;
        }
        try
        {
          if constexpr (std::is_same_v<Admission, Session>)
            (void)process_session(this->shared_from_this(), slot, std::move(admission));
          else
            (void)process_negotiation(this->shared_from_this(), slot, std::move(admission));
        }
        catch (...)
        {
          // Coroutine allocation can fail before its frame owns the connection.
          retire(slot, vix::Error{vix::network::resource_exhausted,
                                  "cannot start accepted session"});
        }
      }

      if (fatal)
        request_stop();
      {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [this]
                      { return slots_.empty(); });
        cleanup_started_ = true;
        stats_.lifecycle = ServerLifecycle::Retiring;
      }
      auto cleanup_error = close_resources();
      {
        std::lock_guard lock(mutex_);
        terminal_error_ = fatal ? std::move(fatal) : std::move(cleanup_error);
        finished_ = true;
        stats_.lifecycle = ServerLifecycle::Stopped;
      }
      changed_.notify_all();
      if (terminal_error_)
        return *terminal_error_;
      return stats();
    }

  private:
    struct Slot
    {
      enum class Phase
      {
        Accepted,
        Handshaking,
        Receiving,
        HandlerQueued,
        Handling,
        Sending,
        Retired
      };
      enum class HandlerPhase
      {
        None,
        Pending,
        Running
      };
      struct Activity
      {
        bool handshaking{};
        bool pending_handler{};
        bool running_handler{};
      };
      Slot(std::uint64_t value, vix::Deadline limit) : id(value), deadline(limit)
      {
      }
      std::uint64_t id;
      vix::Deadline deadline;
      mutable std::mutex mutex;
      Phase phase{Phase::Accepted};
      HandlerPhase handler_phase{HandlerPhase::None};
      bool handler_started{};
      std::optional<vix::concurrency::WorkHandle<vix::http::Response>> work;

      Activity activity() const
      {
        std::lock_guard lock(mutex);
        return {phase == Phase::Handshaking,
                handler_phase == HandlerPhase::Pending,
                handler_phase == HandlerPhase::Running};
      }

      void handler_submitted()
      {
        std::lock_guard lock(mutex);
        if (!handler_started && phase != Phase::Retired)
          handler_phase = HandlerPhase::Pending;
      }

      void handler_running()
      {
        std::lock_guard lock(mutex);
        handler_started = true;
        handler_phase = HandlerPhase::Running;
        if (phase != Phase::Retired)
          phase = Phase::Handling;
      }

      void handler_finished()
      {
        std::lock_guard lock(mutex);
        handler_phase = HandlerPhase::None;
      }

      void enter(Phase next)
      {
        std::lock_guard lock(mutex);
        if (phase != Phase::Retired)
          phase = next;
      }
    };

    static Detached process_negotiation(std::shared_ptr<ConcurrentCore> owner,
                                        std::shared_ptr<Slot> slot, Admission connection)
    {
      try
      {
        slot->enter(Slot::Phase::Handshaking);
        AcceptorOptions options;
        options.operation = {owner->session_stop_source_.token(), slot->deadline};
        options.limits = owner->streaming_mode_ ? owner->stream_limits_
                                                : owner->config_.limits;
        auto prepared = owner->negotiator_(owner->provider_, std::move(connection),
                                           std::move(options));
        if (!prepared)
        {
          (void)connection.close();
          owner->retire(slot, prepared.error());
          co_return;
        }
        auto negotiated = co_await prepared.take();
        if (negotiated.status() != vix::CompletionStatus::Success)
        {
          owner->retire(slot, negotiated.status() == vix::CompletionStatus::Cancelled
                                  ? vix::Error{operation_cancelled, "TLS handshake was cancelled"}
                                  : negotiated.error());
          co_return;
        }
        if (owner->cancellation_requested_.load(std::memory_order_acquire))
        {
          auto session = negotiated.take();
          session.close();
          owner->retire(slot, vix::Error{operation_cancelled,
                                         "server stopped during TLS handshake"});
          co_return;
        }
        (void)process_session(owner, slot, negotiated.take());
      }
      catch (const std::exception &exception)
      {
        (void)connection.close();
        owner->retire(slot, vix::Error{vix::network::resource_exhausted,
                                       exception.what()});
      }
      catch (...)
      {
        (void)connection.close();
        owner->retire(slot, vix::Error{vix::network::resource_exhausted,
                                       "unexpected TLS session orchestration exception"});
      }
    }

    static Detached process_session(std::shared_ptr<ConcurrentCore> owner,
                                    std::shared_ptr<Slot> slot, Session session)
    {
      if (owner->streaming_mode_)
      {
        (void)process_stream_session(std::move(owner), std::move(slot),
                                     std::move(session));
        co_return;
      }
      try
      {
        std::size_t exchanges = 0;
        for (;;)
        {
          if (exchanges != 0 && owner->stopping_.load(std::memory_order_acquire))
          {
            session.close();
            owner->retire(slot, std::nullopt);
            co_return;
          }
          const auto request_deadline = exchanges == 0
                                            ? std::optional<vix::Deadline>{slot->deadline}
                                            : vix::Deadline::try_after(vix::MonotonicClock::now(),
                                                                       vix::Duration::milliseconds(owner->config_.operation_timeout_ms));
          if (!request_deadline)
          {
            session.close();
            owner->retire(slot, vix::Error{invalid_configuration,
                                           "cannot establish receive deadline"});
            co_return;
          }
          std::optional<vix::Deadline> idle_deadline;
          if (exchanges != 0)
            idle_deadline = vix::Deadline::try_after(vix::MonotonicClock::now(),
                                                     vix::Duration::milliseconds(owner->config_.idle_timeout_ms));
          if (exchanges != 0 && !idle_deadline)
          {
            session.close();
            owner->retire(slot, vix::Error{invalid_configuration,
                                           "cannot establish idle deadline"});
            co_return;
          }
          vix::network::OperationOptions receive_options{
              owner->session_stop_source_.token(), *request_deadline};
          slot->enter(Slot::Phase::Receiving);
          auto prepared = session.receive_request(receive_options, idle_deadline);
          if (!prepared)
          {
            session.close();
            owner->retire(slot, prepared.error());
            co_return;
          }
          auto received = co_await prepared.take();
          if (received.status() != vix::CompletionStatus::Success)
          {
            session.close();
            if (exchanges != 0 && received.status() == vix::CompletionStatus::Failure &&
                received.error().identity() == vix::network::peer_closed)
              owner->retire(slot, std::nullopt);
            else
              owner->retire(slot, received.status() == vix::CompletionStatus::Cancelled
                                      ? vix::Error{operation_cancelled, "session receive was cancelled"}
                                      : received.error());
            co_return;
          }
          auto request = received.take();
          {
            std::lock_guard lock(owner->mutex_);
            ++owner->stats_.requests_received;
          }
          if (owner->cancellation_requested_.load(std::memory_order_acquire))
          {
            session.close();
            owner->retire(slot, vix::Error{operation_cancelled,
                                           "server stopped before handler submission"});
            co_return;
          }
          const auto exchange_deadline = exchanges == 0
                                             ? std::optional<vix::Deadline>{slot->deadline}
                                             : vix::Deadline::try_after(vix::MonotonicClock::now(),
                                                                        vix::Duration::milliseconds(owner->config_.operation_timeout_ms));
          if (!exchange_deadline)
          {
            session.close();
            owner->retire(slot, vix::Error{invalid_configuration,
                                           "cannot establish exchange deadline"});
            co_return;
          }
          slot->enter(Slot::Phase::HandlerQueued);
          auto submitted = owner->handlers_.submit(
              vix::concurrency::WorkOptions{*exchange_deadline},
              [handler = owner->handler_, slot, request = std::move(request)](vix::concurrency::WorkContext &context) mutable -> vix::Result<vix::http::Response>
              {
                slot->handler_running();
                struct Finished
                {
                  std::shared_ptr<Slot> owner;
                  ~Finished()
                  {
                    owner->handler_finished();
                  }
                } finished{slot};
                if (context.stop_requested())
                  return vix::Error{operation_cancelled,
                                    "handler was cancelled before execution"};
                return (*handler)(request, context.cancellation_token());
              });
          if (!submitted)
          {
            owner->record_handler_rejection();
            session.close();
            owner->retire(slot, submitted.error());
            co_return;
          }
          auto work = submitted.take();
          slot->handler_submitted();
          {
            std::lock_guard lock(slot->mutex);
            slot->work = work;
          }
          if (owner->cancellation_requested_.load(std::memory_order_acquire))
            (void)work.request_cancel();
          auto handled = co_await HandlerAwaiter{std::move(work)};
          {
            std::lock_guard lock(slot->mutex);
            slot->work.reset();
          }
          if (!handled)
          {
            session.close();
            owner->retire(slot, handled.error());
            co_return;
          }
          auto outcome = handled.take();
          if (outcome.status() != vix::CompletionStatus::Success)
          {
            session.close();
            owner->retire(slot, outcome.status() == vix::CompletionStatus::Cancelled
                                    ? vix::Error{operation_cancelled, "handler was cancelled"}
                                    : outcome.error());
            co_return;
          }
          auto response = outcome.take();
          const bool close_after = !owner->config_.keep_alive ||
                                   exchanges + 1 >= owner->config_.max_requests_per_connection ||
                                   owner->stopping_.load(std::memory_order_acquire);
          vix::network::OperationOptions send_options{
              owner->session_stop_source_.token(), *exchange_deadline};
          slot->enter(Slot::Phase::Sending);
          auto send = session.send_response(response, send_options, close_after);
          if (!send)
          {
            session.close();
            owner->retire(slot, send.error());
            co_return;
          }
          auto sent = co_await send.take();
          if (sent.status() != vix::CompletionStatus::Success)
          {
            session.close();
            owner->retire(slot, sent.status() == vix::CompletionStatus::Cancelled
                                    ? vix::Error{operation_cancelled, "session response was cancelled"}
                                    : sent.error());
            co_return;
          }
          {
            std::lock_guard lock(owner->mutex_);
            ++owner->stats_.requests_completed;
          }
          ++exchanges;
          if (close_after || !session.ready_for_request() ||
              owner->stopping_.load(std::memory_order_acquire))
          {
            session.close();
            owner->retire(slot, std::nullopt);
            co_return;
          }
        }
      }
      catch (const std::exception &exception)
      {
        session.close();
        owner->retire(slot, vix::Error{vix::network::resource_exhausted,
                                       exception.what()});
      }
      catch (...)
      {
        session.close();
        owner->retire(slot, vix::Error{vix::network::resource_exhausted,
                                       "unexpected session orchestration exception"});
      }
    }

    static Detached process_stream_session(std::shared_ptr<ConcurrentCore> owner,
                                           std::shared_ptr<Slot> slot,
                                           Session session)
    {
      try
      {
        auto connection = std::make_shared<Session>(std::move(session));
        std::size_t exchanges = 0;
        for (;;)
        {
          if (exchanges != 0 && owner->stopping_.load(std::memory_order_acquire))
          {
            connection->close();
            owner->retire(slot, std::nullopt);
            co_return;
          }
          const auto request_deadline = exchanges == 0
                                            ? std::optional<vix::Deadline>{slot->deadline}
                                            : vix::Deadline::try_after(vix::MonotonicClock::now(),
                                                                       vix::Duration::milliseconds(owner->config_.operation_timeout_ms));
          const auto idle_deadline = exchanges == 0
                                         ? std::optional<vix::Deadline>{}
                                         : vix::Deadline::try_after(vix::MonotonicClock::now(),
                                                                    vix::Duration::milliseconds(owner->config_.idle_timeout_ms));
          if (!request_deadline || (exchanges != 0 && !idle_deadline))
          {
            connection->close();
            owner->retire(slot, vix::Error{invalid_configuration,
                                           "cannot establish stream deadline"});
            co_return;
          }
          slot->enter(Slot::Phase::Receiving);
          auto prepared = connection->receive_request_head(
              {owner->session_stop_source_.token(), *request_deadline},
              idle_deadline);
          if (!prepared)
          {
            connection->close();
            owner->retire(slot, prepared.error());
            co_return;
          }
          auto received = co_await prepared.take();
          if (received.status() != vix::CompletionStatus::Success)
          {
            connection->close();
            if (exchanges != 0 && received.status() == vix::CompletionStatus::Failure &&
                received.error().identity() == vix::network::peer_closed)
              owner->retire(slot, std::nullopt);
            else
              owner->retire(slot, received.status() == vix::CompletionStatus::Cancelled
                                      ? vix::Error{operation_cancelled, "stream receive was cancelled"}
                                      : received.error());
            co_return;
          }
          auto head = received.take();
          {
            std::lock_guard lock(owner->mutex_);
            ++owner->stats_.requests_received;
          }
          const auto exchange_deadline = exchanges == 0
                                             ? request_deadline
                                             : vix::Deadline::try_after(vix::MonotonicClock::now(),
                                                                        vix::Duration::milliseconds(owner->config_.operation_timeout_ms));
          if (!exchange_deadline)
          {
            connection->close();
            owner->retire(slot, vix::Error{invalid_configuration,
                                           "cannot establish stream execution deadline"});
            co_return;
          }
          const bool close_after = !owner->config_.keep_alive ||
                                   exchanges + 1 >= owner->config_.max_requests_per_connection ||
                                   owner->stopping_.load(std::memory_order_acquire);
          auto exchange = std::make_shared<StreamExchange>(
              owner->provider_, connection, owner->session_stop_source_.token(),
              *exchange_deadline, owner->config_.stream_chunk_bytes, close_after);
          slot->enter(Slot::Phase::HandlerQueued);
          auto submitted = owner->handlers_.submit(
              vix::concurrency::WorkOptions{*exchange_deadline},
              [handler = owner->stream_handler_, slot, head = std::move(head), exchange](vix::concurrency::WorkContext &context) mutable
                  -> vix::Result<vix::http::Response>
              {
                slot->handler_running();
                struct Finished
                {
                  std::shared_ptr<Slot> owner;
                  ~Finished()
                  {
                    owner->handler_finished();
                  }
                } finished{slot};
                if (context.stop_requested())
                  return vix::Error{operation_cancelled,
                                    "stream handler was cancelled before execution"};
                auto handled = (*handler)(head, *exchange,
                                          context.cancellation_token());
                if (!handled)
                  return handled.error();
                if (!exchange->finished())
                  return vix::Error{vix::http::invalid_session_state,
                                    "stream handler returned without finishing response"};
                return vix::http::Response{};
              });
          if (!submitted)
          {
            owner->record_handler_rejection();
            connection->close();
            owner->retire(slot, submitted.error());
            co_return;
          }
          auto work = submitted.take();
          slot->handler_submitted();
          {
            std::lock_guard lock(slot->mutex);
            slot->work = work;
          }
          if (owner->cancellation_requested_.load(std::memory_order_acquire))
            (void)work.request_cancel();
          auto handled = co_await HandlerAwaiter{std::move(work)};
          {
            std::lock_guard lock(slot->mutex);
            slot->work.reset();
          }
          if (!handled)
          {
            connection->close();
            owner->retire(slot, handled.error());
            co_return;
          }
          auto outcome = handled.take();
          if (outcome.status() != vix::CompletionStatus::Success)
          {
            connection->close();
            owner->retire(slot, outcome.status() == vix::CompletionStatus::Cancelled
                                    ? vix::Error{operation_cancelled, "stream handler was cancelled"}
                                    : outcome.error());
            co_return;
          }
          {
            std::lock_guard lock(owner->mutex_);
            ++owner->stats_.requests_completed;
          }
          ++exchanges;
          if (close_after || !connection->ready_for_request() ||
              owner->stopping_.load(std::memory_order_acquire))
          {
            connection->close();
            owner->retire(slot, std::nullopt);
            co_return;
          }
        }
      }
      catch (const std::exception &exception)
      {
        session.close();
        owner->retire(slot, vix::Error{vix::network::resource_exhausted,
                                       exception.what()});
      }
      catch (...)
      {
        session.close();
        owner->retire(slot, vix::Error{vix::network::resource_exhausted,
                                       "unexpected streaming orchestration exception"});
      }
    }

    void count_rejection_or_deadline(const vix::Error &error)
    {
      const auto identity = error.identity();
      if (identity == vix::http::message_too_large ||
          identity == vix::concurrency::errors::capacity_exhausted ||
          identity == vix::concurrency::errors::notification_capacity_exhausted ||
          identity == vix::tls::resource_limit)
        ++stats_.resource_limit_rejections;
      if (identity == vix::network::timed_out ||
          identity == vix::concurrency::errors::deadline_expired)
        ++stats_.deadline_expirations;
    }

    void record_accept_failure(const vix::Error &error)
    {
      std::lock_guard lock(mutex_);
      ++stats_.accept_failures;
      count_rejection_or_deadline(error);
      stats_.last_error = error;
    }

    void record_handler_rejection()
    {
      std::lock_guard lock(mutex_);
      ++stats_.handler_rejections;
    }

    void retire(const std::shared_ptr<Slot> &slot, std::optional<vix::Error> error)
    {
      {
        std::lock_guard lock(mutex_);
        if (slots_.erase(slot->id) == 0)
          return;
        slot->enter(Slot::Phase::Retired);
        stats_.active = slots_.size();
        stats_.reserved_message_bytes -= message_reservation_;
        if (!error)
          ++stats_.completed;
        else if (error->identity() == operation_cancelled)
          ++stats_.cancelled;
        else
          ++stats_.failed;
        if (error)
          count_rejection_or_deadline(*error);
        if (error)
          stats_.last_error = std::move(error);
      }
      changed_.notify_all();
    }

    std::optional<vix::Error> close_resources()
    {
      std::optional<vix::Error> first;
      auto workers = handlers_.shutdown();
      if (!workers)
        first = workers.error();
      auto listener = listener_.close();
      if (!listener && !first)
        first = listener.error();
      auto provider = provider_.shutdown();
      if (!provider && !first)
        first = provider.error();
      return first;
    }

    ConcurrentServerConfig config_;
    vix::network::Provider provider_;
    vix::network::TcpListener listener_;
    vix::concurrency::ExecutionResource handlers_;
    Acceptor acceptor_;
    Negotiator negotiator_;
    std::size_t message_reservation_{};
    std::size_t admission_capacity_{};
    vix::CancellationSource accept_stop_source_;
    vix::CancellationSource session_stop_source_;
    std::shared_ptr<const ConcurrentHandler> handler_;
    std::shared_ptr<const StreamingHandler> stream_handler_;
    vix::http::Limits stream_limits_{};
    bool streaming_mode_{};
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::unordered_map<std::uint64_t, std::shared_ptr<Slot>> slots_;
    ServerStats stats_;
    std::optional<vix::Error> terminal_error_;
    std::atomic<bool> stopping_{false};
    std::atomic<bool> cancellation_requested_{false};
    std::uint64_t next_id_{1};
    bool started_{};
    bool cleanup_started_{};
    bool finished_{};
  };

  inline vix::Result<void> validate_concurrent_config(const ConcurrentServerConfig &config)
  {
    if (config.max_active_connections == 0 || config.max_active_connections > 1024 ||
        config.handler_workers == 0 || config.handler_workers > 64 ||
        config.pending_handlers > 1024)
      return vix::Error{invalid_configuration, "invalid connection or handler capacity"};
    if (config.operation_timeout_ms == 0 || config.operation_timeout_ms > 30000)
      return vix::Error{invalid_configuration, "operation timeout must be 1..30000 ms"};
    if (config.idle_timeout_ms == 0 || config.idle_timeout_ms > 30000 ||
        config.max_requests_per_connection == 0 ||
        config.max_requests_per_connection > 10000)
      return vix::Error{invalid_configuration,
                        "invalid persistent-session timeout or request count"};
    constexpr std::size_t maximum_stream_body = 1024ULL * 1024ULL * 1024ULL;
    if (config.max_stream_request_bytes == 0 ||
        config.max_stream_request_bytes > maximum_stream_body ||
        config.max_stream_response_bytes == 0 ||
        config.max_stream_response_bytes > maximum_stream_body ||
        config.stream_chunk_bytes == 0 || config.stream_chunk_bytes > 16384)
      return vix::Error{invalid_configuration,
                        "invalid streaming body or chunk capacity"};
    auto limits = validate_message_limits(config.limits);
    if (!limits)
      return limits.error();
    const auto decoded = config.limits.total_decoded_message_bytes;
    const auto serialized = config.limits.serialized_message_bytes;
    if (decoded > std::numeric_limits<std::size_t>::max() - serialized)
      return vix::Error{invalid_configuration, "message reservation overflows"};
    const auto per_connection = decoded + serialized;
    if (config.max_active_connections >
        std::numeric_limits<std::size_t>::max() / per_connection)
      return vix::Error{invalid_configuration, "aggregate message reservation overflows"};
    if (config.max_reserved_message_bytes != 0 &&
        config.max_reserved_message_bytes < per_connection)
      return vix::Error{invalid_configuration,
                        "message budget cannot reserve one connection"};
    return vix::Result<void>::success();
  }

  template <typename Session, typename Admission = Session>
  vix::Result<std::shared_ptr<ConcurrentCore<Session, Admission>>>
  make_concurrent_core(ConcurrentServerConfig config,
                       typename ConcurrentCore<Session, Admission>::Acceptor acceptor,
                       typename ConcurrentCore<Session, Admission>::Negotiator negotiator = {})
  {
    auto valid = validate_concurrent_config(config);
    if (!valid)
      return valid.error();
    const auto reservation = config.limits.total_decoded_message_bytes +
                             config.limits.serialized_message_bytes;
    const auto budget = config.max_reserved_message_bytes == 0
                            ? config.max_active_connections * reservation
                            : config.max_reserved_message_bytes;
    const auto admission_capacity = std::min(config.max_active_connections,
                                             budget / reservation);
    auto handlers = vix::concurrency::ExecutionResource::create(
        {config.handler_workers, config.pending_handlers});
    if (!handlers)
      return handlers.error();
    auto opened = open_listener(config, false);
    if (!opened)
    {
      (void)handlers.value().shutdown();
      return opened.error();
    }
    auto resources = opened.take();
    try
    {
      return std::make_shared<ConcurrentCore<Session, Admission>>(
          std::move(config), std::move(resources.provider),
          std::move(resources.listener), handlers.take(), std::move(acceptor),
          std::move(negotiator), reservation, admission_capacity);
    }
    catch (...)
    {
      (void)resources.listener.close();
      (void)resources.provider.shutdown();
      (void)handlers.value().shutdown();
      return vix::Error{vix::network::resource_exhausted,
                        "cannot allocate concurrent server"};
    }
  }
}

#endif // RIX_CONCURRENT_INTERNAL_HPP
