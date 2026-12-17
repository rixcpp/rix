#pragma once

#include <vix/Error.hpp>
#include <vix/Result.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace rix
{
  class App;
  class StreamExchange;

  inline constexpr auto invalid_sse_event = vix::ErrorIdentity::define<"rix.sse">(1);
  inline constexpr auto sse_limit_exceeded = vix::ErrorIdentity::define<"rix.sse">(2);

  struct SseEvent
  {
    std::string data;
    std::string event;
    std::string id;
    std::optional<std::uint32_t> retry_ms;
  };

  struct SseOptions
  {
    std::size_t max_event_bytes{16 * 1024};
    std::uint64_t max_total_bytes{1024 * 1024};
    std::size_t max_events{256};
  };

  class SseWriter final
  {
  public:
    SseWriter(const SseWriter &) = delete;
    SseWriter &operator=(const SseWriter &) = delete;
    [[nodiscard]] vix::Result<void> send(const SseEvent &event);
    [[nodiscard]] vix::Result<void> comment(std::string_view text);
    [[nodiscard]] bool cancelled() const noexcept;
    [[nodiscard]] std::size_t events_sent() const noexcept { return events_; }
    [[nodiscard]] std::uint64_t bytes_sent() const noexcept { return bytes_; }

  private:
    friend class App;
    SseWriter(StreamExchange &exchange, SseOptions options, std::uint64_t server_limit)
        : exchange_(&exchange), options_(options), server_limit_(server_limit) {}
    [[nodiscard]] vix::Result<void> write(std::string_view bytes, bool event);
    StreamExchange *exchange_;
    SseOptions options_;
    std::uint64_t server_limit_;
    std::size_t events_{};
    std::uint64_t bytes_{};
  };

  using SseProducer = std::function<vix::Result<void>(SseWriter &)>;
  struct SseBody { SseProducer producer; SseOptions options; };
}
