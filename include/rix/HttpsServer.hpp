#pragma once

#include <rix/Server.hpp>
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
}
