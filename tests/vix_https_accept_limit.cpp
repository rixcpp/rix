/**
 * @file vix_https_accept_limit.cpp
 * @brief Standalone HTTPS connection acceptance and TLS handshake reproducer.
 *
 * @details
 * Provides a standalone test program for investigating
 * the interaction between TCP connection acceptance and
 * TLS handshake processing in Vix HTTPS.
 *
 * This test does not depend on the Rix framework.
 * It uses the Vix Networking, HTTP, and TLS facilities
 * directly to reproduce and observe HTTPS accept behavior.
 *
 * This file provides:
 * - TLS server configuration from certificate files.
 * - Network provider and TCP listener initialization.
 * - Automatic allocation of a local listening port.
 * - HTTPS connection acceptance with finite deadlines.
 * - TLS handshake completion observation.
 * - Session closure after successful acceptance.
 * - Explicit network resource cleanup.
 *
 * @par Test execution
 * The program accepts two command-line arguments:
 * - Path to the TLS certificate chain.
 * - Path to the corresponding private key.
 *
 * The server binds to 127.0.0.1 using an operating-system-
 * assigned port and prints the selected port.
 *
 * Three HTTPS acceptance attempts are performed,
 * each with a two-second operation deadline.
 *
 * @par Test output
 * The program reports:
 * - LISTENING followed by the selected TCP port.
 * - ACCEPTED followed by the attempt index on success.
 * - FAILED followed by the attempt index otherwise.
 *
 * @par Exit codes
 * - 0: Test loop completed and resources closed successfully.
 * - 2: Invalid arguments or initialization failure.
 * - 3: HTTPS operation preparation or execution failure.
 * - 4: Network resource cleanup failure.
 *
 * @par Build
 * @code{.sh}
 * vix build tests/vix_https_accept_limit.cpp -o /tmp/vix-accept-limit
 * @endcode
 *
 * @note
 * This program is intended for reproducing and investigating
 * Vix HTTPS behavior rather than testing Rix application routing.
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

  for (int index = 0; index < 3; ++index)
  {
    vix::http::ServerOptions options;

    options.operation.deadline =
        vix::Deadline::try_after(
            vix::MonotonicClock::now(),
            vix::Duration::seconds(2));

    auto prepared = vix::http::https_accept(
        provider.value(),
        listener.value(),
        tls.value(),
        options);

    if (!prepared)
      return 3;

    auto observed = vix::network::run(
        provider.value(),
        prepared.take());

    if (!observed)
      return 3;

    auto completion = observed.take();

    if (completion.status() ==
        vix::CompletionStatus::Success)
    {
      auto session = completion.take();

      session.close();

      std::cout
          << "ACCEPTED "
          << index
          << std::endl;
    }
    else
    {
      std::cout
          << "FAILED "
          << index
          << std::endl;
    }
  }

  if (!listener.value().close())
    return 4;

  if (!provider.value().shutdown())
    return 4;

  return 0;
}
