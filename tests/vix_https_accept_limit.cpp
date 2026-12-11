// Standalone Vix-only reproducer for HTTPS accept/handshake coupling.
// Build with: vix build tests/vix_https_accept_limit.cpp -o /tmp/vix-accept-limit
#include <vix/Duration.hpp>
#include <vix/MonotonicClock.hpp>
#include <vix/http/Https.hpp>
#include <vix/network/Address.hpp>
#include <vix/network/Provider.hpp>

#include <iostream>
#include <utility>

int main(int argc, char **argv)
{
  if (argc != 3) return 2;
  vix::tls::TlsServerOptions tls_options;
  tls_options.certificate_chain_file = argv[1];
  tls_options.private_key_file = argv[2];
  auto tls = vix::tls::TlsServerConfig::create(std::move(tls_options));
  auto provider = vix::network::Provider::create();
  auto address = vix::network::Address::parse("127.0.0.1");
  if (!tls || !provider || !address) return 2;
  auto endpoint = vix::network::Endpoint::create(address.take(), 0);
  if (!endpoint) return 2;
  auto listener = provider.value().listen(endpoint.value());
  if (!listener) return 2;
  auto bound = listener.value().local_endpoint();
  if (!bound) return 2;
  std::cout << "LISTENING " << bound.value().port() << std::endl;

  for (int index = 0; index < 3; ++index)
  {
    vix::http::ServerOptions options;
    options.operation.deadline = vix::Deadline::try_after(
        vix::MonotonicClock::now(), vix::Duration::seconds(2));
    auto prepared = vix::http::https_accept(provider.value(), listener.value(),
                                             tls.value(), options);
    if (!prepared) return 3;
    auto observed = vix::network::run(provider.value(), prepared.take());
    if (!observed) return 3;
    auto completion = observed.take();
    if (completion.status() == vix::CompletionStatus::Success)
    {
      auto session = completion.take();
      session.close();
      std::cout << "ACCEPTED " << index << std::endl;
    }
    else
      std::cout << "FAILED " << index << std::endl;
  }
  if (!listener.value().close()) return 4;
  if (!provider.value().shutdown()) return 4;
  return 0;
}
