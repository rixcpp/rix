# Server Foundation architecture

Status: Phase 2 bounded multi-connection implementation and Linux validation,
2026-12-11. The Phase 1 sequential interfaces remain supported.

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
`Provider::create`,
`Provider::listen`, `http::accept`, `http::https_accept`,
`ServerSession::receive_request`, `ServerSession::send_response`, and
`network::run`. `http::accept` and `https_accept` return an outer
`Result<Operation<Session>>`; `network::run` returns an admission `Result` and
then a terminal `Completion`. Rix checks each layer. A completion can be a
success, failure or cancellation. An operation's deadline bounds the exchange.

Vix's `TcpListener` has a single active accept and rejects close while that
accept is pending. The cooperative provider progresses on its owner thread;
`network::run` blocks that thread until the operation completes. Rix therefore
retains its sequential `serve_one` operation. Cancellation is cooperative,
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

## Phase 2 connection and execution model

The single cooperative provider was considered first: it can progress
multiple suspended operations, but its public `poll()` is nonblocking and
there is no blocking multi-operation wait for Rix to reuse. Driving it here
would require a separate event loop or repeated polling. Blocking one native
thread in `network::run` per connection was also rejected because the thread
count would grow with accepted clients and slow peers would occupy workers.
The selected background provider progresses Vix network operations while
Rix blocks only the accept caller. Vix Concurrency supplies the bounded
application execution resource.

**Implemented:** `HttpConcurrentServer` and `HttpsConcurrentServer` use one
background Vix Network provider. The caller of `serve` blocks on one Vix
HTTP/HTTPS accept operation at a time. Once a session is returned, Rix starts
its receive operation in a self-owned coroutine and immediately accepts the
next connection. Network continuations progress independent sessions on Vix's
provider. There is no Rix network event loop or thread per connection.
The single active accept rule is preserved. `max_active_connections` caps
accepted sessions; the accept caller waits on a condition variable at
capacity while the operating system's finite listen backlog holds arrivals.
Port/backlog and HTTP message limits are inherited from the Phase 1 config.
Each accepted slot follows `Accepted → Receiving → HandlerQueued → Handling
→ Sending → Retired`; failures and cancellation move to `Retired` after the
current Vix operation has terminalized. The session and work handle stay
owned through those transitions. The active-slot map is bounded by the
configured maximum.

Each accepted session has a monotonic deadline starting at session handoff.
The default is 5 seconds and the permitted range is 1–30000 ms. Vix HTTPS
applies its own finite 30-second cap to the accept and TLS handshake before
session handoff. The session state owns the Vix session and its operation
awaiter through terminal completion. It closes the session before retiring
its active slot, including on peer failure, handler failure, timeout or stop.
Vix `ServerSession::close()` and `HttpsServerSession::close()` return `void`;
there is no ignored close result to inspect. Rix preserves receive/send
completion errors and the observable `TcpListener::close()` and provider
shutdown results.

**Handler execution:** one Vix Concurrency `ExecutionResource` has a fixed
`handler_workers` count (default 2) and `pending_handlers` allowance (default
2). A request is moved into an accepted work item; the handler is shared as
an immutable callable wrapper and must support concurrent invocation. The
response is kept until `send_response` completes. A Vix one-shot readiness
notification resumes the network coroutine without blocking a Network
continuation thread. The notification handshake handles completion during
registration. Rix creates no second scheduler. `ConcurrentHandler` receives
the Vix work cancellation token; stop requests cancellation of accepted work,
and a handler can check this token. The original one-argument `Handler` form
remains available and cannot observe a cancellation request. Handler capacity
exhaustion closes only the affected session and increments `handler_rejections`; it does
not synthesize an HTTP response. Vix Concurrency catches handler exceptions
and publishes a failed work completion. Handler results, network errors and
cancellations remain distinct in `ServerStats`, including the latest error.
The statistics are a bounded summary, not a complete per-request log.

**Shutdown:** `request_stop` closes admission and requests cancellation of
the shared network token. `stop(wait_ms)` waits for terminal cleanup and
returns `shutdown_incomplete` if accepted handlers have not retired in the
configured wait. Resources remain owned, and another `stop` may be attempted.
The `serve` caller waits for all accepted sessions, then shuts down the Vix
handler resource, listener and provider in that order. Pending work may be
cancelled before invocation; running handlers receive only a cooperative
request and cannot be forcibly cancelled. A deadline is also a cooperative
cancellation request for running work, not a guaranteed execution
limit. Consequently the explicit wait is bounded, while `serve` and an
application's join can remain blocked by a noncooperative handler. Vix
Standard cancellation callbacks execute synchronously, so this is not a
hard real-time shutdown guarantee. The application must keep the server
object and its control thread alive until `serve` returns.

**Vix limitation:** `http::https_accept` performs the server TLS handshake
before returning `HttpsServerSession`. The public API has no supported way
to turn an already accepted `TcpConnection` or `TlsChannel` into that session.
Because one `TcpListener` permits only one active accept, Rix cannot arm the
next HTTPS accept while a previous handshake is stalled. The isolated
[Vix-only reproducer](../../tests/vix_https_accept_limit.cpp) held one TCP
peer before its TLS handshake; a second authenticated client's handshake
timed out after 0.502 s. After the first peer closed, Vix reported failed
handshakes and a later client completed TLS 1.3. Established HTTPS sessions
can progress concurrently, as the integration test demonstrates. A Vix API
that separates TCP acceptance from HTTPS session creation would be needed
to remove this admission limit. Rix does not bypass Vix's HTTP or TLS APIs.

## Qualification and limits

**Validated:** Linux x86-64 with installed Vix `3.0.0-dev.57417fc5`, GCC
13.3 and its managed OpenSSL 3.5.9 SDK. `vix build` and `vix test` use the
native Engine for this project without CMake or Ninja. The Phase 1 external
client checks cover HTTP/HTTPS exchanges, trust, peer identity, port
conflicts and repeated execution. Phase 2 Release and development ASan+UBSan
integration runs each passed 21 recorded cases covering HTTP/HTTPS overlap,
silent clients, slow handlers, admission saturation, handler capacity,
handler exceptions, TLS handshake failure isolation, deadline expiration,
stop during a pending accept or TLS handshake, cooperative handler cancellation
and stop with a noncooperative running handler. HTTPS admission was verified
at two slots. Focused TSan HTTP and HTTPS runs with overlapping clients and
stop returned successfully without reported races. In one Release HTTP run
with two handler workers, one active
silent client left the thread count at 8; RSS changed from 4420 to 4508 KiB
and open file descriptors from 6 to 7. A separate two-slot saturation run
held thread count at 7, with RSS 4408 → 4512 KiB and file descriptors 6 → 8.
The analogous HTTPS saturation run held 7 threads, with RSS 10524 → 11912 KiB
and file descriptors 6 → 8.
The observed peak in the first workload was three active connections. These
are workload observations, not general resource bounds or
performance claims. The HTTP executable has no OpenSSL `DT_NEEDED`; the
HTTPS executable uses the SDK-managed SSL/Crypto libraries.

The reproducible checks are `vix test --verbose`,
`python3 tests/integration.py`, `python3 tests/concurrent_integration.py`, and
`python3 tests/concurrent_integration.py --development`. Each integration
script records commands, exit statuses and results in `observations.json`.
The Vix-only HTTPS acceptance reproducer can be compiled as a standalone
source with `vix build tests/vix_https_accept_limit.cpp -o <output>` and run
with a certificate chain and key. No Vix source was modified in Phase 2.

**Unqualified or planned:** persistent HTTP connections, streaming, full
streaming backpressure, production concurrency and multiplatform behavior,
routing, middleware, JSON, database integration, WebSocket and SSE. The
official Vix Registry application is future work. A production server still
needs broader load, security and shutdown qualification, plus a policy for
application handlers that do not cooperate with stop or deadline requests.

The Vix source branch contained outdated whole-Domain experimental labels
in `README.md`, HTTP/TLS headers, CMake option descriptions, and SDK usage
metadata. Those classifications were corrected in a separate Vix commit;
the historical CMake identifiers are retained. Historical engineering
reports remain unchanged. The installed distribution used for this Rix
validation predates the metadata correction but provides the validated
HTTP/HTTPS APIs and libraries.
