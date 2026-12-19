# Web capability dependency gaps

Checked against the installed Vix `3.0.0-dev.127227c` public SDK on Linux
x86-64. These are implementation blockers for the requested contracts, not
claims that the concepts cannot be implemented in Vix. Rix does not ship the
features below in the current `next` branch.

## Static file serving

The public Vix Files `OpenOptions` supports access and creation disposition,
but has no no-follow or directory-relative opening option. `Path` operations
are lexical and explicitly do not guarantee filesystem containment. Vix
`info(path)` examines a path, not the subsequently opened file. Rix's existing
`Response::file(path)` stores a path and `AppTransfer.cpp` opens it later.
Checking a candidate path with `canonical` or `info` and opening it later
would permit a symlink or directory replacement between the check and the
open. That can serve a file outside the configured root. Path validation alone
cannot close this race. Therefore Rix does not advertise a safe directory
mapping, range responses, conditional responses, or static-file caching yet.

The smallest useful public Vix Files contract is an owned directory handle
opened on a trusted root, a no-follow operation that opens a regular file
relative to that handle without following symlinks in any component, and
size/modification metadata for the *opened* file. Rix would retain that open
file through response transmission, apply URL path decoding and validation,
then use its existing bounded file-transfer path for ranges and HEAD.
An explicitly documented platform-specific secure adapter is another design
option, but has not been adopted or verified here.

## Webhook HMAC verification

The installation contains public `vix/crypto/hmac.hpp`,
`vix/crypto/compare.hpp`, and `libvix_crypto.a`. The native SDK usage manifest
at `share/vix/native-sdk-usage.json` does not list a Crypto component, and
there is no exported Vix CMake Crypto target. Declaring `Crypto` in
`[targets.sdk].private` causes `vix build web_contract --verbose` to fail
semantic validation before compilation with `error[B0000]: Native build
failed; native project semantic validation failed`.

A supported Crypto SDK component must declare the library, its managed
OpenSSL Crypto dependency if needed, and a native CMake target. Once Rix can
declare that dependency, it can use Vix HMAC-SHA256 and constant-time compare
for a provider-neutral timestamp/raw-body signature middleware. A bounded
local replay store can only guarantee replay rejection within one process;
shared deployments need an application supplied atomic store.

## WebSocket

Public `vix::http::PersistentServerSession` owns the accepted transport and
buffered bytes after an HTTP message. Its public operations receive HTTP
requests, send buffered or streaming HTTP responses, query readiness, and
close; none transfers an upgraded connection to application code. The Vix TLS
channel is held by the HTTP/TLS integration. Rix cannot take it through a
public API. Sending a 101 response through normal HTTP framing and then
starting a separate socket session would lose ownership, buffered bytes,
connection accounting, or TLS security.

The minimal public Vix contract is an HTTP Upgrade transition that validates
and sends the 101 response without HTTP body framing, atomically yields an
owned bidirectional TCP or TLS stream plus any buffered post-header bytes,
and retains explicit cancellation, deadlines, and connection-lifecycle
accounting. With that contract, Rix can implement RFC 6455 frames, limits,
close semantics, routing, middleware, and tests without accessing Vix private
state. No WebSocket handshake-only implementation has been shipped.
