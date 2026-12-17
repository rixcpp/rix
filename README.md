# Rix

Rix is a resource-efficient C++ web framework built on Vix. Powerful
applications should not require powerful hardware. Rix composes the Vix
Standard, Network, HTTP and TLS Domains into web application infrastructure;
Vix retains ownership of transport, protocol parsing, cryptography and
concurrency mechanisms.

## Current maturity

**Application infrastructure:** `#include <rix/rix.hpp>` is the complete public
umbrella: it exposes the existing HTTP/HTTPS Server Core, streaming and the
new `App`, request view, response builder and JSON values. Self-contained
`Router.hpp`, `Request.hpp`, `Response.hpp` and `Json.hpp` support narrower
includes. Routes run on the bounded concurrent
HTTP Server Core. The following is a complete minimal application:

```cpp
#include <rix/rix.hpp>

int main()
{
    rix::App app;
    app.get("/", [] { return "Hello from Rix!"; });
    app.get("/health", [] { return rix::json("status", "ok"); });
    app.get("/packages/{name}", [](const auto& req) {
        return rix::json("name", req.param("name"));
    });
    app.post("/packages", [](const auto&, auto& res) {
        res.created().json("message", "Package published");
    });
    return app.run(8080) ? 0 : 1;
}
```

`rix::json("name", "example", "available", true)` creates a JSON object;
`rix::Json::array(...)` and nested `rix::json(...)` values provide structured
data. A handler may take no arguments, a `const Request&`, or a request and
`Response&`; it may return text, JSON, a response, or `void` when using the
response builder. `Request` exposes `path`, `param`, `query`, `header`, `body`
and `json_body`. Route parameters and query values are currently raw encoded
text. `Response` supports status, headers, text and JSON; `created()` sets 201.
Vix `3.0.0-dev.75ce7571` correctly sends empty 204/304 responses. Rix includes
its JSON header dependency in the framework package; no separate JSON header
installation is needed.
See [the working example](examples/web_app.cpp) and the architecture record.

## Application infrastructure

Rix has one native framework target, `rix`, and one primary package export,
`rix`. The older `http` and `https` export names remain aliases to the same
target. A single App route table serves HTTP through `run(port)` or HTTPS
through `run_https(port, tls_options)`; the latter requires Vix TLS certificate
options. The HTTP-only executable retains no OpenSSL runtime dependency.

Application middleware runs in registration order before the handler and
unwinds afterward. Pass route-specific middleware after a route handler.
`app.group("/api")` creates a route-registration handle; `group.group("/v1")`
adds a nested prefix. Groups offer the same route methods as `App` and `use`
for group middleware. Execution order is global, parent group, child group,
route middleware, then handler, with middleware unwinding in reverse order.
Each nested group snapshots its parent's middleware when created; each route
copies its group's middleware when registered. Group handles may then be
destroyed, but the `App` must outlive every handle used for registration and
must remain alive until `run` returns. Prefixes and route paths must be
canonical absolute paths; a route path of `/` names its group's prefix.
Conflicting effective route patterns are rejected at registration.
`App` and groups also support `head` and `patch`. An explicit HEAD route takes
precedence; otherwise HEAD uses the matching GET handler. Vix sends the
representation's `Content-Length` without a body, including for file responses.
An explicit OPTIONS route takes precedence; otherwise OPTIONS on a matched
path returns 204 with `Allow`. A known path with an unsupported method returns
405 with `Allow`; an unknown path returns 404. The `Allow` value lists
registered methods, implicit HEAD for GET, and OPTIONS. Explicit OPTIONS
handlers control their own response headers. HEAD fallback invokes the GET
handler and middleware, so those callables must be safe to run for HEAD too.
`Next` is a one-shot, non-copyable continuation; a middleware can return a
response without calling it. `Request::set` and `context` hold request-scoped
JSON values. Handlers and middleware must be safe for concurrent calls.

`Validation` checks JSON objects, required fields, strings, integers,
booleans, and token-shaped route or query values. Its `error()` returns a
structured 400 JSON response. A malformed JSON body never passes validation.
Inside an `App` handler, `require_valid()` instead throws a typed
`ValidationFailure` that `App` renders as the same 400 response. Register
`app.on_error(rix::ErrorKind::Validation, handler)` to customize that response;
the same API supports `NotFound`, `MethodNotAllowed`, and `Internal`. An error
handler receives a borrowed `Request` and `ErrorContext` with the kind,
validation field/message, allowed methods, or an exception pointer for internal
diagnostics. Default 500 responses contain no exception details. If a custom
error handler throws, Rix sends a generic 500 response. Registered 405 error
handlers still receive a correct `Allow` header when returning status 405.
Existing `Validation::error()` callers retain their direct response behavior.
Errors detected after response transmission begins, and network failures,
retire the exchange; Rix does not send a second response on that connection.

`<rix/Cors.hpp>` provides `CorsPolicy` and `cors(policy)` middleware for
`App::use` or a route group. Configure exact HTTP(S) origins, allowed methods
and request headers; exposed headers, credentials and preflight max age are
optional. A wildcard origin is allowed only without credentials. Invalid
policy values throw at construction. A permitted preflight must request a
method both allowed by policy and registered for the path. It runs through
OPTIONS handling and receives CORS headers plus the route's `Allow` header;
an explicit OPTIONS handler still supplies its own response. Denied preflights
return 403 without `Access-Control-Allow-Origin`. A denied simple request runs
the route without that header. Exact-origin responses set `Vary: Origin`;
preflights also vary on requested method and headers. Register CORS once at
the intended scope; nested policies are not combined into a single policy.

`Request::cookie(name)` returns an optional borrowed, raw cookie value. It
uses the first syntactically valid matching pair across Cookie headers and
ignores malformed pairs; it does not decode percent encoding or manage
sessions. `Response::cookie(name, value, CookieOptions)` appends a separate
`Set-Cookie` header for each call. Options cover Path, Domain, IMF-fixdate
Expires, nonnegative Max-Age, HttpOnly, Secure and SameSite. Defaults are
`Path=/`, `HttpOnly` and `SameSite=Lax`. `SameSite=None` requires Secure.
`Response::delete_cookie(name, options)` emits an empty value with Max-Age 0
and a past Expires date; pass the same path and domain used when setting it.
Invalid names, values and attributes throw `std::invalid_argument` before
headers are sent. Cookie values are raw ASCII cookie octets; encode other
application data before setting them. These APIs do not provide a session
store or signed cookies.

`<rix/ValidationRules.hpp>` adds reusable `ValidationRules` collections.
Each `ValidationRule` names a body field (a literal top-level key or JSON
Pointer such as `/user/name`), query value, or route parameter. Set a type,
required/optional flag, string/array/object length limits, numeric bounds,
allowed JSON values, optional array element type, and an optional custom
predicate. Apply the same rules in multiple handlers with
`Validation{req}.apply(rules)`, then call `require_valid()` or inspect
`error()`. Rules stop at the first failure and return the existing structured
400 format. JSON body types are checked without coercion. Integer, number,
and boolean query or path rules explicitly parse raw text; no URL decoding is
performed. A throwing custom predicate is an application error handled as
500 by `App`, while a predicate returning false produces its configured
validation message. Rule configuration errors throw at registration.

For binary transfers, `stream_post` provides bounded request chunks through
`Request::read_body` or `save_to(new_path)`. `save_to` uses Vix Files and removes
an incomplete newly created file. `Response::file(path)` sends a file in bounded
chunks with `application/octet-stream` by default. The existing
`max_stream_request_bytes`, `max_stream_response_bytes`, chunk size and
operation deadlines apply. The [application infrastructure example](examples/app_infrastructure.cpp)
shows these APIs. Uploads and downloads are single HTTP exchanges; Rix does
not implement a storage service.

For `multipart/form-data`, register a `stream_post` route and call
`Request::multipart(MultipartOptions)`. Set `storage_directory` to a trusted,
existing directory before accepting file parts. Rix parses the body in chunks,
preserves repeated form field names and multiple file parts, and creates new
files with generated names. Client supplied filenames remain untrusted metadata
and cannot select storage paths. `MultipartForm::fields` contains ordered
name/value pairs; `files` contains field name, filename, content type, generated
path and size. The application owns completed files after a successful parse.
Any parse, limit, connection or write failure removes files created during that
parse. Configure total, part, field, part-count, file-count and header limits;
the server's stream limit and operation deadline also apply. Malformed bodies
return `malformed_multipart`, limits return `multipart_limit_exceeded`, and
storage or transport errors retain their Vix identities. Map these errors to
client responses in the handler. File uploads occupy a bounded handler worker
until parsing and storage finish; large or slow uploads can exhaust those
workers within the configured deadline. Multipart parsing does not decode
field character sets or provide a persistent storage service. The
[application example](examples/app_infrastructure.cpp) enables `/forms` when
`RIX_EXAMPLE_UPLOAD_DIR` names a trusted directory.

`Response::sse(producer, SseOptions)` sends a chunked
`text/event-stream; charset=utf-8` response with `Cache-Control: no-cache`.
The producer receives a borrowed `SseWriter` during the request. `send`
formats `SseEvent` data lines, event names, IDs and retry hints; `comment`
sends a comment. Each call waits for the Vix body write to complete, so events
are transmitted incrementally without a separate queue or flush call.
Invalid UTF-8, CR/LF in metadata, or a configured byte/event limit returns a
Vix error. A failure after headers have started closes the exchange without
another HTTP response. `cancelled()` observes server cancellation and the
exchange deadline; producers that wait between events must check it. The
server's `operation_timeout_ms`, `max_stream_response_bytes`, connection and
handler limits still apply. SSE occupies one handler worker for the entire
producer call. Slow clients can occupy that worker until the exchange deadline;
this API is suitable for bounded streams, not indefinite high-fan-out feeds.
HEAD returns SSE headers without invoking the producer and has zero transmitted
body bytes. The [application example](examples/app_infrastructure.cpp) exposes
a short `/events` stream on HTTP and HTTPS.

**Implemented:** a C++20 native Vix library with both the original sequential
`HttpServer`/`HttpsServer` and bounded multi-connection
`HttpConcurrentServer`/`HttpsConcurrentServer`. By default each connection
handles one exchange; opt-in HTTP/1.1 keep-alive processes multiple serial
exchanges on one connection. The concurrent servers use a background
Vix Network provider, one blocking accept caller, asynchronous Vix session
operations, and a fixed-capacity Vix Concurrency resource for handlers.
HTTPS accepts TCP first and uses Vix's independent authenticated handshake
operation. Pending handshakes consume connection capacity.
Phase 3 adds a logical message reservation budget and live resource counters.
The budget limits accepted sessions; it is distinct from actual RSS.
Concurrent servers also offer `stop_gracefully(grace_ms, wait_ms)`: admission
closes immediately, admitted exchanges may finish during the grace period,
and remaining work receives cooperative cancellation afterward. An incomplete
stop retains server ownership so it can be retried. `stop()` keeps its
immediate-cancellation behavior.

The Server Core is functionally validated for the supported Linux x86-64
scope. Installed HTTP/HTTPS integration, development sanitizers, an isolated
fully instrumented TSan workflow and relocated Release binaries have passed.
This is an initial qualification, not a universal production or platform
guarantee. The architecture record gives the exact evidence and limits.

**Validated:** Linux x86-64 with Vix `3.0.0-dev.010e267d`, GCC
13.3 and external HTTP/TLS clients. Integration checks cover overlapping HTTP
and HTTPS sessions, slow clients and handlers, admission limits, failure
isolation, deadlines, cancellation, shutdown, repeated runs and certificate
identity. Development ASan+UBSan passed. Phase 3 HTTPS TSan stress produced
a report when TSan-instrumented Rix was linked to the installed Release Vix
SDK. Against a consistently TSan-instrumented Vix SDK, the Vix-only fixture
passed 130 runs and the focused Rix concurrent workflow passed three runs
without a report. The mixed-build report's exact cause remains unresolved;
this is initial capability validation, not general thread-safety or production
qualification.
Phase 3 Release and development workflows passed 32 concurrent observations
each, including budget saturation and oversized-message isolation. The
repeatable Release experiment sampled three HTTP and three HTTPS runs; see the
[architecture record](docs/architecture/server-foundation.md) for conditions
and results.

**Limited:** the sequential `serve_one` API remains thread-affine. Concurrent
`serve` blocks its caller; `stop` can be called from another thread and may
return `shutdown_incomplete` while a running handler finishes. Handlers cannot
be forcibly terminated. An accepted connection or pending TLS handshake
occupies a bounded slot; excess connections wait in the configured OS listen
backlog. Persistent sessions and streaming are available through the
concurrent servers; routing and unbounded queues are outside this scope.

**Planned:** further interoperability and shutdown qualification and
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

Run the bounded integration workflows with `python3 tests/integration.py`,
`python3 tests/concurrent_integration.py`, and
`python3 tests/web_integration.py`. Use `--https` with the application
workflow to check the same public APIs over TLS; `--custom-errors`,
`--cors global`, and `--cors group` select additional application cases.
The concurrent and application workflows accept `--development` to exercise
Vix's automatic development sanitizers. The workflows use local connections
and temporary certificates. The complete framework is
exported as package target `rix`; `http` and `https` remain compatibility
aliases for that same target in `vix.package.toml`.
`python3 tests/resource_experiment.py` records repeated Release resource and
latency observations in `/tmp/rix-resource-observations.json`.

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
`stop(wait_ms)`, `stop_gracefully(grace_ms, wait_ms)`, and `stats`.
`ConcurrentServerConfig` sets active connections,
fixed handler workers, pending handler slots and per-session deadlines. It also
accepts `max_reserved_message_bytes`. Each admitted slot reserves the sum of
the Vix decoded-request and serialized-response ceilings. Zero derives the
budget from `max_active_connections`; a smaller explicit budget reduces the
number of slots admitted. For example:

```cpp
rix::ConcurrentServerConfig config;
config.max_active_connections = 8;
config.handler_workers = 2;
config.pending_handlers = 2;
config.max_reserved_message_bytes = 4 *
    (config.limits.total_decoded_message_bytes +
     config.limits.serialized_message_bytes); // Admit at most four sessions.
```

`keep_alive` opts into serial HTTP/1.1 reuse on both HTTP and HTTPS. The
default remains one exchange per connection. `max_requests_per_connection`
and `idle_timeout_ms` bound reuse. An idle persistent connection holds one
connection slot but no handler slot; request counts are separate from
connection counts in `ServerStats`. Buffered request and response bodies
retain the current 64 KiB Vix public limit.

For larger transfers, `serve_stream(StreamingHandler)` starts application
work after request headers. `StreamExchange::read_body` consumes bounded
chunks; `begin_response`, `write_body` and `finish_response` produce a fixed
length or chunked response. For example:

```cpp
config.max_stream_request_bytes = 64 * 1024 * 1024;
config.max_stream_response_bytes = 64 * 1024 * 1024;
config.stream_chunk_bytes = 16 * 1024;
```

Streaming handlers run on the fixed Vix Concurrency workers and must complete
the request body before responding. Slow network reads or writes can occupy a
worker until their finite deadline. Admission and pending work stay bounded;
when all workers are occupied, additional handlers may be rejected. See the
architecture record for cancellation, memory ownership and the currently
unsupported HTTP protocol features.

This is reserved logical capacity, not allocated memory or a process RSS
limit. Vix HTTP validates configured message sizes and header counts; Rix
rejects limits outside Vix's supported ceilings. `ServerStats` reports live
connection, handshake and handler counts, current/peak reservations, resource
rejections and deadline expirations. These are bounded summaries, not a
per-client log. Application handler memory, TLS internals and kernel buffers
remain outside Rix accounting.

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
handshakes, and stops accepting. `stop_gracefully` closes admission, permits
active work to complete during its bounded grace period, then requests
cancellation. Idle persistent sessions cannot extend the drain indefinitely.
An active exchange may finish during grace; a new exchange does not start.
The stop operation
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
