/**
 * @file HttpsServer.cpp
 * @brief Sequential HTTPS server execution and TLS resource management for Rix.
 *
 * @details
 * Implements the HttpsServer interface using the networking,
 * HTTP, and TLS facilities provided by Vix.
 *
 * This file provides:
 * - Sequential HTTPS server initialization.
 * - TLS server configuration and validation.
 * - TCP listener and network provider ownership.
 * - Move construction and resource ownership transfer.
 * - HTTPS request-response exchange processing.
 * - Cancellation and operation deadline integration.
 * - Listening endpoint inspection.
 * - Explicit server shutdown and resource cleanup.
 *
 * @par TLS initialization
 * TLS configuration is created and validated before
 * the TCP listener is opened.
 *
 * HTTPS exchanges use Vix's authenticated TLS server
 * composition for secure HTTP communication.
 *
 * @par Execution model
 * HttpsServer processes one HTTPS request-response
 * exchange at a time through serve_one().
 *
 * It does not provide an internal concurrent handler pool.
 *
 * @par Resource management
 * The server owns its network provider, TCP listener,
 * server configuration, and TLS server configuration.
 *
 * Move construction transfers resource ownership and
 * marks the source instance inactive.
 *
 * The destructor attempts to close active resources.
 *
 * @par Error handling
 * TLS initialization, request processing, and shutdown
 * return errors through vix::Result<T>.
 *
 * Invalid handlers, stopped servers, TLS failures,
 * network failures, and operation errors are reported
 * through the appropriate error identities.
 *
 * @par Security
 * HTTPS transport security relies on the supplied Vix
 * TLS server configuration.
 *
 * Applications remain responsible for authentication,
 * authorization, and request validation.
 *
 * @see HttpsServer
 * @see ServerConfig
 * @see Handler
 * @see HttpsConcurrentServer
 */

#include <rix/HttpsServer.hpp>

#include "ServerInternal.hpp"

#include <vix/http/Https.hpp>

#include <utility>

namespace rix
{
  HttpsServer::HttpsServer(
      vix::network::Provider &&provider,
      vix::network::TcpListener &&listener,
      ServerConfig &&config,
      vix::tls::TlsServerConfig &&tls)
      : provider_(std::move(provider)),
        listener_(std::move(listener)),
        config_(std::move(config)),
        tls_(std::move(tls))
  {
  }

  HttpsServer::HttpsServer(HttpsServer &&other) noexcept
      : provider_(std::move(other.provider_)),
        listener_(std::move(other.listener_)),
        config_(std::move(other.config_)),
        tls_(std::move(other.tls_)),
        active_(std::exchange(other.active_, false))
  {
  }

  HttpsServer::~HttpsServer()
  {
    if (active_)
      (void)close();
  }

  vix::Result<HttpsServer> HttpsServer::start(
      ServerConfig config,
      vix::tls::TlsServerOptions tls_options)
  {
    auto tls = vix::tls::TlsServerConfig::create(
        std::move(tls_options));

    if (!tls)
      return tls.error();

    auto opened = detail::open_listener(config);

    if (!opened)
      return opened.error();

    auto resources = opened.take();

    return HttpsServer{
        std::move(resources.provider),
        std::move(resources.listener),
        std::move(config),
        tls.take()};
  }

  vix::Result<vix::network::Endpoint>
  HttpsServer::local_endpoint() const
  {
    if (!active_)
      return vix::Error{
          server_stopped,
          "HTTPS server is closed"};

    return listener_.local_endpoint();
  }

  vix::Result<void> HttpsServer::serve_one(
      const Handler &handler,
      vix::CancellationToken cancellation)
  {
    if (!active_)
      return vix::Error{
          server_stopped,
          "HTTPS server is closed"};

    if (!handler)
      return vix::Error{
          invalid_handler,
          "server handler is empty"};

    auto options = detail::operation_options(
        config_,
        std::move(cancellation));

    if (!options)
      return options.error();

    vix::http::ServerOptions server_options;

    server_options.operation = options.value();
    server_options.limits = config_.limits;

    return detail::serve_exchange(
        provider_,
        vix::http::https_accept(
            provider_,
            listener_,
            tls_,
            std::move(server_options)),
        handler,
        options.take());
  }

  vix::Result<void> HttpsServer::close()
  {
    if (!active_)
      return vix::Result<void>::success();

    auto listener_closed = listener_.close();

    if (!listener_closed)
      return listener_closed.error();

    auto provider_closed = provider_.shutdown();

    if (!provider_closed)
      return provider_closed.error();

    active_ = false;

    return vix::Result<void>::success();
  }

} // namespace rix
