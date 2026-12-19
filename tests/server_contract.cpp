/**
 * @file server_contract.cpp
 * @brief HTTP and HTTPS server configuration, lifecycle, and concurrency tests for Rix.
 *
 * @details
 * Verifies the public server contracts provided by Rix,
 * including configuration validation, resource management,
 * cancellation, shutdown, and concurrent execution.
 *
 * This file tests:
 * - Invalid server timeouts, backlog values, and bind addresses.
 * - HTTP message size and capacity validation.
 * - TCP listener initialization and port allocation.
 * - Detection of occupied listening ports.
 * - Invalid request handlers.
 * - Cancellation and timeout behavior.
 * - Sequential server shutdown and resource reuse.
 * - Invalid HTTPS TLS configuration.
 * - Concurrent connection and handler capacity limits.
 * - Logical message reservation limits.
 * - Concurrent server lifecycle transitions.
 * - Graceful shutdown and repeated stop operations.
 * - Shutdown requests from multiple threads.
 *
 * @par Test execution
 * Tests use the CHECK macro to evaluate required conditions.
 *
 * A failed assertion prints its source location and expression
 * to standard error before terminating the process.
 *
 * @par Concurrency
 * Concurrent shutdown tests use std::thread and std::atomic
 * to coordinate server execution and shutdown requests.
 *
 * Atomic variables record operation results across threads.
 *
 * @par Resource management
 * Tests verify explicit resource cleanup, repeated shutdown,
 * and the ability to reuse a released TCP listening port.
 *
 * @par Error handling
 * Failure conditions are checked using vix::Result<T>
 * and the corresponding Rix error identities.
 *
 * @see HttpServer
 * @see HttpsServer
 * @see HttpConcurrentServer
 * @see ServerConfig
 * @see ConcurrentServerConfig
 * @see ServerLifecycle
 */

#include <rix/HttpsServer.hpp>

#include <cstdio>
#include <cstdlib>
#include <atomic>
#include <chrono>
#include <limits>
#include <thread>

#define CHECK(test)                                                  \
  do                                                                 \
  {                                                                  \
    if (!(test))                                                     \
    {                                                                \
      std::fprintf(                                                  \
          stderr, "failed: %s:%d: %s\n", __FILE__, __LINE__, #test); \
      std::abort();                                                  \
    }                                                                \
  } while (false)

int main()
{
  rix::ServerConfig invalid;

  invalid.operation_timeout_ms = 0;

  auto no_timeout = rix::HttpServer::start(invalid);

  CHECK(!no_timeout &&
        no_timeout.error().identity() == rix::invalid_configuration);

  invalid.operation_timeout_ms = 500;
  invalid.backlog = 0;

  auto no_backlog = rix::HttpServer::start(invalid);

  CHECK(!no_backlog &&
        no_backlog.error().identity() == rix::invalid_configuration);

  invalid.backlog = 128;
  invalid.bind_address = "not-an-ip";

  auto no_address = rix::HttpServer::start(invalid);

  CHECK(!no_address &&
        no_address.error().identity() == rix::invalid_configuration);

  invalid.bind_address = "127.0.0.1";
  invalid.limits.header_bytes = 0;

  auto no_headers = rix::HttpServer::start(invalid);

  CHECK(!no_headers &&
        no_headers.error().identity() == rix::invalid_configuration);

  invalid.limits.header_bytes = 32768;
  invalid.limits.request_body_bytes = 65537;

  auto excessive_body = rix::HttpServer::start(invalid);

  CHECK(!excessive_body &&
        excessive_body.error().identity() == rix::invalid_configuration);

  invalid.limits = {};
  invalid.limits.total_decoded_message_bytes = 1024;

  auto incompatible = rix::HttpServer::start(invalid);

  CHECK(!incompatible &&
        incompatible.error().identity() == rix::invalid_configuration);

  invalid.limits = {};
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

  CHECK(!missing_handler &&
        missing_handler.error().identity() == rix::invalid_handler);

  vix::CancellationSource cancelled;

  CHECK(cancelled.request_cancel());

  auto cancelled_accept = server.serve_one(
      [](const auto &) -> vix::Result<vix::http::Response>
      {
        return vix::http::Response{};
      },
      cancelled.token());

  CHECK(!cancelled_accept &&
        cancelled_accept.error().identity() == rix::operation_cancelled);

  auto timed_out_accept = server.serve_one(
      [](const auto &) -> vix::Result<vix::http::Response>
      {
        return vix::http::Response{};
      });

  CHECK(!timed_out_accept &&
        timed_out_accept.error().identity() != rix::operation_cancelled);

  CHECK(server.close());
  CHECK(server.close());

  CHECK(!server.local_endpoint() &&
        server.local_endpoint().error().identity() == rix::server_stopped);

  CHECK(!server.serve_one(
      [](const auto &) -> vix::Result<vix::http::Response>
      {
        return vix::http::Response{};
      }));

  auto rebound = rix::HttpServer::start(occupied);

  CHECK(rebound && rebound.value().close());

  vix::tls::TlsServerOptions bad_tls;

  auto https = rix::HttpsServer::start(invalid, bad_tls);

  CHECK(!https);

  rix::ConcurrentServerConfig concurrent;

  concurrent.max_active_connections = 0;

  auto no_capacity = rix::HttpConcurrentServer::start(concurrent);

  CHECK(!no_capacity &&
        no_capacity.error().identity() == rix::invalid_configuration);

  concurrent.max_active_connections = 2;
  concurrent.handler_workers = 0;

  auto no_workers = rix::HttpConcurrentServer::start(concurrent);

  CHECK(!no_workers &&
        no_workers.error().identity() == rix::invalid_configuration);

  concurrent.handler_workers = 1;
  concurrent.limits.total_decoded_message_bytes =
      std::numeric_limits<std::size_t>::max();

  auto excessive_decoded = rix::HttpConcurrentServer::start(concurrent);

  CHECK(!excessive_decoded &&
        excessive_decoded.error().identity() == rix::invalid_configuration);

  concurrent.limits = {};
  concurrent.max_reserved_message_bytes = 262143;

  auto no_reservation = rix::HttpConcurrentServer::start(concurrent);

  CHECK(!no_reservation &&
        no_reservation.error().identity() == rix::invalid_configuration);

  concurrent.max_reserved_message_bytes = 262144;

  auto concurrent_started = rix::HttpConcurrentServer::start(concurrent);

  CHECK(concurrent_started);

  auto concurrent_server = concurrent_started.take();

  CHECK(concurrent_server.local_endpoint());
  CHECK(concurrent_server.stats().reserved_message_bytes == 0);

  CHECK(concurrent_server.stop());
  CHECK(concurrent_server.stop());

  CHECK(!concurrent_server.serve(
      [](const auto &) -> vix::Result<vix::http::Response>
      {
        return vix::http::Response{};
      }));

  CHECK(!concurrent_server.local_endpoint());

  auto graceful_started = rix::HttpConcurrentServer::start(concurrent);

  CHECK(graceful_started);

  auto graceful_server = graceful_started.take();

  CHECK(graceful_server.stats().lifecycle == rix::ServerLifecycle::Ready);

  auto invalid_grace = graceful_server.stop_gracefully(30001);

  CHECK(!invalid_grace &&
        invalid_grace.error().identity() == rix::invalid_configuration);

  CHECK(graceful_server.stats().lifecycle == rix::ServerLifecycle::Ready);
  CHECK(graceful_server.stop_gracefully(100));
  CHECK(graceful_server.stats().lifecycle == rix::ServerLifecycle::Stopped);
  CHECK(graceful_server.stop_gracefully(100));
  CHECK(graceful_server.stop());

  auto concurrent_stop_started =
      rix::HttpConcurrentServer::start(concurrent);

  CHECK(concurrent_stop_started);

  auto concurrent_stop_server = concurrent_stop_started.take();

  std::atomic<bool> serve_ok{false};

  std::thread serving([&]
                      {
    auto result = concurrent_stop_server.serve(
        [](const auto &) -> vix::Result<vix::http::Response>
        {
          return vix::http::Response{};
        });

    serve_ok.store(
        static_cast<bool>(result),
        std::memory_order_release); });

  const auto ready_by =
      std::chrono::steady_clock::now() +
      std::chrono::seconds(2);

  while (concurrent_stop_server.stats().lifecycle !=
             rix::ServerLifecycle::Running &&
         std::chrono::steady_clock::now() < ready_by)
  {
    std::this_thread::sleep_for(
        std::chrono::milliseconds(1));
  }

  CHECK(concurrent_stop_server.stats().lifecycle ==
        rix::ServerLifecycle::Running);

  std::atomic<bool> first_ok{false};
  std::atomic<bool> second_ok{false};

  std::thread first([&]
                    { first_ok.store(
                          static_cast<bool>(
                              concurrent_stop_server.stop_gracefully(100, 5000)),
                          std::memory_order_release); });

  std::thread second_stop([&]
                          { second_ok.store(
                                static_cast<bool>(
                                    concurrent_stop_server.stop(5000)),
                                std::memory_order_release); });

  first.join();
  second_stop.join();
  serving.join();

  CHECK(first_ok && second_ok && serve_ok);

  CHECK(concurrent_stop_server.stats().lifecycle ==
        rix::ServerLifecycle::Stopped);

  return 0;
}
