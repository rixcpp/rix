# Server Foundation architecture

Status: initial implementation and Linux integration validation, 2026-12-11.

## Vix boundary

Rix is an application infrastructure layer over Vix. Standard supplies
`Result`, `Error`, `Completion`, cancellation and monotonic deadlines. Network
owns sockets, listeners, operation progression and the provider lifecycle.
HTTP owns request parsing, response framing, bounded messages and one-request
sessions. TLS owns authenticated secure channels and OpenSSL integration.
HTTPS composes the official HTTP and TLS Domains. Rix supplies configuration,
handler dispatch and server resource ownership; it implements none of those
lower-level mechanisms itself.

The installed Vix version audited here is `3.0.0-dev.57417fc5`, from the
`next` source branch. The public operations used are `Provider::create_cooperative`,
`Provider::listen`, `http::accept`, `http::https_accept`,
`ServerSession::receive_request`, `ServerSession::send_response`, and
`network::run`. `http::accept` and `https_accept` return an outer
`Result<Operation<Session>>`; `network::run` returns an admission `Result` and
then a terminal `Completion`. Rix checks each layer. A completion can be a
success, failure or cancellation. An operation's deadline bounds the exchange.

Vix's `TcpListener` has a single active accept and rejects close while that
accept is pending. The cooperative provider progresses on its owner thread;
`network::run` blocks that thread until the operation completes. Rix therefore
offers only a sequential `serve_one` operation. Cancellation is cooperative,
and a finite deadline bounds each exchange. The listener is retained between
calls and closed before provider shutdown. Session objects retire connections
on both success and failure paths. Rix destructors make a best-effort close;
callers can inspect `close()` for a shutdown error.

HTTPS start validates Vix `TlsServerConfig` before opening the listener.
The server requires a certificate chain and matching private key. Vix
authenticates the TLS handshake before returning an HTTP session. Client
trust and reference identity checks are Vix TLS policies; Rix does not
implement certificate verification. The integration workflow verifies trust
and hostname rejection using an external HTTP client.

## Ownership and resource bounds

`HttpServer` owns one provider, one listener and its config. `HttpsServer`
also owns the validated TLS configuration. Both are move-only and thread
affine. A server has one active exchange at a time. `ServerConfig` requires a
numeric IP address, positive backlog and a 1–30000 ms total operation
deadline. Port zero is allowed for an OS-assigned port. Vix HTTP limits bound
message sizes; Rix passes those limits without broadening them. No background
thread, connection pool or pending-request queue is created by Rix. The
`Handler` is borrowed for the duration of `serve_one`; the request and
response are owned by Vix HTTP. A handler error is returned and the accepted
connection is retired. Handler exceptions remain C++ exceptions.

The native Vix manifest exports `rix` with HTTP as a public SDK requirement
and `rix_https` with HTTPS as a public requirement. An HTTP-only consumer
does not link OpenSSL. The Git package contract exposes `http` and `https`
separately. Package and build caches remain Vix responsibilities.

## Qualification and limits

Validated on Linux x86-64 with installed Vix `3.0.0-dev.57417fc5`, GCC
13.3 and its managed OpenSSL 3.5.9 SDK. `vix build` and `vix test` use the
native Engine for this project without CMake or Ninja. An external `curl`
client verifies real HTTP and HTTPS exchanges, trust, peer identity, port
conflicts, disconnected clients and repeated start/retirement. Initial
validation is limited to this environment and these one-request exchanges.

The following are **not implemented or qualified** by Rix: persistent HTTP
connections, streaming, backpressure policy, simultaneous clients,
production concurrency, routing, middleware, JSON, database integration,
WebSocket, SSE, and a long-running accept loop. The official Vix Registry
application is future work. A production server will require a measured
multi-connection ownership and shutdown design, stronger interoperability
and security tests, and resource behavior qualification before any such
capabilities are advertised.

The Vix source branch contained outdated whole-Domain experimental labels
in `README.md`, HTTP/TLS headers, CMake option descriptions, and SDK usage
metadata. Those classifications were corrected in a separate Vix commit;
the historical CMake identifiers are retained. Historical engineering
reports remain unchanged. The installed distribution used for this Rix
validation predates the metadata correction but provides the validated
HTTP/HTTPS APIs and libraries.
