#include <vix/Duration.hpp>
#include <vix/MonotonicClock.hpp>
#include <vix/http/Https.hpp>
#include <vix/network/Address.hpp>
#include <vix/network/Provider.hpp>

#include <cstddef>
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
  for (int index = 0; index < 6; ++index)
  {
    vix::http::ServerOptions options;
    options.operation.deadline = vix::Deadline::try_after(
        vix::MonotonicClock::now(), vix::Duration::seconds(2));
    auto accepted = vix::http::https_accept(provider.value(), listener.value(),
                                            tls.value(), options);
    if (!accepted) return 3;
    auto admission = vix::network::run(provider.value(), accepted.take());
    if (!admission) return 3;
    if (admission.value().status() != vix::CompletionStatus::Success)
      continue;
    auto session = admission.value().take();
    auto prepared = session.receive_request(options.operation);
    if (prepared)
    {
      auto received = vix::network::run(provider.value(), prepared.take());
      if (received && received.value().status() == vix::CompletionStatus::Success)
      {
        vix::http::Response response;
        response.body.push_back(std::byte{'x'});
        auto send = session.send_response(response, options.operation);
        if (send) (void)vix::network::run(provider.value(), send.take());
      }
    }
    session.close();
  }
  (void)listener.value().close();
  (void)provider.value().shutdown();
  return 0;
}
