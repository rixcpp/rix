#include <rix/Stream.hpp>
#include <rix/Server.hpp>

#include <utility>

namespace rix
{
  namespace
  {
    vix::network::OperationOptions options_for(
        vix::CancellationToken token, vix::Deadline deadline)
    {
      return {std::move(token), deadline};
    }

    vix::Result<void> complete_void(
        vix::network::Provider &provider,
        vix::network::Operation<void> operation)
    {
      auto observed = vix::network::run(provider, std::move(operation));
      if (!observed) return observed.error();
      auto terminal = observed.take();
      if (terminal.status() == vix::CompletionStatus::Cancelled)
        return vix::Error{operation_cancelled, "stream operation was cancelled"};
      if (terminal.status() == vix::CompletionStatus::Failure)
        return terminal.error();
      return vix::Result<void>::success();
    }
  }

  StreamExchange::StreamExchange(
      vix::network::Provider &provider,
      std::shared_ptr<vix::http::PersistentServerSession> session,
      vix::CancellationToken cancellation, vix::Deadline deadline,
      std::size_t max_chunk_bytes, bool close_after_response)
      : provider_(&provider), session_(std::move(session)),
        cancellation_(std::move(cancellation)), deadline_(deadline),
        max_chunk_bytes_(max_chunk_bytes),
        close_after_response_(close_after_response) {}

  vix::Result<vix::http::StreamBodyChunk>
  StreamExchange::read_body(std::span<std::byte> buffer)
  {
    if (buffer.empty() || buffer.size() > max_chunk_bytes_)
      return vix::Error{invalid_configuration,
                        "stream read chunk exceeds configured size"};
    auto prepared = session_->read_request_body(
        buffer, options_for(cancellation_, deadline_));
    if (!prepared) return prepared.error();
    auto observed = vix::network::run(*provider_, prepared.take());
    if (!observed) return observed.error();
    auto terminal = observed.take();
    if (terminal.status() == vix::CompletionStatus::Cancelled)
      return vix::Error{operation_cancelled, "request stream was cancelled"};
    if (terminal.status() == vix::CompletionStatus::Failure)
      return terminal.error();
    auto chunk = terminal.take();
    if (chunk.end) request_complete_ = true;
    return chunk;
  }

  vix::Result<void> StreamExchange::begin_response(
      const vix::http::Response &head,
      std::optional<std::uint64_t> body_length)
  {
    auto prepared = session_->begin_response(
        head, body_length, options_for(cancellation_, deadline_),
        close_after_response_);
    if (!prepared) return prepared.error();
    return complete_void(*provider_, prepared.take());
  }

  vix::Result<void> StreamExchange::write_body(std::span<const std::byte> body)
  {
    if (body.empty() || body.size() > max_chunk_bytes_)
      return vix::Error{invalid_configuration,
                        "stream write chunk exceeds configured size"};
    auto prepared = session_->write_response_body(
        body, options_for(cancellation_, deadline_));
    if (!prepared) return prepared.error();
    return complete_void(*provider_, prepared.take());
  }

  vix::Result<void> StreamExchange::finish_response()
  {
    auto prepared = session_->finish_response(
        options_for(cancellation_, deadline_));
    if (!prepared) return prepared.error();
    auto finished = complete_void(*provider_, prepared.take());
    if (finished) finished_ = true;
    return finished;
  }

  vix::Result<bool> StreamExchange::try_send_buffered_response(
      const vix::http::Response &response)
  {
    auto prepared = session_->send_response(
        response, options_for(cancellation_, deadline_), close_after_response_);
    if (!prepared)
    {
      if (prepared.error().identity() == vix::http::message_too_large)
        return false;
      return prepared.error();
    }
    auto sent = complete_void(*provider_, prepared.take());
    if (!sent) return sent.error();
    finished_ = true;
    return true;
  }
}
