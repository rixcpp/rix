#pragma once

#include <vix/Cancellation.hpp>
#include <vix/Error.hpp>
#include <vix/Result.hpp>
#include <vix/http/Http.hpp>
#include <vix/network/Provider.hpp>

#include <cstdint>
#include <functional>
#include <string>

namespace rix
{
  inline constexpr auto invalid_configuration = vix::ErrorIdentity::define<"rix.server">(1);
  inline constexpr auto server_stopped = vix::ErrorIdentity::define<"rix.server">(2);
  inline constexpr auto operation_cancelled = vix::ErrorIdentity::define<"rix.server">(3);
  inline constexpr auto invalid_handler = vix::ErrorIdentity::define<"rix.server">(4);

  struct ServerConfig
  {
    std::string bind_address{"127.0.0.1"}; // Numeric IPv4 or IPv6 address.
    std::uint16_t port{0};                  // Zero requests an OS-assigned port.
    std::uint32_t backlog{128};
    std::uint32_t operation_timeout_ms{5000}; // Total exchange deadline; 1..30000.
    vix::http::Limits limits{};
  };

  using Handler = std::function<vix::Result<vix::http::Response>(const vix::http::Request &)>;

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
}
