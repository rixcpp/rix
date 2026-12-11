#include <rix/Server.hpp>
#include "MultiExample.hpp"

#include <iostream>

int main(int argc, char **argv)
{
  if (argc != 7 && argc != 8)
  {
    std::cerr << "usage: http_multi_example <port> <max-active> <workers> "
                 "<pending-handlers> <deadline-ms> <stop-wait-ms> [message-budget-bytes]\n";
    return 2;
  }
  std::uint32_t values[6]{};
  for (int index = 0; index < 6; ++index)
    if (!rix::example::number(argv[index + 1], values[index])) return 2;
  rix::ConcurrentServerConfig config;
  if (values[0] > 65535) return 2;
  config.port = static_cast<std::uint16_t>(values[0]);
  config.max_active_connections = values[1];
  config.handler_workers = values[2];
  config.pending_handlers = values[3];
  config.operation_timeout_ms = values[4];
  std::uint32_t budget{};
  if (argc == 8 && !rix::example::number(argv[7], budget)) return 2;
  if (argc == 8) config.max_reserved_message_bytes = budget;
  auto created = rix::HttpConcurrentServer::start(config);
  if (!created)
  {
    std::cerr << created.error().message() << '\n';
    return 2;
  }
  return rix::example::serve_until_input(created.take(), "RIX_MULTI_OK", values[5]);
}
