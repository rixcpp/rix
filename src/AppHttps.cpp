#include <rix/Router.hpp>
#include <rix/HttpsServer.hpp>

#include <memory>
#include <utility>

namespace rix
{
  vix::Result<ServerStats> App::run_https(
      std::uint16_t port, vix::tls::TlsServerOptions tls)
  {
    std::shared_ptr<HttpsConcurrentServer> server;
    {
      std::lock_guard lock(mutex_);
      if (running_) return vix::Error{server_already_running, "App is already running"};
      auto config = config_;
      config.port = port;
      auto opened = HttpsConcurrentServer::start(std::move(config), std::move(tls));
      if (!opened) return opened.error();
      server = std::make_shared<HttpsConcurrentServer>(opened.take());
      stop_server_ = [server](std::uint32_t wait_ms) { return server->stop(wait_ms); };
      endpoint_server_ = [server] { return server->local_endpoint(); };
      running_ = true;
    }
    auto result = server->serve_stream(StreamingHandler{
      [this](const vix::http::StreamRequestHead &head, StreamExchange &exchange,
             vix::CancellationToken) -> vix::Result<void>
      { return handle_stream(head, exchange); }});
    {
      std::lock_guard lock(mutex_);
      running_ = false;
      stop_server_ = {};
      endpoint_server_ = {};
    }
    return result;
  }
}
