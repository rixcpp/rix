/**
 * @file https_multi_server.cpp
 * @brief Concurrent HTTPS server example for Rix.
 *
 * @details
 * Demonstrates the configuration and execution of a
 * concurrent HTTPS server using the Rix server API
 * and the TLS facilities provided by Vix.
 *
 * This example provides:
 * - HTTPS server initialization.
 * - TLS certificate and private key configuration.
 * - Configurable TCP listening port.
 * - Active connection capacity limits.
 * - Handler worker configuration.
 * - Pending handler capacity limits.
 * - Network operation deadlines.
 * - Server shutdown timeout configuration.
 * - Optional logical message memory reservations.
 * - Optional HTTP keep-alive configuration.
 * - Optional HTTPS streaming support.
 * - Console diagnostics through vix::print.
 *
 * @par Command-line arguments
 * The program accepts the following positional arguments:
 * - TCP listening port.
 * - Maximum active connections.
 * - Number of handler workers.
 * - Maximum pending handlers.
 * - Network operation timeout in milliseconds.
 * - Server stop wait time in milliseconds.
 * - TLS certificate chain file.
 * - TLS private key file.
 * - Optional reserved message memory budget in bytes.
 *
 * @par Optional features
 * The --keep-alive option configures HTTP connection
 * reuse over established TLS sessions.
 *
 * The --stream option enables the streaming behavior
 * implemented by the shared example infrastructure.
 *
 * @par TLS configuration
 * The TLS certificate chain and private key are supplied
 * through TlsServerOptions.
 *
 * TLS configuration and server initialization are handled
 * by HttpsConcurrentServer::start().
 *
 * @par Server execution
 * After successful initialization, execution is delegated
 * to the shared serve_until_input() helper.
 *
 * @par Error handling
 * Invalid arguments and server initialization failures
 * cause the program to return exit code 2.
 *
 * Diagnostic messages are written using vix::print.
 *
 * @par Resource management
 * The concurrent HTTPS server manages accepted connections,
 * TLS sessions, and handler execution according to the
 * configured resource limits.
 *
 * @see rix::HttpsConcurrentServer
 * @see rix::ConcurrentServerConfig
 * @see rix::example::serve_until_input
 * @see vix::tls::TlsServerOptions
 * @see vix::print
 */

#include <rix/HttpsServer.hpp>
#include <vix/Print.hpp>

#include "MultiExample.hpp"

#include <cstdint>
#include <string_view>
#include <utility>

int main(int argc, char **argv)
{
  bool stream = false;
  std::string_view keep_alive;

  int numeric_argc = argc;

  while (numeric_argc > 1)
  {
    const std::string_view option{
        argv[numeric_argc - 1]};

    if (option == "--stream" && !stream)
    {
      stream = true;
    }
    else if (option.starts_with("--keep-alive") &&
             keep_alive.empty())
    {
      keep_alive = option;
    }
    else
    {
      break;
    }

    --numeric_argc;
  }

  if (numeric_argc != 9 && numeric_argc != 10)
  {
    (void)vix::print(
        "usage: https_multi_example <port> <max-active> <workers> "
        "<pending-handlers> <deadline-ms> <stop-wait-ms> <cert> <key> "
        "[message-budget-bytes] [--keep-alive[=max-requests,idle-ms]] "
        "[--stream]");

    return 2;
  }

  std::uint32_t values[6]{};

  for (int index = 0; index < 6; ++index)
  {
    if (!rix::example::number(
            argv[index + 1],
            values[index]))
    {
      return 2;
    }
  }

  if (values[0] > 65535)
    return 2;

  rix::ConcurrentServerConfig config;

  config.port = static_cast<std::uint16_t>(values[0]);
  config.max_active_connections = values[1];
  config.handler_workers = values[2];
  config.pending_handlers = values[3];
  config.operation_timeout_ms = values[4];

  if (!keep_alive.empty() &&
      !rix::example::configure_keep_alive(
          keep_alive,
          config))
  {
    return 2;
  }

  std::uint32_t budget{};

  if (numeric_argc == 10 &&
      !rix::example::number(argv[9], budget))
  {
    return 2;
  }

  if (numeric_argc == 10)
  {
    config.max_reserved_message_bytes = budget;
  }

  vix::tls::TlsServerOptions tls;

  tls.certificate_chain_file = argv[7];
  tls.private_key_file = argv[8];

  auto created = rix::HttpsConcurrentServer::start(
      config,
      std::move(tls));

  if (!created)
  {
    (void)vix::print(created.error().message());

    return 2;
  }

  return rix::example::serve_until_input(
      created.take(),
      "RIX_MULTI_SECURE_OK",
      values[5],
      stream);
}
