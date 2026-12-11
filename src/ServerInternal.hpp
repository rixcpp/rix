#pragma once

#include <rix/Server.hpp>
#include <vix/Completion.hpp>
#include <vix/Deadline.hpp>
#include <vix/Duration.hpp>
#include <vix/MonotonicClock.hpp>
#include <vix/network/Operation.hpp>

#include <utility>

namespace rix::detail
{
  struct ListenerBundle
  {
    vix::network::Provider provider;
    vix::network::TcpListener listener;
  };

  [[nodiscard]] vix::Result<ListenerBundle> open_listener(const ServerConfig &,
                                                          bool cooperative = true);
  [[nodiscard]] vix::Result<void> validate_message_limits(const vix::http::Limits &);

  [[nodiscard]] inline vix::Result<vix::network::OperationOptions>
  operation_options(const ServerConfig &config, vix::CancellationToken cancellation)
  {
    auto deadline = vix::Deadline::try_after(vix::MonotonicClock::now(),
        vix::Duration::milliseconds(config.operation_timeout_ms));
    if (!deadline)
      return vix::Error{invalid_configuration, "cannot establish a finite server deadline"};
    vix::network::OperationOptions options;
    options.cancellation = std::move(cancellation);
    options.deadline = *deadline;
    return options;
  }

  template <typename Session>
  [[nodiscard]] vix::Result<void> serve_exchange(
      vix::network::Provider &provider,
      vix::Result<vix::network::Operation<Session>> accepted_operation,
      const Handler &handler, vix::network::OperationOptions options)
  {
    if (!accepted_operation) return accepted_operation.error();
    auto accepted = vix::network::run(provider, accepted_operation.take());
    if (!accepted) return accepted.error();
    if (accepted.value().status() == vix::CompletionStatus::Failure)
      return accepted.value().error();
    if (accepted.value().status() == vix::CompletionStatus::Cancelled)
      return vix::Error{operation_cancelled, "server accept was cancelled"};
    auto session = accepted.take().take();

    auto request_operation = session.receive_request(options);
    if (!request_operation) return request_operation.error();
    auto received = vix::network::run(provider, request_operation.take());
    if (!received) return received.error();
    if (received.value().status() == vix::CompletionStatus::Failure)
      return received.value().error();
    if (received.value().status() == vix::CompletionStatus::Cancelled)
      return vix::Error{operation_cancelled, "server receive was cancelled"};
    auto request = received.take().take();

    auto response = handler(request);
    if (!response) return response.error();
    auto send_operation = session.send_response(response.value(), options);
    if (!send_operation) return send_operation.error();
    auto sent = vix::network::run(provider, send_operation.take());
    if (!sent) return sent.error();
    if (sent.value().status() == vix::CompletionStatus::Failure)
      return sent.value().error();
    if (sent.value().status() == vix::CompletionStatus::Cancelled)
      return vix::Error{operation_cancelled, "server response was cancelled"};
    session.close();
    return vix::Result<void>::success();
  }
}
