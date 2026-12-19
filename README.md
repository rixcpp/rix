# Rix

**A resource-efficient native C++ web framework built for performance, predictability, and simplicity.**

## Why Rix?

**Powerful applications should not require powerful hardware.**

Building powerful web applications should not mean requiring expensive infrastructure, excessive memory, or unnecessary CPU resources. Yet performance is often treated as a benchmark result rather than a property of the architecture itself.

Rix takes a different approach.

It is designed around efficient resource utilization, predictable concurrency, controlled connection lifecycles, and robust server behavior under load. From resource limits and deadlines to cancellation and graceful shutdown, these concerns are part of the framework's design rather than optimizations added afterward.

Rix also aims to make native C++ web development approachable without sacrificing control. Developers can start with a straightforward API for routes, requests, responses, and application logic, while experienced engineers can access the deeper server capabilities needed to build demanding backend services.

**Simple to approach. Explicit where it matters. Efficient by design.**

## Built on Vix.cpp, with a distinct identity

Rix is a dedicated C++ web framework built on [Vix.cpp](https://vixcpp.com/). It is a separate project with its own API, architecture, roadmap, and responsibility: web application development.

The relationship between the two projects follows one fundamental rule:

**Rix depends on Vix. Vix does not depend on Rix.**

Vix provides the native systems foundations, including networking, HTTP, TLS, and concurrency. Rix builds on these foundations to provide the web application layer: routing, handlers, requests, responses, middleware, and application lifecycle management.

This separation allows Rix to focus on web development without duplicating the underlying systems infrastructure, while Vix remains a general-purpose C++ programming platform.

## An architecture built in three layers

Rix follows three architectural layers:

1. **Server Core:** HTTP/HTTPS serving, bounded concurrency, connection lifecycle, streaming, resource limits, deadlines, cancellation, and graceful shutdown.
2. **Web Capabilities:** Routing, request and response handling, validation, middleware, file transfers, real-time communication, and other web-specific functionality.
3. **Framework Ecosystem:** Higher-level integrations and tools such as authentication, database access, caching, API tooling, and background jobs.

Each layer builds on the responsibilities of the one beneath it. The ecosystem grows progressively on top of a reliable server foundation.

The priority is not to accumulate features or chase benchmark records. It is to build a framework whose resource usage and behavior can be understood, tested, and trusted.

Developed by [Softadastra](https://softadastra.com/).

[Official Website](https://rixcpp.org) · [Source Code](https://github.com/rixcpp/rix) · [Vix Registry](https://registry.vixcpp.com/) · [Vix Documentation](https://vixcpp.com/docs/)

## Quick start

A Rix application registers routes and starts an HTTP server:

```cpp
#include <rix/rix.hpp>
#include <vix/Print.hpp>

int main()
{
  rix::App app;

  app.get("/", []{
    return "Hello from Rix!";
  });

  app.get("/health", []{
    return rix::json("status", "ok");
  });

  app.get("/packages/{name}", [](const rix::Request &request){
    return rix::json("name", request.param("name"));
  });

  auto result = app.run(8080);

  if (!result){
    (void)vix::print("Rix server failed:", result.error().message());
    return 1;
  }

  return 0;
}
```

`app.run(8080)` serves HTTP on port 8080 and returns a `vix::Result<rix::ServerStats>` when
execution ends. Request handlers can return text, JSON, or a `rix::Response`. See
[`examples/web_app.cpp`](examples/web_app.cpp) for routes, groups, cookies, CORS, and
validation.

## Install through the Vix Registry

Rix is packaged as a native Vix library. **Once this repository has been published under the
`rixcpp/rix` package identity**, add it to a C++20 Vix project:

```sh
vix add rixcpp/rix
vix install
```

Check the Registry entry before installing. Its repository URL should point to
[`rixcpp/rix`](https://github.com/rixcpp/rix), and the selected version should expose
`<rix/rix.hpp>`. The package identity and publication status must be confirmed for each release.

The package manifest, [`vix.package.toml`](vix.package.toml), exports the `rix` native target.
The `http` and `https` export names are compatibility aliases for that same target, not separate
framework implementations. Vix handles dependency resolution and the project's lockfile.

For package installation and version management, see the [Vix Registry documentation](https://registry.vixcpp.com/docs).

## Application interfaces

| Interface                                                    | Purpose                                                                              |
| ------------------------------------------------------------ | ------------------------------------------------------------------------------------ |
| `rix::App`                                                   | Register routes and middleware; run an HTTP or HTTPS application.                    |
| `rix::Request`                                               | Read route parameters, query values, headers, and request bodies.                    |
| `rix::Response`                                              | Build HTTP status codes, headers, text, and JSON responses.                          |
| `rix::Json` and `rix::json()`                                | Work with structured JSON values.                                                    |
| `rix::Validation`                                            | Check request fields and produce validation errors.                                  |
| `rix::Next`                                                  | Continue a middleware chain once, or allow middleware to return a response directly. |
| `rix::HttpServer` and `rix::HttpsServer`                     | Process a connection using the lower-level sequential server interfaces.             |
| `rix::HttpConcurrentServer` and `rix::HttpsConcurrentServer` | Serve multiple connections with configured limits and lifecycle controls.            |

The main application header is:

```cpp
#include <rix/rix.hpp>
```

Use narrower public headers, such as `<rix/Server.hpp>` or `<rix/Validation.hpp>`, when an
application does not need the full application interface.

### Routes and validation

Route patterns can contain named parameters. Validation can check JSON fields before a handler
creates a response:

```cpp
app.post("/packages", [](const rix::Request &request) -> rix::Response {
  rix::Validation valid{request};
  valid.string("name", 1, 80);

  if (auto error = valid.error())
    return *error;

  rix::Response response;
  return response.created().json("name", valid.value().at("name"));
});
```

The example returns a validation response for invalid input, or HTTP 201 with a JSON body for a
valid package name. More complex rules can be expressed with `rix::ValidationRules` and applied
to a request.

### Middleware

Middleware receives a mutable request and a `rix::Next` continuation. It can inspect or modify
request context, return a response directly, or call `next()` to continue processing. A
continuation can be called only once.

```cpp
app.use([](rix::Request &request, rix::Next &next) {
  request.set("scope", "example");

  auto response = next();
  response.header("X-Rix-Example", "1");
  return response;
});
```

Handlers and middleware may execute concurrently. Any shared application state must be
synchronized appropriately.

## HTTP, HTTPS, and resource limits

For application routing, use `rix::App`. For direct control over request handling and server
lifecycle, use the Server Core interfaces.

- `HttpServer` and `HttpsServer` provide sequential `serve_one()` operations. Their execution is thread-affine.
- `HttpConcurrentServer` and `HttpsConcurrentServer` provide bounded concurrent operation, explicit stop controls, and server statistics.
- `ConcurrentServerConfig` configures active connections, handler workers, pending handlers, deadlines, and logical message reservations.
- HTTP/1.1 keep-alive is opt-in. By default, a connection handles one exchange.
- `serve_stream()` supports incremental request bodies and bounded response writes through `StreamExchange`.

The logical message reservation budget is **not** a process memory limit. Application
allocations, TLS implementation memory, and operating-system buffers are outside that
accounting.

HTTPS uses Vix TLS facilities and requires a certificate chain and matching private key. TLS
transport security does not provide application authentication or authorization.

See [Server architecture](docs/architecture/server-foundation.md) for the execution model,
ownership, cancellation, shutdown behavior, and resource limits.

## Examples

| Example                                                     | Description                                                              |
| ----------------------------------------------------------- | ------------------------------------------------------------------------ |
| [`web_app.cpp`](examples/web_app.cpp)                       | Application routing, groups, middleware, and validation.                 |
| [`app_infrastructure.cpp`](examples/app_infrastructure.cpp) | File transfers, streaming routes, and additional application facilities. |
| [`http_server.cpp`](examples/http_server.cpp)               | Sequential HTTP server.                                                  |
| [`https_server.cpp`](examples/https_server.cpp)             | Sequential HTTPS server.                                                 |
| [`http_multi_server.cpp`](examples/http_multi_server.cpp)   | Concurrent HTTP server with capacity controls.                           |
| [`https_multi_server.cpp`](examples/https_multi_server.cpp) | Concurrent HTTPS server with TLS and capacity controls.                  |

The two concurrent examples share [`MultiExample.hpp`](examples/MultiExample.hpp).

## Build and test from source

Rix uses the native Vix project manifest [`vix.toml`](vix.toml) and requires a C++20 compiler
and a compatible Vix installation with the necessary SDK domains.

From the repository root:

```sh
vix build
vix test --verbose
```

Run the application example:

```sh
vix run web_example
```

Or run the sequential HTTP example on port 8080:

```sh
vix run http_example -- 8080
```

From another terminal:

```sh
curl http://127.0.0.1:8080/health
```

The sequential example processes one connection and exits. Use port `0` to request an
operating-system-assigned port. HTTPS examples require a certificate chain and private key; see
their source files for their command-line arguments.

Linux integration tests are available under [`tests/`](tests/), including `integration.py`,
`concurrent_integration.py`, and `web_integration.py`. These workflows also require relevant
external tools such as Python, OpenSSL, or curl. Some tests exercise timing, resource usage, and
sanitizer behavior and should be interpreted in the environment where they were run.

## Compatibility and maturity

Rix is a C++20 native Vix project. The Server Core has been functionally exercised on Linux
x86-64; the conditions, evidence, and remaining limits are recorded in the [server architecture document](docs/architecture/server-foundation.md). This is not a certification of production
suitability or a guarantee of identical behavior across platforms.

**The public API boundary is the set of interfaces directly included by `<rix/rix.hpp>` for the
version in use.** Features exposed only through other headers, including multipart and SSE
facilities where they are not part of that umbrella, should be treated as experimental until
their contracts and qualification are explicitly established. Examples demonstrate usage; their
presence does not by itself establish API stability.

Before deploying, review the version-specific support status, server resource limits, TLS
configuration, handler concurrency, and the application's own security requirements.

## Project structure

```text
include/rix/     Public framework headers
src/             Framework implementation
examples/        Standalone and application examples
tests/           Contract and integration tests
docs/            Architecture and engineering documentation
vix.toml         Native Vix project manifest
vix.package.toml Registry package export manifest
```

Rix owns application-facing web interfaces. Vix owns the underlying networking, HTTP protocol
handling, TLS, cancellation, and concurrency facilities. The framework does not replace those
Vix domains or introduce a separate build system.

## Contributions

Issues and pull requests are welcome at [github.com/rixcpp/rix](https://github.com/rixcpp/rix).
For changes to public contracts, concurrency behavior, or resource ownership, include an
explanation of the intended behavior and tests covering success and failure paths.

## License

Rix is distributed under the [MIT License](LICENSE).
