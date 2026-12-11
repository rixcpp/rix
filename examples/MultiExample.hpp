#pragma once

#include <rix/Server.hpp>

#include <atomic>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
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

  template <typename Server>
  int serve_until_input(Server server, std::string_view healthy,
                        std::uint32_t stop_wait_ms)
  {
    auto endpoint = server.local_endpoint();
    if (!endpoint) return 2;
    std::cout << "LISTENING " << endpoint.value().port() << std::endl;
    std::atomic<int> run_status{0};
    std::thread serving([&]
    {
      auto result = server.serve([healthy](const vix::http::Request &request,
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
                  << " peak_active=" << stats.peak_active << '\n';
      }
    });
    std::string line;
    (void)std::getline(std::cin, line);
    auto stopped = [&]() -> vix::Result<void>
    {
      auto first = server.stop(stop_wait_ms);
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
