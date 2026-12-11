#include <rix/HttpsServer.hpp>

#include <cstdio>
#include <cstdlib>

#define CHECK(test) do { if (!(test)) { std::fprintf(stderr, "failed: %s:%d: %s\n", __FILE__, __LINE__, #test); std::abort(); } } while (false)

int main()
{
  rix::ServerConfig invalid;
  invalid.operation_timeout_ms = 0;
  auto no_timeout = rix::HttpServer::start(invalid);
  CHECK(!no_timeout && no_timeout.error().identity() == rix::invalid_configuration);
  invalid.operation_timeout_ms = 500;
  invalid.backlog = 0;
  auto no_backlog = rix::HttpServer::start(invalid);
  CHECK(!no_backlog && no_backlog.error().identity() == rix::invalid_configuration);
  invalid.backlog = 128;
  invalid.bind_address = "not-an-ip";
  auto no_address = rix::HttpServer::start(invalid);
  CHECK(!no_address && no_address.error().identity() == rix::invalid_configuration);

  invalid.bind_address = "127.0.0.1";
  auto created = rix::HttpServer::start(invalid);
  CHECK(created);
  auto server = created.take();
  auto bound = server.local_endpoint();
  CHECK(bound && bound.value().port() != 0);
  auto occupied = invalid;
  occupied.port = bound.value().port();
  auto second = rix::HttpServer::start(occupied);
  CHECK(!second);
  auto missing_handler = server.serve_one({});
  CHECK(!missing_handler && missing_handler.error().identity() == rix::invalid_handler);

  vix::CancellationSource cancelled;
  CHECK(cancelled.request_cancel());
  auto cancelled_accept = server.serve_one([](const auto &) -> vix::Result<vix::http::Response>
    { return vix::http::Response{}; }, cancelled.token());
  CHECK(!cancelled_accept && cancelled_accept.error().identity() == rix::operation_cancelled);
  auto timed_out_accept = server.serve_one([](const auto &) -> vix::Result<vix::http::Response>
    { return vix::http::Response{}; });
  CHECK(!timed_out_accept && timed_out_accept.error().identity() != rix::operation_cancelled);
  CHECK(server.close());
  CHECK(server.close());
  CHECK(!server.local_endpoint() && server.local_endpoint().error().identity() == rix::server_stopped);
  CHECK(!server.serve_one([](const auto &) -> vix::Result<vix::http::Response>
    { return vix::http::Response{}; }));
  auto rebound = rix::HttpServer::start(occupied);
  CHECK(rebound && rebound.value().close());

  vix::tls::TlsServerOptions bad_tls;
  auto https = rix::HttpsServer::start(invalid, bad_tls);
  CHECK(!https);

  rix::ConcurrentServerConfig concurrent;
  concurrent.max_active_connections = 0;
  auto no_capacity = rix::HttpConcurrentServer::start(concurrent);
  CHECK(!no_capacity && no_capacity.error().identity() == rix::invalid_configuration);
  concurrent.max_active_connections = 2;
  concurrent.handler_workers = 0;
  auto no_workers = rix::HttpConcurrentServer::start(concurrent);
  CHECK(!no_workers && no_workers.error().identity() == rix::invalid_configuration);
  concurrent.handler_workers = 1;
  auto concurrent_started = rix::HttpConcurrentServer::start(concurrent);
  CHECK(concurrent_started);
  auto concurrent_server = concurrent_started.take();
  CHECK(concurrent_server.local_endpoint());
  CHECK(concurrent_server.stop());
  CHECK(concurrent_server.stop());
  CHECK(!concurrent_server.serve([](const auto &) -> vix::Result<vix::http::Response>
    { return vix::http::Response{}; }));
  CHECK(!concurrent_server.local_endpoint());
  return 0;
}
