#include <rix/Server.hpp>

#include "ConcurrentInternal.hpp"

#include <utility>

namespace rix
{
  using Core = detail::ConcurrentCore<vix::http::PersistentServerSession>;

  HttpConcurrentServer::HttpConcurrentServer(std::shared_ptr<Core> core)
      : core_(std::move(core)) {}

  vix::Result<HttpConcurrentServer> HttpConcurrentServer::start(
      ConcurrentServerConfig config)
  {
    auto created = detail::make_concurrent_core<vix::http::PersistentServerSession>(
        std::move(config),
        [](vix::network::Provider &provider, vix::network::TcpListener &listener,
           vix::http::ServerOptions options)
        { return vix::http::accept_persistent(provider, listener, std::move(options)); });
    if (!created) return created.error();
    return HttpConcurrentServer{created.take()};
  }

  vix::Result<vix::network::Endpoint> HttpConcurrentServer::local_endpoint() const
  {
    return core_->local_endpoint();
  }

  vix::Result<ServerStats> HttpConcurrentServer::serve(Handler handler)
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

  vix::Result<ServerStats> HttpConcurrentServer::serve(ConcurrentHandler handler)
  {
    return core_->serve(std::move(handler));
  }

  vix::Result<ServerStats> HttpConcurrentServer::serve_stream(StreamingHandler handler)
  {
    return core_->serve_stream(std::move(handler));
  }

  void HttpConcurrentServer::request_stop() noexcept { core_->request_stop(); }

  vix::Result<void> HttpConcurrentServer::stop(std::uint32_t wait_ms)
  {
    return core_->stop(wait_ms);
  }

  vix::Result<void> HttpConcurrentServer::stop_gracefully(
      std::uint32_t grace_ms, std::uint32_t wait_ms)
  {
    return core_->stop_gracefully(grace_ms, wait_ms);
  }

  ServerStats HttpConcurrentServer::stats() const { return core_->stats(); }
}
