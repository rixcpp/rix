#include <rix/HttpsServer.hpp>
#include "MultiExample.hpp"

#include <iostream>

int main(int argc, char **argv)
{
  if (argc != 9 && argc != 10)
  {
    std::cerr << "usage: https_multi_example <port> <max-active> <workers> "
                 "<pending-handlers> <deadline-ms> <stop-wait-ms> <cert> <key> "
                 "[message-budget-bytes]\n";
    return 2;
  }
  std::uint32_t values[6]{};
  for (int index = 0; index < 6; ++index)
    if (!rix::example::number(argv[index + 1], values[index])) return 2;
  if (values[0] > 65535) return 2;
  rix::ConcurrentServerConfig config;
  config.port = static_cast<std::uint16_t>(values[0]);
  config.max_active_connections = values[1];
  config.handler_workers = values[2];
  config.pending_handlers = values[3];
  config.operation_timeout_ms = values[4];
  std::uint32_t budget{};
  if (argc == 10 && !rix::example::number(argv[9], budget)) return 2;
  if (argc == 10) config.max_reserved_message_bytes = budget;
  vix::tls::TlsServerOptions tls;
  tls.certificate_chain_file = argv[7];
  tls.private_key_file = argv[8];
  auto created = rix::HttpsConcurrentServer::start(config, std::move(tls));
  if (!created)
  {
    std::cerr << created.error().message() << '\n';
    return 2;
  }
  return rix::example::serve_until_input(created.take(), "RIX_MULTI_SECURE_OK", values[5]);
}
