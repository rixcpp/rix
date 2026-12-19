/**
 * @file vix_https_tsan_retirement.cpp
 * @brief HTTPS session lifecycle and retirement test for Vix.
 *
 * @details
 * Provides a standalone test program for exercising HTTPS
 * connection acceptance, request processing, response
 * transmission, and session retirement.
 *
 * The test uses Vix Networking, HTTP, and TLS components
 * directly, without depending on the Rix application layer.
 *
 * This file provides:
 * - TLS server initialization from certificate files.
 * - TCP listener creation on the local loopback interface.
 * - HTTPS connection acceptance and TLS negotiation.
 * - HTTP request reception over authenticated TLS sessions.
 * - HTTP response transmission.
 * - Explicit session closure.
 * - Network provider and listener cleanup.
 *
 * @par Execution model
 * The server binds to 127.0.0.1 using an operating-system-
 * assigned port.
 *
 * Six HTTPS acceptance attempts are performed sequentially,
 * each using a two-second operation deadline.
 *
 * Successful TLS sessions proceed to HTTP request processing.
 * A response is attempted when request reception succeeds.
 *
 * @par Session lifecycle
 * Each successfully accepted session is explicitly closed
 * after its request-processing attempt.
 *
 * This exercises the lifecycle of network and TLS resources
 * during repeated connection creation and retirement.
 *
 * @par Concurrency testing
 * The program can be used as part of ThreadSanitizer (TSan)
 * testing to investigate synchronization and lifetime issues
 * in the underlying Vix HTTPS implementation.
 *
 * A successful execution alone does not establish that
 * the implementation is free from data races.
 *
 * @par Error handling
 * Initialization and acceptance failures are reported
 * through process exit codes.
 *
 * Request reception and response transmission failures
 * do not necessarily terminate the test loop.
 *
 * @par Exit codes
 * - 0: The test loop completed.
 * - 2: Invalid arguments or initialization failure.
 * - 3: HTTPS acceptance preparation or execution failure.
 *
 * @note
 * This program is a diagnostic test for Vix HTTPS
 * resource management, not an HTTP application test.
 *
 * @see vix::http::https_accept
 * @see vix::tls::TlsServerConfig
 * @see vix::network::Provider
 */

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
  if (argc != 3)
    return 2;

  vix::tls::TlsServerOptions tls_options;

  tls_options.certificate_chain_file = argv[1];
  tls_options.private_key_file = argv[2];

  auto tls = vix::tls::TlsServerConfig::create(
      std::move(tls_options));

  auto provider = vix::network::Provider::create();

  auto address = vix::network::Address::parse(
      "127.0.0.1");

  if (!tls || !provider || !address)
    return 2;

  auto endpoint = vix::network::Endpoint::create(
      address.take(),
      0);

  if (!endpoint)
    return 2;

  auto listener = provider.value().listen(
      endpoint.value());

  if (!listener)
    return 2;

  auto bound = listener.value().local_endpoint();

  if (!bound)
    return 2;

  std::cout
      << "LISTENING "
      << bound.value().port()
      << std::endl;

  for (int index = 0; index < 6; ++index)
  {
    vix::http::ServerOptions options;

    options.operation.deadline =
        vix::Deadline::try_after(
            vix::MonotonicClock::now(),
            vix::Duration::seconds(2));

    auto accepted = vix::http::https_accept(
        provider.value(),
        listener.value(),
        tls.value(),
        options);

    if (!accepted)
      return 3;

    auto admission = vix::network::run(
        provider.value(),
        accepted.take());

    if (!admission)
      return 3;

    if (admission.value().status() !=
        vix::CompletionStatus::Success)
    {
      continue;
    }

    auto session = admission.value().take();

    auto prepared = session.receive_request(
        options.operation);

    if (prepared)
    {
      auto received = vix::network::run(
          provider.value(),
          prepared.take());

      if (received &&
          received.value().status() ==
              vix::CompletionStatus::Success)
      {
        vix::http::Response response;

        response.body.push_back(std::byte{'x'});

        auto send = session.send_response(
            response,
            options.operation);

        if (send)
        {
          (void)vix::network::run(
              provider.value(),
              send.take());
        }
      }
    }

    session.close();
  }

  (void)listener.value().close();
  (void)provider.value().shutdown();

  return 0;
}
