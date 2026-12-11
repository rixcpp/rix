# Rix

Rix is a resource-efficient C++ web framework built on Vix. Powerful
applications should not require powerful hardware. Rix composes the Vix
Standard, Network, HTTP and TLS Domains into web application infrastructure;
Vix retains ownership of transport, protocol parsing, cryptography and
concurrency mechanisms.

## Current maturity

**Implemented:** a C++20 native Vix library with a bounded, sequential HTTP
server and a separately linked HTTPS server. Each `serve_one` call accepts one
connection, receives one request, calls a user handler, sends one response and
retires the connection. The server can be called again for another connection.
The library owns its listener and cooperative Network provider, and exposes
explicit `close()` and cancellation. HTTPS uses Vix's authenticated TLS
configuration and HTTP/TLS composition.

**Validated:** Linux x86-64 with the installed Vix
`3.0.0-dev.57417fc5` Toolchain, GCC 13.3, and external `curl` client checks.
The initial checks cover HTTP and HTTPS exchanges, certificate trust and peer
name verification, occupied ports, disconnection, shutdown and repeated runs.
They do not establish general production readiness.

**Limited:** `serve_one` blocks its calling thread while Vix progresses the
cooperative provider. Create, serve and close the server on the same thread.
The exchange has a finite total deadline (default 5 seconds, maximum 30
seconds); the listener itself stays open until `close()`. A failed handler
returns its Vix error and the connection is retired. Handler exceptions are
not translated into `vix::Result` errors. No persistent sessions, streaming,
parallel accept loop or unbounded queue is exposed.

**Planned:** a qualified multi-connection execution policy and the additional
web application facilities needed by the official Vix Registry. See
[Server architecture](docs/architecture/server-foundation.md) for the current
contracts and remaining requirements.

HTTP and TLS are official integrated Vix 3 Domains. Their integration does
not imply that every capability or platform is production qualified. The
installed Vix distribution currently retains legacy `Experimental` CMake
component and target names for compatibility.

## Build and run

Install a complete Vix 3 Toolchain and a compatible C++20 compiler. From this
repository:

```sh
vix build
vix test --verbose
vix run http_example -- 8080
```

In another terminal, use `curl http://127.0.0.1:8080/health`. The example
serves one request and exits. Port `0` asks the operating system to select an
available port; the example prints `LISTENING <port>`.

For HTTPS, supply a certificate chain and matching private key:

```sh
vix run https_example -- 8443 server.pem server-key.pem
curl --cacert server.pem --resolve localhost:8443:127.0.0.1 \
  https://localhost:8443/health
```

The certificate must identify `localhost` for this request. The examples
are for interoperability testing and are not persistent services.

Run the bounded integration workflow with `python3 tests/integration.py`.
It creates a temporary local certificate and writes detailed observations to
its artifact directory. The HTTP library is exported as package target
`http`; the HTTPS library is exported as `https` in `vix.package.toml`.

## Server API

`<rix/Server.hpp>` defines `ServerConfig`, `Handler` and `HttpServer`.
`<rix/HttpsServer.hpp>` defines `HttpsServer`. Both server types are move-only
and expose `start`, `local_endpoint`, `serve_one` and `close`. Start validates
the numeric bind address, backlog and deadline. It reports Vix errors for
listen failures. `serve_one` returns `vix::Result<void>`; Vix operation
failures keep their original error identity, while Rix defines identities for
invalid configuration, a closed server, an empty handler and cancellation.

See [the HTTP example](examples/http_server.cpp) and
[the HTTPS example](examples/https_server.cpp) for complete handlers.

## License

Rix is distributed under the existing [MIT License](LICENSE).
