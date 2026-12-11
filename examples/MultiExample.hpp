#pragma once

#include <rix/Server.hpp>

#include <algorithm>
#include <atomic>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

namespace rix::example
{
  inline bool number(std::string_view text, std::uint32_t &value)
  {
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
  }

  inline bool configure_keep_alive(std::string_view argument,
                                   ConcurrentServerConfig &config)
  {
    if (argument == "--keep-alive")
    {
      config.keep_alive = true;
      return true;
    }
    constexpr std::string_view prefix = "--keep-alive=";
    if (!argument.starts_with(prefix)) return false;
    argument.remove_prefix(prefix.size());
    const auto comma = argument.find(',');
    if (comma == std::string_view::npos) return false;
    std::uint32_t requests{}, idle_ms{};
    if (!number(argument.substr(0, comma), requests) ||
        !number(argument.substr(comma + 1), idle_ms)) return false;
    config.keep_alive = true;
    config.max_requests_per_connection = requests;
    config.idle_timeout_ms = idle_ms;
    return true;
  }

  template <typename Server>
  int serve_until_input(Server server, std::string_view healthy,
                        std::uint32_t stop_wait_ms, bool stream = false)
  {
    auto endpoint = server.local_endpoint();
    if (!endpoint) return 2;
    std::cout << "LISTENING " << endpoint.value().port() << std::endl;
    std::atomic<int> run_status{0};
    std::thread serving([&]
    {
      auto result = stream
          ? server.serve_stream([](const vix::http::StreamRequestHead &request,
                                   StreamExchange &exchange,
                                   vix::CancellationToken)
                -> vix::Result<void>
            {
              std::array<std::byte, 4096> input{};
              std::size_t received = 0;
              std::uint64_t digest = 14695981039346656037ULL;
              for (;;)
              {
                auto chunk = exchange.read_body(input);
                if (!chunk) return chunk.error();
                if (chunk.value().end) break;
                for (std::size_t index = 0; index < chunk.value().bytes; ++index)
                {
                  digest ^= std::to_integer<unsigned char>(input[index]);
                  digest *= 1099511628211ULL;
                }
                received += chunk.value().bytes;
              }
              vix::http::Response response;
              response.headers.push_back({"X-Received-Bytes",
                                          std::to_string(received)});
              response.headers.push_back({"X-Body-Fnv", std::to_string(digest)});
              const std::size_t response_bytes = request.target == "/large-stream"
                  ? 16 * 1024 * 1024 : 200000;
              auto begin = exchange.begin_response(
                  response, request.target == "/chunked"
                      ? std::optional<std::uint64_t>{}
                      : std::optional<std::uint64_t>{response_bytes});
              if (!begin) return begin.error();
              std::array<std::byte, 4096> outgoing{};
              outgoing.fill(std::byte{'B'});
              for (std::size_t sent = 0; sent < response_bytes;
                   sent += outgoing.size())
              {
                auto write = exchange.write_body(
                    std::span<const std::byte>{outgoing}.first(
                        std::min(outgoing.size(), response_bytes - sent)));
                if (!write) return write.error();
              }
              return exchange.finish_response();
            })
          : server.serve([healthy](const vix::http::Request &request,
                                           vix::CancellationToken cancellation)
          -> vix::Result<vix::http::Response>
      {
        if (request.target == "/slow")
          std::this_thread::sleep_for(std::chrono::milliseconds(300));
        if (request.target == "/hold")
          std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        if (request.target == "/cooperative")
          for (int turn = 0; turn < 150; ++turn)
          {
            if (cancellation.is_cancel_requested())
              return vix::Error{operation_cancelled, "fixture handler observed stop"};
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
          }
        if (request.target == "/boom") throw std::runtime_error("handler fixture exception");
        if (request.target == "/fail")
          return vix::Error{invalid_handler, "handler fixture failure"};
        vix::http::Response response;
        response.headers.push_back({"Content-Type", "text/plain"});
        if (request.target == "/large-response" ||
            request.target == "/oversize-response")
        {
          response.body.resize(request.target == "/large-response" ? 32768 : 65537,
                               std::byte{'x'});
          return response;
        }
        for (char ch : healthy) response.body.push_back(static_cast<std::byte>(ch));
        return response;
      });
      if (!result)
      {
        std::cerr << "SERVE_ERROR " << result.error().message() << '\n';
        run_status = 1;
      }
      else
      {
        const auto stats = result.take();
        std::cerr << "STATS accepted=" << stats.accepted
                  << " completed=" << stats.completed
                  << " failed=" << stats.failed
                  << " cancelled=" << stats.cancelled
                  << " accept_failures=" << stats.accept_failures
                  << " handler_rejections=" << stats.handler_rejections
                  << " peak_active=" << stats.peak_active
                  << " resource_rejections=" << stats.resource_limit_rejections
                  << " deadlines=" << stats.deadline_expirations
                  << " reserved=" << stats.reserved_message_bytes
                  << " peak_reserved=" << stats.peak_reserved_message_bytes
                  << " requests_received=" << stats.requests_received
                  << " requests_completed=" << stats.requests_completed << '\n';
        if (stats.last_error)
          std::cerr << "LAST_ERROR " << stats.last_error->message() << '\n';
      }
    });
    std::string line;
    while (std::getline(std::cin, line) && line == "stats")
    {
      const auto stats = server.stats();
      std::cout << "CURRENT active=" << stats.active
                << " handshakes=" << stats.pending_tls_handshakes
                << " pending_handlers=" << stats.pending_handlers
                << " running_handlers=" << stats.running_handlers
                << " reserved=" << stats.reserved_message_bytes
                << " peak_reserved=" << stats.peak_reserved_message_bytes
                << " resource_rejections=" << stats.resource_limit_rejections
                << " deadlines=" << stats.deadline_expirations << std::endl;
    }
    std::uint32_t grace_ms{};
    const bool graceful = line.starts_with("grace ") &&
        number(std::string_view{line}.substr(6), grace_ms);
    auto stopped = [&]() -> vix::Result<void>
    {
      auto first = graceful ? server.stop_gracefully(grace_ms, stop_wait_ms)
                            : server.stop(stop_wait_ms);
      if (!first && first.error().identity() == shutdown_incomplete)
      {
        std::cerr << "FIRST_STOP_INCOMPLETE\n";
        return server.stop(5000);
      }
      return first;
    }();
    if (!stopped)
    {
      std::cerr << "STOP_ERROR " << stopped.error().message() << '\n';
      run_status = 1;
    }
    serving.join();
    return run_status;
  }
}
