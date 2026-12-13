# Server Foundation architecture

Status: Server Core completed and functionally validated for the supported
Linux x86-64 scope, 2026-12-11. Focused HTTPS retirement paths also passed
against a consistently TSan-instrumented Vix SDK. The earlier
mixed-instrumentation report remains unexplained; universal thread safety is
unqualified. The sequential and bounded concurrent interfaces remain
supported.

## Vix boundary

Rix is an application infrastructure layer over Vix. Standard supplies
`Result`, `Error`, `Completion`, cancellation and monotonic deadlines. Network
owns sockets, listeners, operation progression and the provider lifecycle.
HTTP owns request parsing, response framing, bounded messages and serial
persistent sessions. TLS owns authenticated secure channels and OpenSSL integration.
HTTPS composes the official HTTP and TLS Domains. Rix supplies configuration,
handler dispatch and server resource ownership; it implements none of those
lower-level mechanisms itself.

The initial Vix foundation audit used `3.0.0-dev.57417fc5`, from the
`next` source branch. The public operations used are `Provider::create_cooperative`,
`Provider::create`,
`Provider::listen`, `TcpListener::accept`, `http::accept`,
`http::https_accept`, `http::https_handshake`,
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
HTTP accept or TCP accept operation at a time. Once a session is returned, Rix starts
its receive operation in a self-owned coroutine and immediately accepts the
next connection. Network continuations progress independent sessions on Vix's
provider. There is no Rix network event loop or thread per connection.
The single active accept rule is preserved. For HTTPS, a successful TCP accept
immediately enters a bounded active slot. Rix moves the connection to Vix
`https_handshake` in a separate coroutine, then resumes accepting. A pending
handshake counts toward `max_active_connections`, and a failed handshake
retires its slot without stopping the listener. `max_active_connections` caps
accepted connections; the accept caller waits on a condition variable at
capacity while the operating system's finite listen backlog holds arrivals.
Port/backlog and HTTP message limits are inherited from the Phase 1 config.
Each HTTPS slot follows `Accepted → Handshaking → Receiving → HandlerQueued
→ Handling → Sending → Retired`; HTTP slots omit Handshaking. Failures and
cancellation move to `Retired` after the
current Vix operation has terminalized. The session and work handle stay
owned through those transitions. The active-slot map is bounded by the
configured maximum.

Each accepted connection has a monotonic deadline starting at TCP admission.
The default is 5 seconds and the permitted range is 1–30000 ms. Vix HTTPS
applies its own finite 30-second cap to the TLS handshake. The session state
owns the Vix session and its operation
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
The `serve` caller waits for all accepted connections, including pending TLS
handshakes, then shuts down the Vix
handler resource, listener and provider in that order. Pending work may be
cancelled before invocation; running handlers receive only a cooperative
request and cannot be forcibly cancelled. A deadline is also a cooperative
cancellation request for running work, not a guaranteed execution
limit. Consequently the explicit wait is bounded, while `serve` and an
application's join can remain blocked by a noncooperative handler. Vix
Standard cancellation callbacks execute synchronously, so this is not a
hard real-time shutdown guarantee. The application must keep the server
object and its control thread alive until `serve` returns.

**Admission boundary:** `http::https_accept` remains a compatible coupled
convenience operation. The isolated [Vix-only reproducer](../../tests/vix_https_accept_limit.cpp)
measured a 0.502 s delay when that operation waited for a stalled handshake.
The new `http::https_handshake` takes an already accepted TCP connection and
returns the same authenticated session through an independent operation. Rix
uses it after raw TCP admission. Failed negotiations and stop requests release
their active slots. The configured cap applies to both pending handshakes and
established sessions; excess connections remain in the finite OS listen
backlog. Rix does not bypass Vix's HTTP or TLS APIs.

## Phase 3 resource ownership and accounting

**Implemented:** `ConcurrentServerConfig.max_reserved_message_bytes` is an
aggregate logical reservation budget. For every accepted connection,
including a pending TLS handshake, Rix reserves
`limits.total_decoded_message_bytes + limits.serialized_message_bytes` until
the slot retires. Zero selects the product of this amount and
`max_active_connections`; a smaller explicit budget lowers effective
admission capacity to the whole number of slots that fit. A budget smaller
than one slot is rejected. Addition and multiplication are checked before
opening resources. No connection is accepted into a Rix slot beyond the
calculated capacity. The OS may still hold connections in its finite listen
backlog. The reservation is conservative capacity bookkeeping: it does not
preallocate that memory, measure Vix's transient copies, or include TLS,
socket, coroutine, allocator or application-handler memory. It is not a hard
RSS limit.

| Resource | Owner and enforceable control |
| --- | --- |
| Listener, accept and backlog | Vix Network owns one listener and one active accept; `backlog` requests a positive OS queue length. Kernel socket memory is outside Rix accounting. |
| Accepted TCP and pending TLS | Each occupies one Rix slot and one message reservation before handshake work starts; `max_active_connections` and the message budget cap their number. |
| HTTP parsing and response framing | Vix HTTP enforces request body, response body, line, header byte/count, trailer byte/count, decoded and serialized limits. Rix validates positive parser ceilings, Vix maximums and incompatible settings at start. |
| Handler admission | Vix Concurrency accepts at most `handler_workers + pending_handlers` work items. The pending queue and worker count are fixed; running handler allocations are application-owned. |
| Network operations and coroutine state | One session coroutine and its Vix operation state are owned per accepted slot. The accept operation is singular. Their exact allocated bytes are not exposed by Vix. |
| Shutdown and cancellation | One shared Vix cancellation source and bounded active-slot map. Stop retires I/O and queued work; arbitrary running C++ handlers require cooperation. |

At capacity, the accept caller waits for a free slot; an incoming client may
remain in the OS backlog. A full handler resource or an oversized Vix HTTP
message retires only the affected session. Rix does not attempt a synthetic
HTTP error response after Vix has rejected parsing or serialization, because
framing and safe transmission are not assured at that point. A failed TLS
handshake similarly releases its slot. Resource acquisition errors from Vix
are propagated or recorded with their original identity.
Response size is checked by Vix when Rix calls `send_response`, after the
application handler constructs its response. An arbitrary handler can still
allocate beyond the configured limit; that memory is outside Rix's budget.
The existing total
connection deadline covers negotiation, receive, handler submission and
send. A noncooperative running handler can outlive it; `stop(wait_ms)` may
return `shutdown_incomplete` while preserving ownership for a later retry.
No separate timeout configuration was needed for this one-request contract.

`ServerStats` is a mutex-consistent snapshot of current/peak active slots,
pending handshakes, pending/running handler callables and current/peak reserved
message bytes. `resource_limit_rejections` counts Vix's authenticated
`message_too_large`, concurrency-capacity and TLS-resource errors.
`deadline_expirations` counts Vix network and concurrency deadline
identities. `completed`, `failed` and `cancelled` count retired exchanges.
An oversized header currently arrives from Vix as generic `invalid_message`;
Rix records a failed exchange but cannot honestly label it a size rejection.
These counters have fixed cardinality and do not retain per-client labels.

The sequential servers use the same validated Vix HTTP message ceilings but
have no aggregate connection reservation: they admit one exchange at a time.
Vix HTTP applies the message limits; application handlers, OpenSSL and kernel
buffers remain outside an enforceable process memory budget.

### Reproducible resource observations

`python3 tests/resource_experiment.py` uses optimized Release examples and
records three runs each for HTTP and HTTPS in JSON. Each run samples idle,
two stalled connections and post-recovery `/proc` RSS, peak RSS, threads,
descriptors and CPU ticks; sends 20 requests including a 32 KiB request and
32 KiB response; overlaps a slow handler with a responsive request; rejects
an oversized response and request; then stops the server. The machine and
Toolchain versions, configuration, latency distribution and success/rejection
counts are recorded with the observations. RSS reflects allocator behavior,
not the logical reservation. These small workloads do not establish a
general memory or latency guarantee.

Measured on an 8-thread Intel i7-8650U with 15.5 GiB RAM, Linux
`7.0.0-44-generic`, GCC 13.3 and installed Vix `3.0.0-dev.010e267d`.
Configuration: two active slots, two workers, two pending handlers, 2500 ms
total deadline and default 524288-byte logical reservation budget. Each of
three HTTP and three HTTPS runs held two idle peers, sent 20 sequential
requests plus a slow/unrelated pair, rejected two oversized messages and
stopped. The external curl/OpenSSL version and individual observations are in
the JSON record.

| Observation over three runs | HTTP | HTTPS |
| --- | ---: | ---: |
| Idle RSS (KiB) | 4404–4456 | 10376–10384 |
| Two stalled peers RSS (KiB) | 4500–4532 | 11108–11208 |
| After recovery RSS and peak RSS (KiB) | 4856–4888 | 12264–12344 |
| Threads, idle and stalled | 8 | 8 |
| Descriptors, idle → stalled → recovered | 6 → 8 → 6 | 6 → 8 → 6 |
| Reservation, idle → stalled → recovered (bytes) | 0 → 524288 → 0 | 0 → 524288 → 0 |
| 20-request latency p50 (ms) | 1.71–1.98 | 3.81–10.64 |
| 20-request latency p95 (ms) | 2.40–2.61 | 13.60–15.23 |
| Unrelated request during 300 ms handler (ms) | 2.33–2.40 | 11.85–12.21 |
| Sampled CPU usage, one-core percent | 5.84–6.30 | 9.03–17.13 |

Each run observed 22 successful exchanges and two message-limit rejections.
The `/proc` CPU clock has 10 ms tick resolution, so short-run CPU percentages
are coarse. Retained allocator memory explains why post-recovery RSS remains
above idle even though live reservations and descriptors return to baseline.

## Qualification and limits

**Validated:** Linux x86-64 with Vix `3.0.0-dev.010e267d`, GCC 13.3 and
its managed OpenSSL 3.5.9 SDK. The native Release build and `vix test`
succeeded with CMake and Ninja commands blocked. The Phase 1 external-client
workflow passed 24 observations, including HTTP/HTTPS exchanges, trust, peer
identity, port conflicts and repeated execution. Phase 2 Release and
development ASan+UBSan workflows each passed 25 observations, including slow
clients and handlers, bounded admission, malformed TLS isolation, deadlines,
cancellation and shutdown. A separate focused TSan HTTPS server run completed
one authenticated exchange beside a stalled handshake and reported no race.

**Phase 3 functional validation:** Release and development ASan+UBSan concurrent
workflows each passed 32 observations with CMake and Ninja blocked, including live
handler/handshake accounting, logical-budget saturation and recovery, and
oversized request/header/response isolation for HTTP and HTTPS. The Phase 1
external-client workflow again passed 24 observations; the Release
`server_contract` executable and development `vix test` each passed. A broad
TSan run passed 32 observations once, but a later run stopped with a race
report during HTTPS oversized-message retirement. A Vix-only fixture then
reported a similar race, so Phase 3 HTTPS thread-race qualification remains
blocked. Release measurements above passed six runs. Inspecting
the HTTP example's `DT_NEEDED` entries found no SSL or Crypto dependency.

**Vix-only TSan boundary:** `tests/vix_https_tsan_retirement.cpp` uses public
Vix HTTPS accept, receive, response and close operations only. The driver
`python3 tests/vix_https_tsan_retirement.py --iterations 30` builds it with
`-fsanitize=thread`, sends normal and over-limit header requests, and preserves
the report. Against the installed Release SDK, iteration 1 returned status 66
with a report in `OperationRecord<std::size_t>::observe_deadline` callback
retirement versus TLS `drive_read` reference release. The Rix stress report
also named Vix `ProviderCore::schedule_resume` and TLS shutdown. The
installed Vix SDK itself was not built with TSan, so the report requires
fully instrumented Vix qualification before being called a proven Vix data
race. Rix cannot resolve or suppress it without crossing the read-only Vix
boundary. This reproducer and its report are evidence for owner review, not
an expected passing test.

**Consistent-instrumentation follow-up (2026-12-11):** Vix root `d874056`
was built into an isolated Release `-O1 -g` SDK with `-fsanitize=thread` in
Network, Concurrency, TLS, HTTP and HTTPS. All five SDK archives contain TSan
function instrumentation; the Vix-only fixture binary links `libtsan.so.2`
and uses the isolated SDK-managed SSL/Crypto libraries. The same fixture
passed 100/100 runs without a report. The permanent driver now accepts a
prebuilt binary: `python3 tests/vix_https_tsan_retirement.py --binary
<fully-instrumented-fixture> --iterations 30`; this path passed 30/30 more
runs. The original default driver path still documents the mixed installed
SDK observation. A prebuilt binary and its SDK archive instrumentation must
be verified separately; passing a path to the driver alone is insufficient.

With Rix itself linked to the isolated TSan SDK, `server_contract` passed,
the concurrent workflow passed three times with 30 runtime observations per
run, the Phase 1 workflow passed 22 runtime observations, and the resource
workflow completed six runs. No TSan report appeared. Those workflows use
directly built examples because the installed Vix CLI selects its own Release
SDK. Separately, the installed native Vix workflow passed `vix test` 1/1,
concurrent integration 32 observations, Phase 1 integration 24 observations,
and the six-run resource workflow with CMake and Ninja blocked. The focused
Vix Network/TLS lifetime suite passed 7/7 in Debug, Release, ASan+UBSan and
fully instrumented TSan configurations. The Vix engineering record contains
the build and operation-lifetime analysis.

No product race was confirmed in the full-instrumentation runs. The exact
missing synchronization edge, if any, behind the mixed-build reports remains
unresolved. Managed OpenSSL was not rebuilt with TSan, and these bounded
workloads do not establish general thread safety or production readiness.

In the Release independent-handshake workload, the responsive HTTPS exchange
finished in 8.5 ms while the stalled TCP peer remained connected. The earlier
coupled `https_accept` reproducer measured 0.502 s of admission delay.
One pending handshake changed the sampled Rix process from 8 to 8 threads,
10,380 to 10,884 KiB RSS, and 6 to 7 descriptors. Two established sessions
at capacity kept 7 threads and changed RSS from 10,360 to 11,884 KiB and
descriptors from 6 to 8. With capacity one, a second client remained queued
until the pending handshake retired; recorded peak active was one. Stop with
a pending handshake recorded one cancellation and exited successfully. These
are workload observations, not general resource bounds or performance claims.
The HTTP executable has no OpenSSL `DT_NEEDED`; the HTTPS executable depends
on SDK-managed SSL/Crypto through a relative runtime path.

The reproducible checks are `vix test --verbose`,
`python3 tests/integration.py`, `python3 tests/concurrent_integration.py`, and
`python3 tests/concurrent_integration.py --development`. Each integration
script records commands, exit statuses and results in `observations.json`.
The Vix-only HTTPS acceptance reproducer can be compiled as a standalone
source with `vix build tests/vix_https_accept_limit.cpp -o <output>` and run
with a certificate chain and key. The new Vix public API and tests are recorded
separately in the Vix engineering record.

**Unqualified or planned at the Phase 3 baseline:** persistent HTTP
connections, streaming, full streaming backpressure, production concurrency
and multiplatform behavior, routing, middleware, JSON, database integration,
WebSocket and SSE. The
official Vix Registry application is future work. A production server still
needs broader load, security and shutdown qualification, plus a policy for
application handlers that do not cooperate with stop or deadline requests.
It also needs broader HTTPS TSan qualification, and Vix
would need a public header-limit error identity if Rix must count over-limit
headers specifically rather than as generic failed exchanges.

The Vix source branch contained outdated whole-Domain experimental labels
in `README.md`, HTTP/TLS headers, CMake option descriptions, and SDK usage
metadata. Those classifications were corrected in a separate Vix commit;
the historical CMake identifiers are retained. Historical engineering
reports remain unchanged. The current SDK metadata identifies HTTP, TLS and
HTTPS as integrated Domains.

## Graceful shutdown of buffered sessions

`HttpConcurrentServer` and `HttpsConcurrentServer` share the same shutdown
implementation. `stop_gracefully(grace_ms, wait_ms)` accepts a grace period
from 0 through 30,000 ms. It closes admission and cancels the one pending
accept without cancelling accepted slots. Those slots retain their original
finite total-exchange deadline; pending TLS handshakes, receivers, queued
handlers, running handlers and senders may finish within the grace period.
When the period expires, the server cancels active Network operations and
requests cancellation of Vix handler work. A running C++ handler must
cooperate or return normally. `wait_ms` bounds the subsequent wait for full
retirement. An incomplete result retains the server and all resources for a
later `stop()` or `stop_gracefully()` call. Zero grace is equivalent to
immediate cancellation. `request_stop()` and `stop()` retain the immediate
policy, and an immediate stop supersedes concurrent graceful draining.

`ServerStats::lifecycle` distinguishes ready, running, admission closed,
draining, cancellation requested, resource retirement, stopped and incomplete
shutdown. The accept operation retires before the listener is closed;
accepted sessions retire before the handler resource, listener and Network
provider are shut down, in that order. No handler is detached or forcibly
terminated. A response counts as complete only after Vix `send_response`
reports success. The existing Vix one-exchange response and TLS completion
semantics remain the lower-level boundary. Persistent sessions and streams
will need their own drain and partial-transmission regressions.

The installed Release and development ASan+UBSan concurrent workflows each
passed 39 observations with CMake and Ninja blocked. Cases include HTTP and
HTTPS idle graceful stop, a slow handler completing during grace, a
noncooperative handler remaining after grace and causing a retryable
incomplete stop, and a pending TLS handshake cancelled after grace. The
directly linked full-TSan workflow passed 37 runtime observations, and the
contract test passed under installed Vix and full TSan, including stop before
serve and concurrent immediate/graceful stop requests. These bounded tests
do not establish universal lifetime or shutdown correctness.

## Server Core work queue

This section tracks the remaining Server Core campaign in dependency order.
It is the internal work queue; the preceding sections retain their Phase 1–3
engineering evidence. Statuses refer to validated behavior, not just code.

| Task | Status | Dependency and completion evidence |
| --- | --- | --- |
| S1 Graceful shutdown | Validated | HTTP/HTTPS Release, ASan+UBSan and full TSan cover shutdown during persistent and streaming exchanges, grace expiry and retryable incomplete shutdown. |
| S2 Persistent sessions | Validated | S1; installed HTTP/HTTPS integration covers same-socket reuse, pipelining, fragmentation, idle expiry and request counts. |
| S3 Streaming | Validated | S2; installed integration covers fixed and chunked 200 KiB transfers, interrupted and oversized uploads, cancellation, deadlines and reuse. Relocated binaries completed repeated 16 MiB uploads. |
| S4 Backpressure and budgets | Validated within bounded-worker policy | S3; Network operations suspend handler workers on socket pressure, while connection and handler admission remain bounded. Slow-reader isolation and saturation recovery passed. All occupied workers cause documented handler rejection. |
| S5 Protocol and lifecycle security | Validated for supported subset | S2–S4; malformed framing and subsequent healthy requests, TLS failure isolation and retirement passed in Release, ASan+UBSan and fully instrumented TSan workflows. Wider fuzzing and OpenSSL instrumentation remain outside this qualification. |
| S6 Production qualification | Validated initial Linux scope | S1–S5; native Release builds completed with CMake/Ninja blocked, installed workflows passed, and relocated HTTP/HTTPS executables ran without Vix or compiler on PATH. Six representative resource runs recorded below. |
| S7 Server Core completion | Completed for supported Linux scope | S1–S6; public interfaces, examples and package exports are documented. Broader workloads and platform qualification remain deferred. |

The accepted Vix-only retirement TSan qualification above remains the baseline.
The private Vix HTTP session and streaming research record contains useful
parser and transport evidence, but it is not a public persistent-session or
streaming implementation.

## Persistent sessions

The concurrent HTTP and HTTPS servers can opt into serial HTTP/1.1 reuse with
`ConcurrentServerConfig::keep_alive`, `max_requests_per_connection`, and
`idle_timeout_ms`. The default remains one exchange per connection. One
admitted connection retains one slot across requests; a completed exchange
releases its request, response, and handler work before the next receive.
For App routes with an already buffered response no larger than the configured
stream chunk, Rix uses Vix's bounded whole-response operation so headers and
body can be transmitted together. If Vix's aggregate serialized-message
ceiling rejects that operation before transmission, Rix retains the existing
bounded streaming path. File transfers and larger responses continue to stream.
Vix Network configures TCP_NODELAY on connected and accepted TCP sockets, so
small streaming writes cannot wait for a peer's delayed ACK. These policies
do not change connection admission, handler capacity, or streaming budgets.
Idle persistent connections hold no handler slot. `ServerStats` now records
received and completed requests separately from accepted and retired
connections. A graceful stop closes admission and prevents another exchange
from starting; an already active exchange may complete during grace.

The Vix persistent session owns parsing and framing. It preserves bytes after
one request for the next, closes on malformed or incomplete framing, and
serializes responses in request order. The request operation deadline applies
to a whole request, while an optional idle deadline applies only until its
first byte. HTTP and HTTPS share this protocol driver; HTTPS retains one
channel for the connection and sends the existing authenticated close alert
when Vix closes after a response. `Connection: close` and the configured
request count end reuse. Existing one-exchange Rix and Vix APIs remain
available. Public buffered bodies remain capped at 64 KiB; the subsequent
streaming candidate is described below.

The isolated Release Vix SDK candidate and directly linked Rix harness passed
45 concurrent integration observations for HTTP and HTTPS, including actual
same-socket pipelining, fragmented requests, idle timeout and active-request
deadline separation. The same workflow and contract test passed with a fully
TSan-instrumented Vix and Rix build. Vix Release CTest passed 75/75, Debug
73/73, and ASan/UBSan 73/73. Installed native qualification is recorded below.

## Incremental streaming and backpressure boundary

`serve_stream(StreamingHandler)` is available on both concurrent server types.
It keeps the existing fixed Vix Concurrency worker pool and connection
orchestration. Once Vix has parsed a request head, one admitted handler owns a
`StreamExchange` for that exchange. `read_body` writes into a caller-owned span
of at most `stream_chunk_bytes` (default 16 KiB). The handler must read to the
end marker before beginning a response. `begin_response` declares a known
Content-Length or selects chunked framing; `write_body` copies at most one
16 KiB chunk into a Vix operation; `finish_response` verifies complete fixed
length or transmits the final chunk. A handler returning before successful
finish is a failed exchange and its connection is retired. The exchange object
must not outlive the handler invocation. Existing buffered handlers remain
available and unchanged.

`max_stream_request_bytes` and `max_stream_response_bytes` default to 64 MiB,
with a validated range of 1 byte through 1 GiB. These are cumulative protocol
body ceilings, not memory allocations. The Vix parser retains at most its
128 KiB staging budget; Rix reserves at least that staging budget plus two
configured chunks per admitted streaming connection. The existing
`max_reserved_message_bytes` may reduce streaming admission capacity and must
cover at least one such reservation. The parser, TLS implementation, kernel
socket buffers and application-owned spans have separate ownership. Rix does
not claim an RSS limit.

Each stream read or write awaits completion of an existing Vix Network
operation. A slow downstream reader therefore blocks the producing handler
worker once the socket buffers fill. Fixed workers and bounded pending work
prevent a thread per connection or unbounded queue. One slow reader did not
block an unrelated request with two workers in the recorded workload. If all
workers are occupied, another handler is rejected according to the existing
bounded capacity policy. Arbitrary application handlers remain cooperatively
cancellable only. Network operations retain finite deadlines, and a failed
or cancelled partial response is never counted as completed.

The isolated Release and consistently instrumented TSan concurrent workflows
passed 59 observations each, including 200 KiB uploads, fixed and chunked
200 KiB downloads, same-connection reuse, oversized and truncated uploads,
slow-reader isolation, send deadline recovery, handler saturation, graceful
stream cancellation after grace expiry, and six
malformed framing cases per protocol followed by a healthy request. The
Release resource script ran three 16 MiB upload samples per protocol: HTTP
peak RSS was 4,872–4,880 KiB and HTTPS was 12,396–12,512 KiB, with eight
threads and six descriptors at retirement. Large-exchange times were
175–339 ms HTTP and 227–297 ms HTTPS. These loopback observations include
client scheduling and do not establish general throughput or memory bounds.
The exact software, hardware, workload and per-run observations are captured
by `tests/stream_resource_experiment.py` in its JSON output.

## Final Linux Server Core qualification

The matching optimized Vix distribution is `3.0.0-dev.8a39632` (GNU 13.3.0,
Linux x86-64, managed OpenSSL 3.5.9). Its Release SDK suite passed 75/75;
the settled Debug and ASan/UBSan SDK suites passed 73/73 each. Installed Rix
`vix test` passed the server contract. Installed external-client HTTP/HTTPS
integration passed 24 observations; concurrent Release and development
ASan+UBSan workflows passed 61 observations each. The isolated, consistently
TSan-instrumented Vix and Rix integration passed 59 observations. Managed
OpenSSL was not TSan-instrumented, and these runs do not prove universal
thread safety. The earlier mixed-instrumentation retirement reports remain
unexplained.

Fresh native HTTP and HTTPS Release builds succeeded with `cmake` and `ninja`
blocked on `PATH`. The installed SDK's eight component archives and two
managed OpenSSL libraries matched the SHA-256 values in format-2 metadata.
Relocated executables and the HTTPS runtime bundle completed six resource
runs with neither Vix nor a compiler on `PATH`. The HTTP executable had no
OpenSSL `DT_NEEDED`; HTTPS used a relative `$ORIGIN` runtime path to its
copied `libssl.so.3` and `libcrypto.so.3`.

The repeated workload used four connection slots, two handler workers, two
pending handler slots, a 30 s deadline, 16 KiB chunks and a 64 MiB body
ceiling. Each protocol ran three 16 MiB uploads followed by a 200 KiB
response, 20 small requests and a slow-reader isolation case. The deployed
HTTP process peaked at 4,824–4,856 KiB RSS, HTTPS at 12,372–12,440 KiB;
each retained eight threads and six descriptors after retirement. The large
exchange took 169–222 ms HTTP and 191–245 ms HTTPS. Small-request median
latency per run was 2.84–3.23 ms HTTP and 3.37–4.35 ms HTTPS. CPU use during
the measured sequence was 67–73% of one core HTTP and 72–76% HTTPS. All six
runs ended with zero active connections, handlers and reserved bytes. These
local loopback measurements are an initial baseline, not general throughput,
latency or memory guarantees. The machine was an i7-8650U with eight logical
CPUs and 16,212,868 KiB RAM, Linux 7.0.0-44-generic. Full per-run data is at
`/tmp/rix-final-resource.json` in this qualification workspace.

Deferred qualification includes broader malformed-message fuzzing, HTTP/1.0
persistence, `Expect: 100-continue`, upgrades and CONNECT tunneling, outgoing
trailers, managed OpenSSL TSan instrumentation, other operating systems, and
unbounded application-owned allocations. An arbitrary noncooperative handler
cannot be forcibly terminated; `shutdown_incomplete` preserves ownership and
allows retry. Slow streams occupy finite handler workers until completion or
deadline, so full worker saturation uses bounded rejection.

The current protocol subset requires HTTP/1.1. Upgrade, successful CONNECT
tunneling and request expectations (including 100-continue) are unsupported;
the connection is retired on these requests. Malformed or ambiguous framing,
an incomplete body and early TLS closure also retire the connection. This
candidate does not produce a 4xx response before draining a rejected request
body; it closes the connection because its framing cannot safely be reused.

## Essential web layer (2026-12-11)

`App` is a small application adapter over the concurrent Server Core; it does
not own a new listener, scheduler or HTTP parser. Routes are registered before
`run`, then held immutable while Vix's bounded handler workers invoke them.
`rix/rix.hpp` is the complete umbrella for every currently integrated Rix
capability, including HTTPS and streaming. The specialized `Router.hpp`,
`Request.hpp`, `Response.hpp` and `Json.hpp` headers are self-contained. The
HTTP-only umbrella consumer retains no OpenSSL runtime dependency. The
Application infrastructure milestone added `run_https` using the same route
table and dispatcher as HTTP.
The one adapter accepts `()`, `(const Request&)` and `(const Request&,
Response&)`, with `void`, text, `Json`, `Response` and Vix HTTP response
values. Exceptions become a 500 response without stopping other connections.
Path parameters capture one nonempty raw segment. A static route takes
precedence over a matching parameter route; duplicate structural patterns
for the same method are rejected at registration. An unmatched path produces
404; a path with only another method produces 405. The application owns its
routes until `run` returns; `stop` may be called from another thread.

`Request` borrows the Vix-owned request for one handler invocation. Its path,
parameter, query and header views must not escape that invocation. Query and
path parameter values are raw encoded text, with no percent-decoding or path
normalization. `json_body()` parses the bounded buffered body into an owned
`Json` and returns an empty optional on malformed JSON. `Response` owns its
status, headers and buffered body; Vix validates and frames the final message.
JSON now uses the framework-distributed nlohmann 3.11.3 header set. Ordinary
buffered message limits and connection capacity remain those of Server Core;
streaming handlers are available through `App::stream_post` for large bodies.

The earlier Vix `3.0.0-dev.8a39632` buffered serializer rejected empty
no-header 204/304 responses. Vix commit `75ce757` corrected the header-size
check and its installed SDK passes both response cases. Rix removed its
temporary status restriction.

`tests/web_integration.py` exercises the public example signatures through an
external HTTP client, including a reused socket, route priority, parameters,
JSON input/output, 201, 400, 404, 405, 500 and recovery after a handler
exception. It passed 12 exchanges in Release and 12 with development
ASan/UBSan. The native `vix test` contract passed; the prior HTTP/HTTPS and
concurrent workflows passed 24 and 61 observations. Each specialized header
compiled alone, and the HTTP-only umbrella executable had no OpenSSL
`DT_NEEDED`. The Registry service itself remains deferred.

## Application infrastructure (2026-12-12)

The native package now contains one static `rix` target and a primary `rix`
export. The former `http` and `https` names are compatibility aliases to that
same target; they do not identify separate framework distributions or
versions. The Git lock commit identifies the framework version. The complete
`rix/rix.hpp` umbrella includes every integrated capability. Specialized
headers remain self-contained. Rix distributes its nlohmann 3.11.3 headers
and attribution in the public include root, so a package consumer does not
need a system JSON header installation. The linker selects static objects
actually used; an HTTP-only App executable was inspected and had no OpenSSL
`DT_NEEDED`, even though the unified target supports HTTPS.

`App::run_https` and `App::run` use one route table, middleware list and
dispatcher. Both use the established bounded `serve_stream` path. Buffered
routes accumulate no more than the configured buffered body ceiling; a
`stream_post` route receives the Vix `StreamExchange` directly through its
request view. Middleware executes outside-to-inside in registration order,
then unwinds after downstream handling. `Next` cannot be copied or moved and
rejects a second invocation. A middleware that omits `next()` returns an
early response. Request context is owned for that exchange only. The
application and registered callables must outlive `run` and be safe for
concurrent handler execution.

`Validation` returns the first structured 400 error with a field and message.
Its JSON checks require an object and do not coerce types. Route and query
checks validate bounded alphanumeric tokens with hyphens or underscores.
Application code chooses additional domain rules; there is no schema engine.
Raw encoded parameter and query text is not automatically URL-decoded.

`Request::save_to` uses Vix Files `create_new`, bounded read/write chunks,
flush and close; a failed or interrupted upload removes its partial new file.
`Response::file` opens and sizes an application-chosen existing file before
sending headers, then sends only bounded chunks through Vix and checks for
short reads. A missing file produces 404. Vix owns HTTP framing, TLS and cancellation. A transfer error
after headers retires the connection; it cannot be reported as a successful
response. The application is responsible for access control, path selection
and immutable artifact storage. If middleware rejects a streaming upload
before the body is complete, Rix drains the bounded body before framing the
response because the current Vix session contract requires a completed body
before a response. A stalled client remains subject to its finite deadline.
Multipart, resumable transfers and registry persistence are out of scope.

Settled qualification used installed Vix `3.0.0-dev.75ce7571`. The external
HTTP client completed 32 Release HTTP, 32 Release HTTPS and 32 development
HTTPS exchanges, including a reused connection, mixed buffered and streaming
routes, malformed JSON, missing and invalid values, middleware ordering and
short circuiting, exact 204/304 responses, a missing file, 1 MiB binary
upload/download with SHA-256 comparison, and incomplete-upload cleanup. The
native `vix test` contract passed 1/1, the previous HTTP/HTTPS integration
workflow passed 24 observations, and concurrent integration passed 61. A
Release application example built with `cmake` and `ninja` replaced by failing
commands. An HTTP-only `web_example` has no OpenSSL `DT_NEEDED`. These are
functional checks within the supported Linux scope, not exhaustive protocol
or deployment qualification.

An isolated native consumer locked Rix Git commit `4df739c` and used only
the primary `rix` export. With CMake and Ninja replaced by failing commands,
`vix build app -r` compiled the framework and consumer, and `vix run app -r`
printed `rix`. The materialized package contained
`include/nlohmann/json.hpp`; `vix install --offline` reported the locked
package up to date. The HTTP-only consumer had no OpenSSL `DT_NEEDED`. An
unqualified `vix build -r` in this package consumer also built the Rix
repository's example and test targets; selecting the application target
avoided that extra work. This is a native project target-selection limitation,
not an extra framework package or export.
