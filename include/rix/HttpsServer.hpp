#pragma once

#include <rix/Server.hpp>
#include <vix/http/Https.hpp>
#include <vix/tls/TlsConfig.hpp>

namespace rix
{
  // HTTPS is opt-in and uses Vix's authenticated one-exchange TLS composition.
  class HttpsServer final
  {
  public:
    static vix::Result<HttpsServer> start(ServerConfig, vix::tls::TlsServerOptions);
    HttpsServer(HttpsServer &&) noexcept;
    HttpsServer(const HttpsServer &) = delete;
    HttpsServer &operator=(const HttpsServer &) = delete;
    HttpsServer &operator=(HttpsServer &&) = delete;
    ~HttpsServer();

    [[nodiscard]] vix::Result<vix::network::Endpoint> local_endpoint() const;
    [[nodiscard]] vix::Result<void> serve_one(const Handler &, vix::CancellationToken = {});
    [[nodiscard]] vix::Result<void> close();

  private:
    HttpsServer(vix::network::Provider &&, vix::network::TcpListener &&,
                ServerConfig &&, vix::tls::TlsServerConfig &&);
    vix::network::Provider provider_;
    vix::network::TcpListener listener_;
    ServerConfig config_;
    vix::tls::TlsServerConfig tls_;
    bool active_{true};
  };

  // HTTPS counts accepted TCP connections during TLS negotiation and uses
  // the same bounded session and handler ownership as HTTP afterward.
  class HttpsConcurrentServer final
  {
  public:
    static vix::Result<HttpsConcurrentServer> start(ConcurrentServerConfig,
                                                     vix::tls::TlsServerOptions);
    HttpsConcurrentServer(HttpsConcurrentServer &&) noexcept = default;
    HttpsConcurrentServer(const HttpsConcurrentServer &) = delete;
    HttpsConcurrentServer &operator=(const HttpsConcurrentServer &) = delete;
    HttpsConcurrentServer &operator=(HttpsConcurrentServer &&) = delete;
    ~HttpsConcurrentServer() = default;

    [[nodiscard]] vix::Result<vix::network::Endpoint> local_endpoint() const;
    [[nodiscard]] vix::Result<ServerStats> serve(Handler);
    [[nodiscard]] vix::Result<ServerStats> serve(ConcurrentHandler);
    [[nodiscard]] vix::Result<ServerStats> serve_stream(StreamingHandler);
    void request_stop() noexcept;
    [[nodiscard]] vix::Result<void> stop(std::uint32_t wait_ms = 5000);
    [[nodiscard]] vix::Result<void> stop_gracefully(
        std::uint32_t grace_ms, std::uint32_t wait_ms = 5000);
    [[nodiscard]] ServerStats stats() const;

  private:
    explicit HttpsConcurrentServer(std::shared_ptr<detail::ConcurrentCore<
        vix::http::PersistentServerSession, vix::network::TcpConnection>>);
    std::shared_ptr<detail::ConcurrentCore<
        vix::http::PersistentServerSession, vix::network::TcpConnection>> core_;
  };
}
