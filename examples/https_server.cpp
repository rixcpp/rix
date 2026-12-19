/**
 * @file https_server.cpp
 * @brief Basic HTTPS server example for Rix.
 *
 * @details
 * Demonstrates the initialization, execution, and shutdown
 * of a single-connection HTTPS server using the Rix API
 * and the TLS facilities provided by Vix.
 *
 * This example provides:
 * - Command-line TCP port configuration.
 * - Numeric port validation.
 * - TLS certificate chain configuration.
 * - TLS private key configuration.
 * - HTTPS server initialization.
 * - Local endpoint discovery.
 * - HTTP request handling over TLS.
 * - HTTP response construction.
 * - Explicit server shutdown.
 * - Console output through vix::print.
 *
 * @par Command-line arguments
 * The program accepts three positional arguments:
 * - TCP listening port.
 * - Path to the TLS certificate chain.
 * - Path to the corresponding private key.
 *
 * Port 0 requests an available port from the operating system.
 *
 * @par TLS configuration
 * The certificate chain and private key are supplied
 * through vix::tls::TlsServerOptions.
 *
 * TLS configuration and server initialization are
 * performed by HttpsServer::start().
 *
 * @par Request handling
 * Requests targeting /health return a plain-text
 * response containing RIX_SECURE_OK.
 *
 * Other request targets receive HTTP 404 with
 * NOT_FOUND in the response body.
 *
 * @par Server execution
 * The server processes one connection through
 * HttpsServer::serve_one().
 *
 * After the operation completes, the listening
 * server is explicitly closed.
 *
 * @par Output
 * The selected TCP port is reported using the format:
 *
 * LISTENING <port>
 *
 * Standard output is explicitly flushed after this
 * message so external integration tests can detect
 * server readiness.
 *
 * @par Error handling
 * Invalid arguments and initialization failures
 * cause the program to return exit code 2.
 *
 * Request-processing or shutdown failures
 * cause the program to return exit code 1.
 *
 * Diagnostic messages are written using vix::print.
 *
 * @par Security
 * The example uses TLS server configuration provided
 * by Vix.
 *
 * Production deployments require appropriate
 * certificate management, private key protection,
 * and secure server configuration.
 *
 * @see rix::HttpsServer
 * @see rix::ServerConfig
 * @see vix::tls::TlsServerOptions
 * @see vix::http::Request
 * @see vix::http::Response
 * @see vix::print
 */

#include <rix/HttpsServer.hpp>
#include <vix/Print.hpp>

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string_view>
#include <utility>

namespace
{
  bool port_from(
      std::string_view text,
      std::uint16_t &port)
  {
    unsigned value{};

    const auto parsed = std::from_chars(
        text.data(),
        text.data() + text.size(),
        value);

    if (parsed.ec != std::errc{} ||
        parsed.ptr != text.data() + text.size() ||
        value > 65535)
    {
      return false;
    }

    port = static_cast<std::uint16_t>(value);

    return true;
  }

  vix::Result<vix::http::Response> handle(
      const vix::http::Request &request)
  {
    vix::http::Response response;

    const std::string_view body = request.target == "/health"
                                      ? "RIX_SECURE_OK"
                                      : "NOT_FOUND";

    if (request.target != "/health")
    {
      response.status_code = 404;
      response.reason = "Not Found";
    }

    response.headers.push_back({"Content-Type",
                                "text/plain"});

    for (char c : body)
    {
      response.body.push_back(
          static_cast<std::byte>(c));
    }

    return response;
  }

} // namespace

int main(int argc, char **argv)
{
  rix::ServerConfig config;

  if (argc != 4 ||
      !port_from(argv[1], config.port))
  {
    (void)vix::print(
        "usage: https_example <port|0> <certificate.pem> <key.pem>");

    return 2;
  }

  vix::tls::TlsServerOptions tls;

  tls.certificate_chain_file = argv[2];
  tls.private_key_file = argv[3];

  auto started = rix::HttpsServer::start(
      std::move(config),
      std::move(tls));

  if (!started)
  {
    (void)vix::print(started.error().message());

    return 2;
  }

  auto server = started.take();

  auto endpoint = server.local_endpoint();

  if (!endpoint)
    return 2;

  if (!vix::print(
          "LISTENING",
          endpoint.value().port()) ||
      std::fflush(stdout) != 0)
  {
    return 2;
  }

  auto served = server.serve_one(handle);

  if (!served)
  {
    (void)vix::print(served.error().message());
  }

  auto closed = server.close();

  if (!closed)
  {
    (void)vix::print(closed.error().message());
  }

  return served && closed ? 0 : 1;
}
