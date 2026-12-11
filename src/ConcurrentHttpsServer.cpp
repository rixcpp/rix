#include <rix/HttpsServer.hpp>

#include "ConcurrentInternal.hpp"

#include <utility>

namespace rix
{
  using Core = detail::ConcurrentCore<
      vix::http::PersistentServerSession, vix::network::TcpConnection>;

  HttpsConcurrentServer::HttpsConcurrentServer(std::shared_ptr<Core> core)
      : core_(std::move(core)) {}

  vix::Result<HttpsConcurrentServer> HttpsConcurrentServer::start(
      ConcurrentServerConfig config, vix::tls::TlsServerOptions tls_options)
  {
    auto tls = vix::tls::TlsServerConfig::create(std::move(tls_options));
    if (!tls) return tls.error();
    auto created = detail::make_concurrent_core<
        vix::http::PersistentServerSession, vix::network::TcpConnection>(
        std::move(config),
        [](vix::network::Provider &, vix::network::TcpListener &listener,
           vix::http::ServerOptions options)
        { return listener.accept(std::move(options.operation)); },
        [configured = tls.take()](vix::network::Provider &provider,
                                  vix::network::TcpConnection &&connection,
                                  vix::http::ServerOptions options)
        { return vix::http::https_handshake_persistent(
              provider, std::move(connection), configured, std::move(options)); });
    if (!created) return created.error();
    return HttpsConcurrentServer{created.take()};
  }

  vix::Result<vix::network::Endpoint> HttpsConcurrentServer::local_endpoint() const
  {
    return core_->local_endpoint();
  }

  vix::Result<ServerStats> HttpsConcurrentServer::serve(Handler handler)
  {
    if (!handler) return vix::Error{invalid_handler, "server handler is empty"};
    try
    {
      return serve(ConcurrentHandler{[owned = std::move(handler)](
          const vix::http::Request &request, vix::CancellationToken)
          { return owned(request); }});
    }
    catch (...)
    {
      return vix::Error{vix::network::resource_exhausted,
                        "cannot allocate concurrent handler"};
    }
  }

  vix::Result<ServerStats> HttpsConcurrentServer::serve(ConcurrentHandler handler)
  {
    return core_->serve(std::move(handler));
  }

  vix::Result<ServerStats> HttpsConcurrentServer::serve_stream(StreamingHandler handler)
  {
    return core_->serve_stream(std::move(handler));
  }

  void HttpsConcurrentServer::request_stop() noexcept { core_->request_stop(); }

  vix::Result<void> HttpsConcurrentServer::stop(std::uint32_t wait_ms)
  {
    return core_->stop(wait_ms);
  }

  vix::Result<void> HttpsConcurrentServer::stop_gracefully(
      std::uint32_t grace_ms, std::uint32_t wait_ms)
  {
    return core_->stop_gracefully(grace_ms, wait_ms);
  }

  ServerStats HttpsConcurrentServer::stats() const { return core_->stats(); }
}
