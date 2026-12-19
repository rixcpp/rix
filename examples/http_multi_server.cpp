/**
 * @file http_multi_server.cpp
 * @brief Concurrent HTTP server example for Rix.
 *
 * @details
 * Demonstrates the configuration and execution of a
 * concurrent HTTP server using the Rix server API.
 *
 * This example provides:
 * - HTTP server initialization.
 * - Configurable TCP listening port.
 * - Active connection capacity limits.
 * - Handler worker configuration.
 * - Pending handler capacity limits.
 * - Network operation deadlines.
 * - Server shutdown timeout configuration.
 * - Optional logical message memory reservations.
 * - Optional HTTP keep-alive configuration.
 * - Optional HTTP streaming support.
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
 * - Optional reserved message memory budget in bytes.
 *
 * @par Optional features
 * The --keep-alive option enables configurable HTTP
 * connection reuse.
 *
 * The --stream option enables the streaming behavior
 * implemented by the shared example infrastructure.
 *
 * @par Server execution
 * The server is initialized through
 * HttpConcurrentServer::start().
 *
 * After successful initialization, execution is delegated
 * to the shared serve_until_input() helper.
 *
 * @par Error handling
 * Invalid command-line arguments and server initialization
 * failures cause the program to return exit code 2.
 *
 * Diagnostic messages are written using vix::print.
 *
 * @par Resource management
 * The concurrent server owns its listening endpoint
 * and manages accepted connections according to
 * the configured resource limits.
 *
 * @see rix::HttpConcurrentServer
 * @see rix::ConcurrentServerConfig
 * @see rix::example::serve_until_input
 * @see vix::print
 */

#include <rix/Server.hpp>
#include <vix/Print.hpp>

#include "MultiExample.hpp"

#include <cstdint>
#include <string_view>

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

  if (numeric_argc != 7 && numeric_argc != 8)
  {
    (void)vix::print(
        "usage: http_multi_example <port> <max-active> <workers> "
        "<pending-handlers> <deadline-ms> <stop-wait-ms> "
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

  rix::ConcurrentServerConfig config;

  if (values[0] > 65535)
    return 2;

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

  if (numeric_argc == 8 &&
      !rix::example::number(argv[7], budget))
  {
    return 2;
  }

  if (numeric_argc == 8)
  {
    config.max_reserved_message_bytes = budget;
  }

  auto created = rix::HttpConcurrentServer::start(config);

  if (!created)
  {
    (void)vix::print(created.error().message());

    return 2;
  }

  return rix::example::serve_until_input(
      created.take(),
      "RIX_MULTI_OK",
      values[5],
      stream);
}
