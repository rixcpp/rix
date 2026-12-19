/**
 * @file AppHttps.cpp
 * @brief HTTPS application lifecycle and request dispatch for Rix.
 *
 * @details
 * Implements the HTTPS execution entry point of the Rix
 * application interface.
 *
 * This file provides the implementation of App::run_https(),
 * which initializes and manages an HTTPS server using the
 * concurrent server infrastructure provided by Rix and Vix.
 *
 * The implementation is responsible for:
 * - Preventing multiple simultaneous application runs.
 * - Applying the configured HTTPS listening port.
 * - Initializing the concurrent HTTPS server.
 * - Transferring TLS configuration to the server.
 * - Registering shutdown and endpoint operations.
 * - Dispatching incoming HTTP requests through the
 *   application's streaming request handler.
 * - Releasing application lifecycle state when serving ends.
 *
 * @par Concurrency
 * Application lifecycle state is protected by a mutex
 * during server initialization and cleanup.
 *
 * Request processing is delegated to the concurrent HTTPS
 * server, which manages connection admission, handler
 * execution, and resource limits.
 *
 * @par Resource management
 * The server is managed through shared ownership during
 * application execution.
 *
 * The underlying server is responsible for managing
 * network resources and active HTTPS sessions.
 *
 * @par Error handling
 * Initialization and execution failures are represented
 * through vix::Result<ServerStats>.
 *
 * An attempt to start an already running application
 * returns the server_already_running error.
 *
 * @par Security
 * HTTPS communication relies on Vix TLS facilities.
 * TLS configuration is supplied explicitly by the caller.
 *
 * Transport encryption does not replace application-level
 * authentication, authorization, or request validation.
 *
 * @see App
 * @see App::run_https()
 * @see HttpsConcurrentServer
 * @see ConcurrentServerConfig
 */

#include <rix/Router.hpp>
#include <rix/HttpsServer.hpp>

#include <memory>
#include <utility>

namespace rix
{
  vix::Result<ServerStats> App::run_https(
      std::uint16_t port,
      vix::tls::TlsServerOptions tls)
  {
    std::shared_ptr<HttpsConcurrentServer> server;

    {
      std::lock_guard lock(mutex_);

      if (running_)
        return vix::Error{
            server_already_running,
            "App is already running"};

      auto config = config_;
      config.port = port;

      auto opened = HttpsConcurrentServer::start(
          std::move(config),
          std::move(tls));

      if (!opened)
        return opened.error();

      server = std::make_shared<HttpsConcurrentServer>(
          opened.take());

      stop_server_ = [server](std::uint32_t wait_ms)
      {
        return server->stop(wait_ms);
      };

      endpoint_server_ = [server]
      {
        return server->local_endpoint();
      };

      running_ = true;
    }

    auto result = server->serve_stream(
        StreamingHandler{
            [this](
                const vix::http::StreamRequestHead &head,
                StreamExchange &exchange,
                vix::CancellationToken) -> vix::Result<void>
            {
              return handle_stream(head, exchange);
            }});

    {
      std::lock_guard lock(mutex_);

      running_ = false;
      stop_server_ = {};
      endpoint_server_ = {};
    }

    return result;
  }

} // namespace rix
