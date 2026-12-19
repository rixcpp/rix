/**
 * @file ConcurrentHttpsServer.cpp
 * @brief Concurrent HTTPS server execution and TLS lifecycle management for Rix.
 *
 * @details
 * Implements the public HttpsConcurrentServer interface using
 * the internal concurrent execution infrastructure of Rix
 * and the TLS facilities provided by Vix.
 *
 * The implementation combines TCP connection admission,
 * TLS negotiation, persistent HTTP sessions, and bounded
 * concurrent request processing.
 *
 * This file provides:
 * - Concurrent HTTPS server initialization.
 * - TLS server configuration and validation.
 * - TCP connection acceptance.
 * - TLS handshake and persistent HTTPS session creation.
 * - Standard and cancellation-aware handler execution.
 * - Streaming HTTP request and response processing.
 * - Cooperative server shutdown.
 * - Graceful shutdown with bounded waiting.
 * - Runtime server statistics.
 *
 * @par TLS negotiation
 * TLS configuration is initialized before the concurrent
 * server core is created.
 *
 * Incoming TCP connections are accepted first, then passed
 * to the Vix HTTPS handshake operation.
 *
 * Accepted connections remain subject to the concurrent
 * server's resource limits during TLS negotiation.
 *
 * @par Concurrency
 * Request processing is delegated to ConcurrentCore,
 * which coordinates connection admission, handler execution,
 * cancellation, and session retirement.
 *
 * Standard HTTP handlers are adapted to the cancellation-aware
 * handler interface used by the concurrent execution core.
 *
 * @par Resource management
 * The server retains shared ownership of its concurrent core.
 *
 * TCP connections, TLS sessions, handler capacity, and
 * message reservations are managed by the underlying
 * execution infrastructure.
 *
 * @par Shutdown
 * Shutdown operations are delegated to ConcurrentCore.
 *
 * Cancellation is cooperative, and active operations may
 * require additional time to complete before resources
 * can be released.
 *
 * @par Error handling
 * Initialization and execution operations return
 * vix::Result<T>.
 *
 * TLS configuration failures, invalid handlers, resource
 * exhaustion, and server execution failures are propagated
 * through the corresponding Vix or Rix error identities.
 *
 * @par Security
 * HTTPS communication relies on Vix TLS facilities.
 *
 * TLS protects the transport connection but does not
 * replace application-level authentication, authorization,
 * or request validation.
 *
 * @see HttpsConcurrentServer
 * @see ConcurrentServerConfig
 * @see ConcurrentHandler
 * @see StreamingHandler
 * @see ServerStats
 */

#include <rix/HttpsServer.hpp>

#include "ConcurrentInternal.hpp"

#include <utility>

namespace rix
{
  using Core = detail::ConcurrentCore<
      vix::http::PersistentServerSession,
      vix::network::TcpConnection>;

  HttpsConcurrentServer::HttpsConcurrentServer(
      std::shared_ptr<Core> core)
      : core_(std::move(core))
  {
  }

  vix::Result<HttpsConcurrentServer>
  HttpsConcurrentServer::start(
      ConcurrentServerConfig config,
      vix::tls::TlsServerOptions tls_options)
  {
    auto tls = vix::tls::TlsServerConfig::create(
        std::move(tls_options));

    if (!tls)
      return tls.error();

    auto created = detail::make_concurrent_core<
        vix::http::PersistentServerSession,
        vix::network::TcpConnection>(
        std::move(config),
        [](
            vix::network::Provider &,
            vix::network::TcpListener &listener,
            vix::http::ServerOptions options)
        {
          return listener.accept(
              std::move(options.operation));
        },
        [configured = tls.take()](
            vix::network::Provider &provider,
            vix::network::TcpConnection &&connection,
            vix::http::ServerOptions options)
        {
          return vix::http::https_handshake_persistent(
              provider,
              std::move(connection),
              configured,
              std::move(options));
        });

    if (!created)
      return created.error();

    return HttpsConcurrentServer{created.take()};
  }

  vix::Result<vix::network::Endpoint>
  HttpsConcurrentServer::local_endpoint() const
  {
    return core_->local_endpoint();
  }

  vix::Result<ServerStats>
  HttpsConcurrentServer::serve(Handler handler)
  {
    if (!handler)
      return vix::Error{
          invalid_handler,
          "server handler is empty"};

    try
    {
      return serve(
          ConcurrentHandler{
              [owned = std::move(handler)](
                  const vix::http::Request &request,
                  vix::CancellationToken)
              {
                return owned(request);
              }});
    }
    catch (...)
    {
      return vix::Error{
          vix::network::resource_exhausted,
          "cannot allocate concurrent handler"};
    }
  }

  vix::Result<ServerStats>
  HttpsConcurrentServer::serve(ConcurrentHandler handler)
  {
    return core_->serve(std::move(handler));
  }

  vix::Result<ServerStats>
  HttpsConcurrentServer::serve_stream(StreamingHandler handler)
  {
    return core_->serve_stream(std::move(handler));
  }

  void HttpsConcurrentServer::request_stop() noexcept
  {
    core_->request_stop();
  }

  vix::Result<void>
  HttpsConcurrentServer::stop(std::uint32_t wait_ms)
  {
    return core_->stop(wait_ms);
  }

  vix::Result<void>
  HttpsConcurrentServer::stop_gracefully(
      std::uint32_t grace_ms,
      std::uint32_t wait_ms)
  {
    return core_->stop_gracefully(
        grace_ms,
        wait_ms);
  }

  ServerStats HttpsConcurrentServer::stats() const
  {
    return core_->stats();
  }

} // namespace rix
