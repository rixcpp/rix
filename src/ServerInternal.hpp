#if !defined(RIX_SERVER_INTERNAL_HPP)
#define RIX_SERVER_INTERNAL_HPP

/**
 * @file ServerInternal.hpp
 * @brief Internal HTTP server operations and resource management for Rix.
 *
 * @details
 * Defines the internal utilities shared by the sequential
 * HTTP and HTTPS server implementations.
 *
 * This file provides:
 * - Network provider and TCP listener resource grouping.
 * - TCP listener initialization declarations.
 * - HTTP message limit validation declarations.
 * - Network operation deadline configuration.
 * - Sequential HTTP request-response exchange execution.
 * - Cancellation and network completion handling.
 *
 * @par Network initialization
 * Server resources are created through open_listener(),
 * which initializes the network provider and TCP listener
 * according to the supplied server configuration.
 *
 * @par Request processing
 * The serve_exchange() template coordinates a complete
 * HTTP exchange using an existing Vix network provider.
 *
 * Processing includes connection acceptance, request
 * reception, application handler execution, response
 * transmission, and session closure.
 *
 * @par Cancellation and deadlines
 * Network operations use a cancellation token and
 * a finite deadline derived from ServerConfig.
 *
 * Vix operation completion states are inspected to
 * distinguish successful execution, cancellation,
 * and operation failures.
 *
 * @par Resource management
 * Network resources are owned by Vix resource objects.
 *
 * Session and operation ownership is transferred
 * explicitly through the Vix Result and operation APIs.
 *
 * @par Error handling
 * Internal operations return vix::Result<T>.
 *
 * Configuration, cancellation, network, and HTTP
 * processing failures are propagated to callers.
 *
 * @note
 * This header contains internal implementation utilities.
 * It is not intended as a public application interface.
 *
 * @see ServerConfig
 * @see HttpServer
 * @see HttpsServer
 */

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

  [[nodiscard]]
  vix::Result<ListenerBundle> open_listener(
      const ServerConfig &,
      bool cooperative = true);

  [[nodiscard]]
  vix::Result<void> validate_message_limits(
      const vix::http::Limits &);

  [[nodiscard]]
  inline vix::Result<vix::network::OperationOptions>
  operation_options(
      const ServerConfig &config,
      vix::CancellationToken cancellation)
  {
    auto deadline = vix::Deadline::try_after(
        vix::MonotonicClock::now(),
        vix::Duration::milliseconds(
            config.operation_timeout_ms));

    if (!deadline)
    {
      return vix::Error{
          invalid_configuration,
          "cannot establish a finite server deadline"};
    }

    vix::network::OperationOptions options;

    options.cancellation = std::move(cancellation);
    options.deadline = *deadline;

    return options;
  }

  template <typename Session>
  [[nodiscard]]
  vix::Result<void> serve_exchange(
      vix::network::Provider &provider,
      vix::Result<vix::network::Operation<Session>>
          accepted_operation,
      const Handler &handler,
      vix::network::OperationOptions options)
  {
    if (!accepted_operation)
      return accepted_operation.error();

    auto accepted = vix::network::run(
        provider,
        accepted_operation.take());

    if (!accepted)
      return accepted.error();

    if (accepted.value().status() ==
        vix::CompletionStatus::Failure)
    {
      return accepted.value().error();
    }

    if (accepted.value().status() ==
        vix::CompletionStatus::Cancelled)
    {
      return vix::Error{
          operation_cancelled,
          "server accept was cancelled"};
    }

    auto session = accepted.take().take();

    auto request_operation = session.receive_request(options);

    if (!request_operation)
      return request_operation.error();

    auto received = vix::network::run(
        provider,
        request_operation.take());

    if (!received)
      return received.error();

    if (received.value().status() ==
        vix::CompletionStatus::Failure)
    {
      return received.value().error();
    }

    if (received.value().status() ==
        vix::CompletionStatus::Cancelled)
    {
      return vix::Error{
          operation_cancelled,
          "server receive was cancelled"};
    }

    auto request = received.take().take();

    auto response = handler(request);

    if (!response)
      return response.error();

    auto send_operation = session.send_response(
        response.value(),
        options);

    if (!send_operation)
      return send_operation.error();

    auto sent = vix::network::run(
        provider,
        send_operation.take());

    if (!sent)
      return sent.error();

    if (sent.value().status() ==
        vix::CompletionStatus::Failure)
    {
      return sent.value().error();
    }

    if (sent.value().status() ==
        vix::CompletionStatus::Cancelled)
    {
      return vix::Error{
          operation_cancelled,
          "server response was cancelled"};
    }

    session.close();

    return vix::Result<void>::success();
  }

} // namespace rix::detail

#endif // RIX_SERVER_INTERNAL_HPP
