#include <rix/HttpsServer.hpp>

#include <charconv>
#include <cstddef>
#include <iostream>
#include <string_view>

namespace
{
  bool port_from(std::string_view text, std::uint16_t &port)
  {
    unsigned value{};
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || value > 65535)
      return false;
    port = static_cast<std::uint16_t>(value);
    return true;
  }

  vix::Result<vix::http::Response> handle(const vix::http::Request &request)
  {
    vix::http::Response response;
    const std::string_view body = request.target == "/health" ? "RIX_SECURE_OK" : "NOT_FOUND";
    if (request.target != "/health")
    {
      response.status_code = 404;
      response.reason = "Not Found";
    }
    response.headers.push_back({"Content-Type", "text/plain"});
    for (char c : body) response.body.push_back(static_cast<std::byte>(c));
    return response;
  }
}

int main(int argc, char **argv)
{
  rix::ServerConfig config;
  if (argc != 4 || !port_from(argv[1], config.port))
  {
    std::cerr << "usage: https_example <port|0> <certificate.pem> <key.pem>\n";
    return 2;
  }
  vix::tls::TlsServerOptions tls;
  tls.certificate_chain_file = argv[2];
  tls.private_key_file = argv[3];
  auto started = rix::HttpsServer::start(std::move(config), std::move(tls));
  if (!started)
  {
    std::cerr << started.error().message() << '\n';
    return 2;
  }
  auto server = started.take();
  auto endpoint = server.local_endpoint();
  if (!endpoint) return 2;
  std::cout << "LISTENING " << endpoint.value().port() << std::endl;
  auto served = server.serve_one(handle);
  if (!served) std::cerr << served.error().message() << '\n';
  auto closed = server.close();
  if (!closed) std::cerr << closed.error().message() << '\n';
  return served && closed ? 0 : 1;
}
