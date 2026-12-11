# Rix

Rix is a resource-efficient C++ web framework built on Vix. Powerful
applications should not require powerful hardware. Rix composes the Vix
Standard, Network, HTTP and TLS Domains into web application infrastructure;
Vix retains ownership of transport, protocol parsing, cryptography and
concurrency mechanisms.

## Current maturity

**Implemented:** a C++20 native Vix library with both the original sequential
`HttpServer`/`HttpsServer` and bounded multi-connection
`HttpConcurrentServer`/`HttpsConcurrentServer`. Each connection receives one
request and sends at most one response. The concurrent servers use a background
Vix Network provider, one blocking accept caller, asynchronous Vix session
operations, and a fixed-capacity Vix Concurrency resource for handlers.
HTTPS accepts TCP first and uses Vix's independent authenticated handshake
operation. Pending handshakes consume connection capacity.

**Validated:** Linux x86-64 with Vix `3.0.0-dev.010e267d`, GCC
13.3 and external HTTP/TLS clients. Integration checks cover overlapping HTTP
and HTTPS sessions, slow clients and handlers, admission limits, failure
isolation, deadlines, cancellation, shutdown, repeated runs and certificate
identity. Development ASan+UBSan and focused TSan runs passed. This is initial
capability validation, not general production qualification.

**Limited:** the sequential `serve_one` API remains thread-affine. Concurrent
`serve` blocks its caller; `stop` can be called from another thread and may
return `shutdown_incomplete` while a running handler finishes. Handlers cannot
be forcibly terminated. An accepted connection or pending TLS handshake
occupies a bounded slot; excess connections wait in the configured OS listen
backlog. No persistent sessions, streaming, routing or unbounded queue is
exposed.

**Planned:** further interoperability, resource and shutdown qualification and
the additional web application facilities needed by the official Vix Registry. See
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

Run the bounded integration workflows with `python3 tests/integration.py` and
`python3 tests/concurrent_integration.py`. The latter accepts `--development`
to exercise Vix's automatic development sanitizers. Both create temporary
local certificates and write detailed observations. The HTTP library is
exported as package target
`http`; the HTTPS library is exported as `https` in `vix.package.toml`.

## Server API

`<rix/Server.hpp>` defines `ServerConfig`, `Handler` and `HttpServer`.
`<rix/HttpsServer.hpp>` defines `HttpsServer`. Both server types are move-only
and expose `start`, `local_endpoint`, `serve_one` and `close`. Start validates
the numeric bind address, backlog and deadline. It reports Vix errors for
listen failures. `serve_one` returns `vix::Result<void>`; Vix operation
failures keep their original error identity, while Rix defines identities for
invalid configuration, a closed server, an empty handler and cancellation.

`HttpConcurrentServer` and `HttpsConcurrentServer` add `start`,
`local_endpoint`, blocking `serve(Handler)`, `request_stop`, bounded-wait
`stop(wait_ms)`, and `stats`. `ConcurrentServerConfig` sets active connections,
fixed handler workers, pending handler slots and per-session deadlines.
Accepted connections are capped; excess clients remain in the operating
system's bounded listen backlog until capacity frees. A full handler resource
closes the affected session and increments `handler_rejections`. Handlers may
run concurrently and must be thread-safe; Vix Concurrency translates caught
handler exceptions into failed completions. `ConcurrentHandler` receives a
Vix cancellation token and may cooperate with stop and deadline requests.
The original `Handler` form remains usable but has no token. Requests are
owned by the handler work item and responses remain owned through network
completion.

`stop(wait_ms)` cancels active network operations, including pending TLS
handshakes, and stops accepting. It
returns `shutdown_incomplete` when accepted handlers have not retired within
the wait budget; the server remains alive and the caller may retry. Running
C++ handlers are only cooperatively cancellable. The calling thread of
`serve` remains blocked until all accepted handlers retire and Vix resources
shut down. The [multi-connection examples](examples/http_multi_server.cpp)
show the explicit control thread; the HTTPS variant is
[here](examples/https_multi_server.cpp).

See [the HTTP example](examples/http_server.cpp) and
[the HTTPS example](examples/https_server.cpp) for complete handlers.

## License

Rix is distributed under the existing [MIT License](LICENSE).
