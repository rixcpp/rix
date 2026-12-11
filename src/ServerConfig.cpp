#include "ServerInternal.hpp"

#include <vix/network/Address.hpp>

namespace rix::detail
{
  vix::Result<ListenerBundle> open_listener(const ServerConfig &config,
                                            bool cooperative)
  {
    if (config.bind_address.empty())
      return vix::Error{invalid_configuration, "bind address must be a numeric IP address"};
    if (config.backlog == 0)
      return vix::Error{invalid_configuration, "listen backlog must be positive"};
    if (config.operation_timeout_ms == 0 || config.operation_timeout_ms > 30000)
      return vix::Error{invalid_configuration, "operation timeout must be 1..30000 ms"};

    auto address = vix::network::Address::parse(config.bind_address);
    if (!address)
      return vix::Error{invalid_configuration, "invalid numeric bind address", address.error()};
    auto endpoint = vix::network::Endpoint::create(address.take(), config.port);
    if (!endpoint)
      return vix::Error{invalid_configuration, "invalid bind endpoint", endpoint.error()};
    auto provider = cooperative ? vix::network::Provider::create_cooperative()
                                : vix::network::Provider::create();
    if (!provider) return provider.error();
    auto listener = provider.value().listen(endpoint.value(),
        vix::network::ListenOptions{config.backlog});
    if (!listener)
    {
      auto error = listener.error();
      (void)provider.value().shutdown();
      return error;
    }
    return ListenerBundle{provider.take(), listener.take()};
  }
}
