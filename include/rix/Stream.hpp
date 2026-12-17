#pragma once

#include <vix/Cancellation.hpp>
#include <vix/Deadline.hpp>
#include <vix/Result.hpp>
#include <vix/http/Http.hpp>
#include <vix/network/Provider.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>

namespace rix
{
  // Valid only while the StreamingHandler runs. Each operation waits for its
  // Vix completion; the supplied body span remains caller-owned until read
  // returns. Writes are copied into one bounded Vix chunk before transmission.
  class StreamExchange final
  {
  public:
    StreamExchange(vix::network::Provider &,
                   std::shared_ptr<vix::http::PersistentServerSession>,
                   vix::CancellationToken, vix::Deadline,
                   std::size_t max_chunk_bytes, bool close_after_response);
    StreamExchange(const StreamExchange &) = delete;
    StreamExchange &operator=(const StreamExchange &) = delete;

    [[nodiscard]] vix::Result<vix::http::StreamBodyChunk>
    read_body(std::span<std::byte>);
    [[nodiscard]] vix::Result<void>
    begin_response(const vix::http::Response &head,
                   std::optional<std::uint64_t> body_length);
    [[nodiscard]] vix::Result<void> write_body(std::span<const std::byte>);
    [[nodiscard]] vix::Result<void> finish_response();
    [[nodiscard]] bool finished() const noexcept { return finished_; }
    [[nodiscard]] bool request_complete() const noexcept { return request_complete_; }
    [[nodiscard]] std::size_t chunk_limit() const noexcept { return max_chunk_bytes_; }
    [[nodiscard]] bool cancelled() const noexcept
    { return cancellation_.is_cancel_requested() || deadline_.reached(); }

  private:
    friend class App;
    // false means Vix's aggregate buffered-message ceiling requires the
    // existing bounded streaming path; no response bytes were sent.
    [[nodiscard]] vix::Result<bool>
    try_send_buffered_response(const vix::http::Response &);
    vix::network::Provider *provider_;
    std::shared_ptr<vix::http::PersistentServerSession> session_;
    vix::CancellationToken cancellation_;
    vix::Deadline deadline_;
    std::size_t max_chunk_bytes_;
    bool close_after_response_;
    bool finished_{};
    bool request_complete_{};
  };

  using StreamingHandler = std::function<vix::Result<void>(
      const vix::http::StreamRequestHead &, StreamExchange &,
      vix::CancellationToken)>;
}
