#include "ServerInternal.hpp"

#include <vix/network/Address.hpp>

namespace rix::detail
{
  vix::Result<void> validate_message_limits(const vix::http::Limits &limits)
  {
    const vix::http::Limits maximum{};
    const auto within = [](std::size_t value, std::size_t cap)
    { return value > 0 && value <= cap; };
    if (limits.request_body_bytes > maximum.request_body_bytes ||
        limits.response_body_bytes > maximum.response_body_bytes ||
        !within(limits.start_line_bytes, maximum.start_line_bytes) ||
        !within(limits.header_bytes, maximum.header_bytes) ||
        !within(limits.header_fields, maximum.header_fields) ||
        !within(limits.trailer_bytes, maximum.trailer_bytes) ||
        !within(limits.trailer_fields, maximum.trailer_fields) ||
        !within(limits.total_decoded_message_bytes,
                maximum.total_decoded_message_bytes) ||
        !within(limits.serialized_message_bytes,
                maximum.serialized_message_bytes))
      return vix::Error{invalid_configuration,
                        "HTTP message limits exceed Vix bounds or have a zero required ceiling"};
    if (limits.request_body_bytes > limits.total_decoded_message_bytes ||
        limits.response_body_bytes > limits.serialized_message_bytes ||
        limits.header_bytes > limits.total_decoded_message_bytes ||
        limits.header_bytes > limits.serialized_message_bytes ||
        limits.start_line_bytes > limits.total_decoded_message_bytes)
      return vix::Error{invalid_configuration,
                        "HTTP message limits contain incompatible ceilings"};
    return vix::Result<void>::success();
  }

  vix::Result<ListenerBundle> open_listener(const ServerConfig &config,
                                            bool cooperative)
  {
    if (config.bind_address.empty())
      return vix::Error{invalid_configuration, "bind address must be a numeric IP address"};
    if (config.backlog == 0)
      return vix::Error{invalid_configuration, "listen backlog must be positive"};
    if (config.operation_timeout_ms == 0 || config.operation_timeout_ms > 30000)
      return vix::Error{invalid_configuration, "operation timeout must be 1..30000 ms"};
    auto limits = validate_message_limits(config.limits);
    if (!limits) return limits.error();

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
