#pragma once

#include <vix/Cancellation.hpp>
#include <vix/Error.hpp>
#include <vix/Result.hpp>
#include <vix/http/Http.hpp>
#include <vix/network/Provider.hpp>
#include <rix/Stream.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace rix
{
  inline constexpr auto invalid_configuration = vix::ErrorIdentity::define<"rix.server">(1);
  inline constexpr auto server_stopped = vix::ErrorIdentity::define<"rix.server">(2);
  inline constexpr auto operation_cancelled = vix::ErrorIdentity::define<"rix.server">(3);
  inline constexpr auto invalid_handler = vix::ErrorIdentity::define<"rix.server">(4);
  inline constexpr auto shutdown_incomplete = vix::ErrorIdentity::define<"rix.server">(5);
  inline constexpr auto server_already_running = vix::ErrorIdentity::define<"rix.server">(6);

  struct ServerConfig
  {
    std::string bind_address{"127.0.0.1"}; // Numeric IPv4 or IPv6 address.
    std::uint16_t port{0};                  // Zero requests an OS-assigned port.
    std::uint32_t backlog{128};
    std::uint32_t operation_timeout_ms{5000}; // Total exchange deadline; 1..30000.
    vix::http::Limits limits{};
  };

  using Handler = std::function<vix::Result<vix::http::Response>(const vix::http::Request &)>;
  using ConcurrentHandler = std::function<vix::Result<vix::http::Response>(
      const vix::http::Request &, vix::CancellationToken)>;

  // Sequential and thread-affine: create, serve and close on the same thread.
  class HttpServer final
  {
  public:
    static vix::Result<HttpServer> start(ServerConfig);
    HttpServer(HttpServer &&) noexcept;
    HttpServer(const HttpServer &) = delete;
    HttpServer &operator=(const HttpServer &) = delete;
    HttpServer &operator=(HttpServer &&) = delete;
    ~HttpServer();

    [[nodiscard]] vix::Result<vix::network::Endpoint> local_endpoint() const;
    [[nodiscard]] vix::Result<void> serve_one(const Handler &, vix::CancellationToken = {});
    [[nodiscard]] vix::Result<void> close();

  private:
    HttpServer(vix::network::Provider &&, vix::network::TcpListener &&, ServerConfig &&);
    vix::network::Provider provider_;
    vix::network::TcpListener listener_;
    ServerConfig config_;
    bool active_{true};
  };

  struct ConcurrentServerConfig : ServerConfig
  {
    std::size_t max_active_connections{32}; // Includes pending TLS handshakes; 1..1024.
    std::size_t handler_workers{2};         // Fixed Vix Concurrency workers; 1..64.
    std::size_t pending_handlers{2};        // Additional bounded work slots; 0..1024.
    // Aggregate reserved logical message capacity. Each accepted connection,
    // including a pending TLS handshake, reserves the Vix decoded-request and
    // serialized-response ceilings until retirement. Zero derives the budget
    // from max_active_connections and those ceilings.
    std::size_t max_reserved_message_bytes{0};
    bool keep_alive{false}; // Opt in; one exchange remains the default.
    std::size_t max_requests_per_connection{100}; // 1..10000 when enabled.
    std::uint32_t idle_timeout_ms{5000}; // Between exchanges; 1..30000.
    // Streaming applies only to serve_stream(). Bodies are processed in
    // caller-owned chunks, with no whole-body allocation by Rix.
    std::size_t max_stream_request_bytes{64 * 1024 * 1024};
    std::size_t max_stream_response_bytes{64 * 1024 * 1024};
    std::size_t stream_chunk_bytes{16384}; // 1..16384.
  };

  enum class ServerLifecycle
  {
    Ready,
    Running,
    AdmissionClosed,
    Draining,
    CancellationRequested,
    Retiring,
    Stopped,
    IncompleteShutdown
  };

  struct ServerStats
  {
    ServerLifecycle lifecycle{ServerLifecycle::Ready};
    std::uint64_t accepted{};
    std::uint64_t completed{};
    std::uint64_t failed{};
    std::uint64_t cancelled{};
    std::uint64_t requests_received{};
    std::uint64_t requests_completed{};
    std::uint64_t accept_failures{}; // TCP admission; TLS failures count as failed.
    std::uint64_t handler_rejections{};
    std::uint64_t resource_limit_rejections{};
    std::uint64_t deadline_expirations{};
    std::size_t active{};
    std::size_t peak_active{};
    std::size_t pending_tls_handshakes{};
    std::size_t pending_handlers{};
    std::size_t running_handlers{};
    // Reserved logical capacity, not allocated bytes or process RSS.
    std::size_t reserved_message_bytes{};
    std::size_t peak_reserved_message_bytes{};
    std::optional<vix::Error> last_error{};
  };

  namespace detail { template <typename Session, typename Admission = Session> class ConcurrentCore; }

  // Concurrent one-request sessions. serve() blocks its caller until stop is
  // requested and all accepted work retires. stop() may be called by another
  // thread; a timeout leaves the server running so the caller can retry.
  class HttpConcurrentServer final
  {
  public:
    static vix::Result<HttpConcurrentServer> start(ConcurrentServerConfig);
    HttpConcurrentServer(HttpConcurrentServer &&) noexcept = default;
    HttpConcurrentServer(const HttpConcurrentServer &) = delete;
    HttpConcurrentServer &operator=(const HttpConcurrentServer &) = delete;
    HttpConcurrentServer &operator=(HttpConcurrentServer &&) = delete;
    ~HttpConcurrentServer() = default;

    [[nodiscard]] vix::Result<vix::network::Endpoint> local_endpoint() const;
    [[nodiscard]] vix::Result<ServerStats> serve(Handler);
    [[nodiscard]] vix::Result<ServerStats> serve(ConcurrentHandler);
    [[nodiscard]] vix::Result<ServerStats> serve_stream(StreamingHandler);
    void request_stop() noexcept;
    [[nodiscard]] vix::Result<void> stop(std::uint32_t wait_ms = 5000);
    // Stop admission, allow admitted exchanges to finish for grace_ms, then
    // request cooperative cancellation. A timeout keeps ownership for retry.
    [[nodiscard]] vix::Result<void> stop_gracefully(
        std::uint32_t grace_ms, std::uint32_t wait_ms = 5000);
    [[nodiscard]] ServerStats stats() const;

  private:
    explicit HttpConcurrentServer(std::shared_ptr<detail::ConcurrentCore<vix::http::PersistentServerSession>>);
    std::shared_ptr<detail::ConcurrentCore<vix::http::PersistentServerSession>> core_;
  };
}
