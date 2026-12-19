/**
 * @file HttpServer.cpp
 * @brief Sequential HTTP server execution and resource management for Rix.
 *
 * @details
 * Implements the HttpServer interface using the networking
 * and HTTP facilities provided by Vix.
 *
 * This file provides:
 * - Sequential HTTP server initialization.
 * - TCP listener and network provider ownership.
 * - Move construction and resource ownership transfer.
 * - HTTP request-response exchange processing.
 * - Cancellation and operation deadline integration.
 * - Listening endpoint inspection.
 * - Explicit server shutdown and resource cleanup.
 *
 * @par Execution model
 * HttpServer processes one HTTP request-response exchange
 * at a time through serve_one().
 *
 * The server is thread-affine. Creation, request processing,
 * and shutdown must occur on the same thread.
 *
 * @par Resource management
 * The server owns its network provider, TCP listener,
 * and server configuration.
 *
 * Move construction transfers resource ownership and
 * marks the source instance inactive.
 *
 * The destructor attempts to close active resources.
 *
 * @par Error handling
 * Initialization, request processing, and shutdown return
 * errors through vix::Result<T>.
 *
 * Invalid handlers, stopped servers, network failures,
 * and operation failures are reported explicitly.
 *
 * @par Security
 * This implementation provides unencrypted HTTP transport.
 *
 * Applications requiring TLS-protected communication
 * should use the HTTPS server interfaces.
 *
 * @see HttpServer
 * @see ServerConfig
 * @see Handler
 * @see HttpConcurrentServer
 */

#include <rix/Server.hpp>

#include "ServerInternal.hpp"

#include <utility>

namespace rix
{
  HttpServer::HttpServer(
      vix::network::Provider &&provider,
      vix::network::TcpListener &&listener,
      ServerConfig &&config)
      : provider_(std::move(provider)),
        listener_(std::move(listener)),
        config_(std::move(config))
  {
  }

  HttpServer::HttpServer(HttpServer &&other) noexcept
      : provider_(std::move(other.provider_)),
        listener_(std::move(other.listener_)),
        config_(std::move(other.config_)),
        active_(std::exchange(other.active_, false))
  {
  }

  HttpServer::~HttpServer()
  {
    if (active_)
      (void)close();
  }

  vix::Result<HttpServer> HttpServer::start(
      ServerConfig config)
  {
    auto opened = detail::open_listener(config);

    if (!opened)
      return opened.error();

    auto resources = opened.take();

    return HttpServer{
        std::move(resources.provider),
        std::move(resources.listener),
        std::move(config)};
  }

  vix::Result<vix::network::Endpoint>
  HttpServer::local_endpoint() const
  {
    if (!active_)
      return vix::Error{
          server_stopped,
          "HTTP server is closed"};

    return listener_.local_endpoint();
  }

  vix::Result<void> HttpServer::serve_one(
      const Handler &handler,
      vix::CancellationToken cancellation)
  {
    if (!active_)
      return vix::Error{
          server_stopped,
          "HTTP server is closed"};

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
        vix::http::accept(
            provider_,
            listener_,
            std::move(server_options)),
        handler,
        options.take());
  }

  vix::Result<void> HttpServer::close()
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
