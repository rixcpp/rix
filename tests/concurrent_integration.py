#!/usr/bin/env python3
"""Bounded HTTP/HTTPS concurrency and lifecycle integration tests for Rix.

This Linux-only test suite exercises the installed Vix CLI and the Rix
multi-connection server examples through real HTTP and HTTPS clients.

Coverage includes:
- HTTP and HTTPS server builds and TLS certificate setup.
- Concurrent connections, handler scheduling, and overload rejection.
- Bounded connection admission and message resource reservations.
- Session deadlines, graceful shutdown, and cancellation behavior.
- TLS handshake isolation, failure recovery, and connection limits.
- Keep-alive, request pipelining, and fragmented HTTP requests.
- Streaming uploads, chunked responses, and malformed HTTP framing.
- Slow-reader isolation and streaming resource recovery.
- Thread counts, descriptors, linked libraries, and server statistics.

The script records command results and server observations in a JSON file
inside the selected artifact directory. It also enforces bounded wait times
and performs process cleanup when a scenario fails.

Run from a Linux environment with the Vix CLI, OpenSSL, curl, and readelf
available. Use --development to select the installed CLI's development mode,
--vix to select the CLI executable, and --artifacts to select the output path.

Timing assertions are environment-dependent. Passing this suite does not
constitute proof of complete concurrency or security correctness.
"""

import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import select
import signal
import socket
import ssl
import subprocess
import tempfile
import time


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--vix", default="vix")
    parser.add_argument("--artifacts", type=Path)
    parser.add_argument("--development", action="store_true",
                        help="use the installed CLI's automatic development sanitizers")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    work = args.artifacts or Path(tempfile.mkdtemp(prefix="rix-concurrent-"))
    work.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, NO_COLOR="1")
    env.pop("VIX_NATIVE_ENGINE_PLANNER", None)
    exports = re.findall(r'\[\[exports\]\]\s+name = "([^"]+)"\s+'
                         r'project-target = "([^"]+)"',
                         (root / "vix.package.toml").read_text())
    assert exports == [("rix", "rix"), ("http", "rix"), ("https", "rix")], exports
    records = []
    live = []

    def command(name, argv, timeout=90):
        result = subprocess.run(argv, cwd=root, env=env, text=True,
                                capture_output=True, timeout=timeout)
        records.append(dict(case=name, status=result.returncode,
                            stdout=result.stdout, stderr=result.stderr))
        assert result.returncode == 0, (name, result.stdout, result.stderr)
        return result

    mode = [] if args.development else ["-r"]
    command("build-http-multi", [args.vix, "build", "http_multi_example", *mode])
    command("build-https-multi", [args.vix, "build", "https_multi_example", *mode])
    cert, key = work / "cert.pem", work / "key.pem"
    command("fixture-certificate", ["openssl", "req", "-x509", "-newkey", "rsa:2048",
            "-nodes", "-days", "1", "-subj", "/CN=localhost",
            "-addext", "subjectAltName=DNS:localhost", "-keyout", str(key),
            "-out", str(cert)])

    def spawn(https=False, max_active=4, workers=2, pending=2,
              deadline=2000, stop_wait=3000, message_budget=None,
              keep_alive=None, stream=False):
        target = "https_multi_example" if https else "http_multi_example"
        values = ["0", str(max_active), str(workers), str(pending),
                  str(deadline), str(stop_wait)]
        if https:
            values += [str(cert), str(key)]
        if message_budget is not None:
            values.append(str(message_budget))
        if keep_alive is not None:
            values.append(f"--keep-alive={keep_alive[0]},{keep_alive[1]}")
        if stream:
            values.append("--stream")
        proc = subprocess.Popen([args.vix, "run", target, *mode, "--", *values],
                                cwd=root, env=env, text=True, stdin=subprocess.PIPE,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                start_new_session=True)
        live.append(proc)
        ready, _, _ = select.select([proc.stdout], [], [], 20)
        if not ready:
            raise AssertionError(f"{target} did not report readiness")
        line = proc.stdout.readline().strip()
        match = re.fullmatch(r"LISTENING ([0-9]+)", line)
        assert match, (target, line, proc.poll())
        return proc, int(match.group(1))

    def finish(name, proc, expect_incomplete=False, grace_ms=None):
        proc.stdin.write(f"grace {grace_ms}\n" if grace_ms is not None else "stop\n")
        proc.stdin.flush()
        try:
            status = proc.wait(timeout=9)
        except subprocess.TimeoutExpired:
            raise AssertionError(f"{name} did not stop within its test deadline")
        stdout, stderr = proc.stdout.read(), proc.stderr.read()
        output = stdout + "\n" + stderr

        live.remove(proc)
        observation = dict(case=name, status=status, stdout=stdout, stderr=stderr)
        records.append(observation)

        match = re.search(r"STATS accepted=(\d+) completed=(\d+) failed=(\d+) "
                          r"cancelled=(\d+) accept_failures=(\d+) "
                          r"handler_rejections=(\d+) peak_active=(\d+) "
                          r"resource_rejections=(\d+) deadlines=(\d+) "
                          r"reserved=(\d+) peak_reserved=(\d+)", output)
        assert status == 0 and match, (name, status, stdout, stderr)
        stats = dict(zip(("accepted", "completed", "failed", "cancelled",
                          "accept_failures", "handler_rejections", "peak_active",
                          "resource_rejections", "deadlines", "reserved",
                          "peak_reserved"),
                         map(int, match.groups())))
        assert stats["reserved"] == 0, (name, stats)
        assert ("FIRST_STOP_INCOMPLETE" in output) == expect_incomplete, (name, output)
        observation["stats"] = stats
        return stats

    def curl(port, path="/health", https=False, trusted=True, peer="localhost"):
        url = f"{'https' if https else 'http'}://{peer if https else '127.0.0.1'}:{port}{path}"
        argv = ["curl", "--silent", "--show-error", "--noproxy", "*",
                "--connect-timeout", "2", "--max-time", "4"]
        if https:
            if trusted:
                argv += ["--cacert", str(cert)]
            argv += ["--resolve", f"{peer}:{port}:127.0.0.1"]
        before = time.monotonic()
        result = subprocess.run([*argv, url], text=True, capture_output=True,
                                timeout=6, cwd=root, env=env)
        return dict(status=result.returncode, body=result.stdout,
                    error=result.stderr, seconds=round(time.monotonic() - before, 4))

    def check_ok(result, expected):
        assert result["status"] == 0 and result["body"] == expected, result

    def raw_peer(port, https):
        peer = socket.create_connection(("127.0.0.1", port), timeout=2)
        peer.settimeout(3)
        if https:
            peer = ssl.create_default_context(cafile=str(cert)).wrap_socket(
                peer, server_hostname="localhost")
        return peer

    def read_http_response(reader):
        status = reader.readline(8192)
        assert status == b"HTTP/1.1 200 OK\r\n", status
        headers = {}
        for _ in range(100):
            line = reader.readline(8192)
            if line == b"\r\n":
                break
            name, separator, value = line.partition(b":")
            assert separator and line.endswith(b"\r\n"), line
            headers[name.lower()] = value.strip().lower()
        else:
            raise AssertionError("response headers exceeded test bound")
        chunks = []
        if headers.get(b"transfer-encoding") == b"chunked":
            total = 0
            while True:
                line = reader.readline(100)
                size = int(line.strip().split(b";", 1)[0], 16)
                assert size <= 16384 and total + size <= 1024 * 1024
                if size == 0:
                    assert reader.readline(8192) == b"\r\n"
                    break
                data = reader.read(size)
                assert len(data) == size and reader.read(2) == b"\r\n"
                chunks.append(data)
                total += size
        else:
            length = int(headers[b"content-length"])
            assert length <= 1024 * 1024
            remaining = length
            while remaining:
                chunk = reader.read(remaining)
                assert chunk, "response ended before Content-Length"
                chunks.append(chunk)
                remaining -= len(chunk)
        body = b"".join(chunks)
        return headers, body

    def resource_sample(proc):
        pending = [proc.pid]
        candidates = []
        while pending:
            pid = pending.pop()
            try:
                children = Path(f"/proc/{pid}/task/{pid}/children").read_text().split()
                pending.extend(map(int, children))
                executable = Path(f"/proc/{pid}/exe").resolve().name
                if executable in ("http_multi_example", "https_multi_example"):
                    candidates.append(pid)
            except (FileNotFoundError, ProcessLookupError):
                pass
        assert len(candidates) == 1, (proc.pid, candidates)
        pid = candidates[0]
        status = Path(f"/proc/{pid}/status").read_text()
        return dict(pid=pid,
                    threads=int(re.search(r"^Threads:\s+(\d+)", status, re.M).group(1)),
                    rss_kib=int(re.search(r"^VmRSS:\s+(\d+)", status, re.M).group(1)),
                    descriptors=len(list(Path(f"/proc/{pid}/fd").iterdir())))

    def link_dependencies(pid):
        result = subprocess.run(["readelf", "-d", f"/proc/{pid}/exe"],
                                text=True, capture_output=True, timeout=3)
        assert result.returncode == 0, result.stderr
        return result.stdout

    def current(proc):
        proc.stdin.write("stats\n")
        proc.stdin.flush()
        ready, _, _ = select.select([proc.stdout], [], [], 2)
        assert ready, "current statistics did not arrive"
        line = proc.stdout.readline().strip()
        match = re.fullmatch(
            r"CURRENT active=(\d+) handshakes=(\d+) pending_handlers=(\d+) "
            r"running_handlers=(\d+) reserved=(\d+) peak_reserved=(\d+) "
            r"resource_rejections=(\d+) deadlines=(\d+)", line)
        assert match, line
        return dict(zip(("active", "handshakes", "pending_handlers",
                         "running_handlers", "reserved", "peak_reserved",
                         "resource_rejections", "deadlines"), map(int, match.groups())))

    def wait_retired(proc):
        deadline = time.monotonic() + 3
        while current(proc)["active"]:
            assert time.monotonic() < deadline, "completed exchange did not retire"
            time.sleep(0.01)

    try:
        # Slow network input and slow application work do not block another
        # session. Failed handlers and disconnected clients stay isolated.
        proc, port = spawn()
        idle = resource_sample(proc)
        plain_dependencies = link_dependencies(idle["pid"])
        assert (
            "libssl" not in plain_dependencies
            and "libcrypto" not in plain_dependencies
        )
        slow_socket = socket.create_connection(("127.0.0.1", port), timeout=2)
        slow_socket.sendall(b"GET /health HTTP/1.1\r\nHost: localhost\r\n")
        time.sleep(0.08)
        active = resource_sample(proc)
        assert active["threads"] == idle["threads"], (idle, active)
        fast = curl(port)
        check_ok(fast, "RIX_MULTI_OK")
        assert fast["seconds"] < 0.5, fast
        with ThreadPoolExecutor(max_workers=2) as pool:
            slow = pool.submit(curl, port, "/slow")
            time.sleep(0.08)
            unrelated = curl(port)
            check_ok(unrelated, "RIX_MULTI_OK")
            assert unrelated["seconds"] < 0.25, unrelated
            check_ok(slow.result(timeout=5), "RIX_MULTI_OK")
        for path in ("/fail", "/boom"):
            failed = curl(port, path)
            assert failed["status"] != 0, failed
            check_ok(curl(port), "RIX_MULTI_OK")
        slow_socket.close()
        time.sleep(0.12)
        check_ok(curl(port), "RIX_MULTI_OK")
        stats = finish("http-overlap-failure-isolation", proc)
        assert stats["peak_active"] >= 2 and stats["failed"] >= 3, stats
        records.append(dict(case="http-resources", idle=idle, active=active,
                            slow_handler=slow.result(), unrelated=unrelated))

        # Once both accepted slots are occupied, the next connection remains
        # queued in the OS backlog until one session retires.
        proc, port = spawn(max_active=2, workers=1, pending=0, deadline=1500)
        admission_idle = resource_sample(proc)
        first = socket.create_connection(("127.0.0.1", port), timeout=2)
        second = socket.create_connection(("127.0.0.1", port), timeout=2)
        time.sleep(0.12)
        admission_full = resource_sample(proc)
        assert admission_full["threads"] == admission_idle["threads"]
        assert admission_full["descriptors"] >= admission_idle["descriptors"] + 2
        with ThreadPoolExecutor(max_workers=1) as pool:
            waiting = pool.submit(curl, port)
            time.sleep(0.2)
            assert not waiting.done(), "admission exceeded two active sessions"
            first.close()
            check_ok(waiting.result(timeout=4), "RIX_MULTI_OK")
        second.close()
        time.sleep(0.1)
        stats = finish("http-admission-bound", proc)
        assert stats["peak_active"] == 2, stats
        records.append(dict(case="http-admission-resources",
                            idle=admission_idle, full=admission_full))

        # Vix Concurrency rejects work beyond the configured fixed capacity.
        proc, port = spawn(max_active=4, workers=1, pending=0, deadline=3000)
        with ThreadPoolExecutor(max_workers=1) as pool:
            held = pool.submit(curl, port, "/hold")
            time.sleep(0.12)
            rejected = curl(port)
            assert rejected["status"] != 0, rejected
            check_ok(held.result(timeout=4), "RIX_MULTI_OK")
        check_ok(curl(port), "RIX_MULTI_OK")
        time.sleep(0.1)
        stats = finish("http-handler-capacity", proc)
        assert stats["handler_rejections"] >= 1, stats
        assert stats["resource_rejections"] >= 1, stats

        proc, port = spawn(max_active=3, workers=1, pending=1, deadline=5000)
        with ThreadPoolExecutor(max_workers=2) as pool:
            running = pool.submit(curl, port, "/hold")
            time.sleep(0.1)
            queued = pool.submit(curl, port, "/slow")
            for _ in range(30):
                handler_state = current(proc)
                if (
                    handler_state["running_handlers"] == 1
                    and handler_state["pending_handlers"] == 1
                ):
                    break
                time.sleep(0.02)
            assert (
                handler_state["running_handlers"] == 1
                and handler_state["pending_handlers"] == 1
            ), handler_state
            rejected = curl(port)
            assert rejected["status"] != 0, rejected
            check_ok(running.result(timeout=4), "RIX_MULTI_OK")
            check_ok(queued.result(timeout=4), "RIX_MULTI_OK")
        assert current(proc)["running_handlers"] == 0
        assert current(proc)["pending_handlers"] == 0
        check_ok(curl(port), "RIX_MULTI_OK")
        stats = finish("http-pending-handler-recovery", proc)
        assert stats["handler_rejections"] >= 1 and stats["resource_rejections"] >= 1

        # A finite read deadline retires a silent peer; stop cancels a pending
        # accept and a running handler is never forcibly terminated.
        proc, port = spawn(deadline=150)
        late = socket.create_connection(("127.0.0.1", port), timeout=2)
        time.sleep(0.35)
        late.close()
        check_ok(curl(port), "RIX_MULTI_OK")
        stats = finish("http-deadline", proc)
        assert stats["failed"] >= 1, stats
        assert stats["deadlines"] >= 1, stats

        proc, _ = spawn()
        finish("http-stop-pending-accept", proc)
        proc, port = spawn(workers=1, pending=0, deadline=3000, stop_wait=20)
        with ThreadPoolExecutor(max_workers=1) as pool:
            held = pool.submit(curl, port, "/hold")
            time.sleep(0.12)
            stats = finish("http-stop-running-handler", proc, expect_incomplete=True)
            held.result(timeout=4)
        assert stats["cancelled"] >= 1, stats

        proc, port = spawn(workers=1, pending=0, deadline=3000, stop_wait=1000)
        with ThreadPoolExecutor(max_workers=1) as pool:
            cooperating = pool.submit(curl, port, "/cooperative")
            time.sleep(0.12)
            before = time.monotonic()
            stats = finish("http-stop-cooperative-handler", proc)
            assert time.monotonic() - before < 1.0
            assert cooperating.result(timeout=3)["status"] != 0
        assert stats["cancelled"] >= 1, stats

        # HTTPS sessions also overlap after authenticated handshakes. An
        # invalid handshake or client trust failure does not stop the server.
        proc, port = spawn(https=True)
        secure_dependencies = link_dependencies(resource_sample(proc)["pid"])
        assert "libssl" in secure_dependencies and "libcrypto" in secure_dependencies
        ssl_context = ssl.create_default_context(cafile=str(cert))
        tls_socket = ssl_context.wrap_socket(
            socket.create_connection(("127.0.0.1", port), timeout=2),
            server_hostname="localhost"
        )
        tls_socket.sendall(b"GET /health HTTP/1.1\r\nHost: localhost\r\n")
        time.sleep(0.08)
        secure_fast = curl(port, https=True)
        check_ok(secure_fast, "RIX_MULTI_SECURE_OK")
        with ThreadPoolExecutor(max_workers=2) as pool:
            slow = pool.submit(curl, port, "/slow", True)
            time.sleep(0.08)
            unrelated = curl(port, https=True)
            check_ok(unrelated, "RIX_MULTI_SECURE_OK")
            assert unrelated["seconds"] < 0.35, unrelated
            check_ok(slow.result(timeout=5), "RIX_MULTI_SECURE_OK")
        tls_socket.close()
        invalid = socket.create_connection(("127.0.0.1", port), timeout=2)
        invalid.sendall(b"GET / HTTP/1.1\r\n\r\n")
        invalid.close()
        time.sleep(0.1)
        check_ok(curl(port, https=True), "RIX_MULTI_SECURE_OK")
        wrong = curl(port, https=True, peer="127.0.0.1")
        assert wrong["status"] == 51, wrong
        untrusted = curl(port, https=True, trusted=False)
        assert untrusted["status"] == 60, untrusted
        check_ok(curl(port, https=True), "RIX_MULTI_SECURE_OK")
        time.sleep(0.25)
        stats = finish("https-overlap-failure-isolation", proc)
        assert stats["peak_active"] >= 2 and stats["failed"] >= 1, stats
        records.append(dict(case="https-latency", slow=slow.result(),
                            unrelated=unrelated, fast=secure_fast))

        # A TCP peer that never sends ClientHello occupies one slot, but the
        # listener can admit another peer and complete its HTTPS exchange.
        proc, port = spawn(https=True, max_active=2, deadline=3000)
        handshake_idle = resource_sample(proc)
        stalled = socket.create_connection(("127.0.0.1", port), timeout=2)
        for _ in range(30):
            handshake_pending = resource_sample(proc)
            if handshake_pending["descriptors"] >= handshake_idle["descriptors"] + 1:
                break
            time.sleep(0.01)
        assert handshake_pending["descriptors"] >= handshake_idle["descriptors"] + 1
        responsive = curl(port, https=True)
        check_ok(responsive, "RIX_MULTI_SECURE_OK")
        assert responsive["seconds"] < 1.0, responsive
        stalled.settimeout(0.05)
        try:
            stalled.recv(1)
            raise AssertionError("stalled handshake retired before responsive exchange")
        except socket.timeout:
            pass
        stalled.close()
        check_ok(curl(port, https=True), "RIX_MULTI_SECURE_OK")
        stats = finish("https-independent-handshake", proc)
        assert stats["peak_active"] == 2 and stats["failed"] >= 1, stats
        records.append(dict(case="https-handshake-resources",
                            idle=handshake_idle, pending=handshake_pending,
                            responsive=responsive))

        # An incomplete TLS record keeps this handshake pending during a
        # second exchange. Supplying its invalid payload then fails only the
        # malformed peer and leaves the listener usable.
        proc, port = spawn(https=True, max_active=2, deadline=3000)
        malformed = socket.create_connection(("127.0.0.1", port), timeout=2)
        malformed.sendall(b"\x16\x03\x03\x00\x08")
        time.sleep(0.1)
        overlapping = curl(port, https=True)
        check_ok(overlapping, "RIX_MULTI_SECURE_OK")
        assert overlapping["seconds"] < 1.0, overlapping
        malformed.sendall(b"not-tls!")
        malformed.close()
        time.sleep(0.1)
        check_ok(curl(port, https=True), "RIX_MULTI_SECURE_OK")
        stats = finish("https-malformed-handshake-isolation", proc)
        assert stats["peak_active"] == 2 and stats["failed"] >= 1, stats

        # A pending handshake is part of capacity. One admitted slot cannot
        # turn into an unbounded queue of handshake operations.
        proc, port = spawn(https=True, max_active=1, deadline=3000)
        stalled = socket.create_connection(("127.0.0.1", port), timeout=2)
        time.sleep(0.1)
        with ThreadPoolExecutor(max_workers=1) as pool:
            waiting = pool.submit(curl, port, "/health", True)
            time.sleep(0.2)
            assert not waiting.done(), "TLS handshake bypassed connection capacity"
            stalled.close()
            check_ok(waiting.result(timeout=4), "RIX_MULTI_SECURE_OK")
        stats = finish("https-handshake-capacity", proc)
        assert stats["peak_active"] == 1 and stats["failed"] >= 1, stats

        # A budget for one slot bounds logical reservations even when the
        # configured connection cap is larger. Retirement releases capacity.
        for secure in (False, True):
            proc, port = spawn(https=secure, max_active=4,
                               message_budget=262144, deadline=3000)
            stalled = socket.create_connection(("127.0.0.1", port), timeout=2)
            time.sleep(0.1)
            full = current(proc)
            assert full["active"] == 1 and full["reserved"] == 262144, full
            if secure:
                assert full["handshakes"] == 1, full
            with ThreadPoolExecutor(max_workers=1) as pool:
                waiting = pool.submit(curl, port, "/health", secure)
                time.sleep(0.15)
                assert not waiting.done(), "message budget did not bound admission"
                stalled.close()
                check_ok(waiting.result(timeout=4),
                         "RIX_MULTI_SECURE_OK" if secure else "RIX_MULTI_OK")
            recovered = current(proc)
            assert recovered["active"] == 0 and recovered["reserved"] == 0, recovered
            stats = finish("https-budget-recovery" if secure else "http-budget-recovery", proc)
            assert stats["peak_active"] == 1 and stats["peak_reserved"] == 262144, stats
            records.append(dict(case="https-budget" if secure else "http-budget",
                                full=full, recovered=recovered))

        # Vix rejects bodies above its configured ceiling and the server
        # continues serving unrelated peers. Response serialization is also
        # checked before transmission.
        for secure in (False, True):
            proc, port = spawn(https=secure)
            check_ok(curl(port, "/large-response", secure), "x" * 32768)
            too_large = curl(port, "/oversize-response", secure)
            assert too_large["status"] != 0, too_large
            context = ssl_context if secure else None
            raw = socket.create_connection(("127.0.0.1", port), timeout=2)
            if context:
                raw = context.wrap_socket(raw, server_hostname="localhost")
            raw.sendall(b"POST /health HTTP/1.1\r\nHost: localhost\r\n"
                        b"Content-Length: 65537\r\n\r\n")
            raw.close()
            raw = socket.create_connection(("127.0.0.1", port), timeout=2)
            if context:
                raw = context.wrap_socket(raw, server_hostname="localhost")
            raw.sendall(b"GET /health HTTP/1.1\r\nX-Large: " + b"x" * 32769 + b"\r\n\r\n")
            raw.close()
            raw = socket.create_connection(("127.0.0.1", port), timeout=2)
            if context:
                raw = context.wrap_socket(raw, server_hostname="localhost")
            raw.sendall(b"GET /health HTTP/1.1\r\n" +
                        b"X-Field: 1\r\n" * 101 + b"\r\n")
            raw.close()
            for _ in range(100):
                retired = current(proc)
                if retired["active"] == 0:
                    break
                time.sleep(0.03)
            assert retired["active"] == 0 and retired["reserved"] == 0, retired
            check_ok(curl(port, https=secure),
                     "RIX_MULTI_SECURE_OK" if secure else "RIX_MULTI_OK")
            stats = finish("https-message-limits" if secure else "http-message-limits", proc)
            assert stats["resource_rejections"] >= 1 and stats["failed"] >= 1, stats

        proc, port = spawn(https=True, max_active=2, workers=1,
                           pending=0, deadline=1500)
        secure_idle = resource_sample(proc)
        tls_first = ssl_context.wrap_socket(
            socket.create_connection(("127.0.0.1", port), timeout=2),
            server_hostname="localhost")
        tls_second = ssl_context.wrap_socket(
            socket.create_connection(("127.0.0.1", port), timeout=2),
            server_hostname="localhost")
        time.sleep(0.12)
        secure_full = resource_sample(proc)
        assert secure_full["threads"] == secure_idle["threads"]
        with ThreadPoolExecutor(max_workers=1) as pool:
            waiting = pool.submit(curl, port, "/health", True)
            time.sleep(0.2)
            assert not waiting.done(), "HTTPS admission exceeded two active sessions"
            tls_first.close()
            check_ok(waiting.result(timeout=4), "RIX_MULTI_SECURE_OK")
        tls_second.close()
        time.sleep(0.1)
        stats = finish("https-admission-bound", proc)
        assert stats["peak_active"] == 2, stats
        records.append(dict(case="https-admission-resources",
                            idle=secure_idle, full=secure_full))

        proc, port = spawn(https=True)
        stalled_handshake = socket.create_connection(("127.0.0.1", port), timeout=2)
        time.sleep(0.1)
        before = time.monotonic()
        finish("https-stop-stalled-handshake", proc)
        assert time.monotonic() - before < 3.0
        stalled_handshake.close()

        for name, secure in (("http-repeat", False), ("https-repeat", True)):
            for index in range(2):
                proc, port = spawn(https=secure)
                check_ok(curl(port, https=secure),
                         "RIX_MULTI_SECURE_OK" if secure else "RIX_MULTI_OK")
                time.sleep(0.1)
                finish(f"{name}-{index}", proc)

        # Admission closes at the beginning of graceful stop, while work
        # already in a handler may complete before the grace period expires.
        for name, secure in (("http", False), ("https", True)):
            proc, port = spawn(https=secure)
            finish(f"{name}-graceful-idle", proc, grace_ms=200)

            proc, port = spawn(https=secure, stop_wait=20)
            with ThreadPoolExecutor(max_workers=1) as pool:
                response = pool.submit(curl, port, "/slow", secure)
                deadline = time.monotonic() + 2
                while current(proc)["running_handlers"] == 0:
                    assert time.monotonic() < deadline, "slow handler did not start"
                    time.sleep(0.01)
                stats = finish(f"{name}-graceful-drain", proc, grace_ms=1000)
                check_ok(response.result(timeout=4),
                         "RIX_MULTI_SECURE_OK" if secure else "RIX_MULTI_OK")
                assert stats["completed"] == 1 and stats["cancelled"] == 0, stats

            proc, port = spawn(https=secure, stop_wait=20)
            with ThreadPoolExecutor(max_workers=1) as pool:
                response = pool.submit(curl, port, "/hold", secure)
                deadline = time.monotonic() + 2
                while current(proc)["running_handlers"] == 0:
                    assert time.monotonic() < deadline, "held handler did not start"
                    time.sleep(0.01)
                stats = finish(f"{name}-grace-expired", proc,
                               expect_incomplete=True, grace_ms=50)
                assert response.result(timeout=4)["status"] != 0
                assert stats["cancelled"] >= 1, stats

        proc, port = spawn(https=True)
        stalled_handshake = socket.create_connection(("127.0.0.1", port), timeout=2)
        deadline = time.monotonic() + 2
        while current(proc)["handshakes"] == 0:
            assert time.monotonic() < deadline, "handshake did not start"
            time.sleep(0.01)
        stats = finish("https-grace-expired-handshake", proc, grace_ms=50)
        stalled_handshake.close()
        assert stats["cancelled"] >= 1, stats

        # Both responses must arrive in order on the same authenticated TCP
        # connection, including when both requests arrive in one transport read.
        for name, secure in (("http", False), ("https", True)):
            proc, port = spawn(https=secure, keep_alive=(2, 500))
            with raw_peer(port, secure) as peer:
                reader = peer.makefile("rb", buffering=0)
                peer.sendall(b"GET /first HTTP/1.1\r\nHost: localhost\r\n\r\n"
                             b"GET /second HTTP/1.1\r\nHost: localhost\r\n\r\n")
                first_headers, first_body = read_http_response(reader)
                second_headers, second_body = read_http_response(reader)
                expected = b"RIX_MULTI_SECURE_OK" if secure else b"RIX_MULTI_OK"
                assert first_body == second_body == expected
                assert first_headers.get(b"connection") != b"close"
                assert second_headers.get(b"connection") == b"close"
                assert peer.recv(1) == b""
                reader.close()
            wait_retired(proc)
            stats = finish(f"{name}-persistent-pipeline", proc)
            assert stats["accepted"] == stats["completed"] == 1, stats

            proc, port = spawn(https=secure, keep_alive=(3, 500))
            with raw_peer(port, secure) as peer:
                reader = peer.makefile("rb", buffering=0)
                peer.sendall(b"GET /fragment HTTP/1.1\r\nHost: local")
                time.sleep(0.03)
                peer.sendall(b"host\r\n\r\n")
                _, first_body = read_http_response(reader)
                peer.sendall(b"GET /again HTTP/1.1\r\nHost: localhost\r\n"
                             b"Connection: close\r\n\r\n")
                close_headers, second_body = read_http_response(reader)
                assert first_body == second_body == expected
                assert close_headers.get(b"connection") == b"close"
                reader.close()
            wait_retired(proc)
            stats = finish(f"{name}-persistent-fragment", proc)
            assert stats["accepted"] == stats["completed"] == 1, stats

            proc, port = spawn(https=secure, keep_alive=(3, 100))
            with raw_peer(port, secure) as peer:
                reader = peer.makefile("rb", buffering=0)
                peer.sendall(b"GET /first HTTP/1.1\r\nHost: localhost\r\n\r\n")
                _, body = read_http_response(reader)
                assert body == expected
                peer.sendall(b"GET /slow HTTP/1.1\r\nHost: local")
                time.sleep(0.2)
                peer.sendall(b"host\r\nConnection: close\r\n\r\n")
                _, body = read_http_response(reader)
                assert body == expected
                reader.close()
            wait_retired(proc)
            stats = finish(f"{name}-persistent-active-request", proc)
            assert stats["accepted"] == stats["completed"] == 1, stats

            proc, port = spawn(https=secure, keep_alive=(3, 100))
            with raw_peer(port, secure) as peer:
                reader = peer.makefile("rb", buffering=0)
                peer.sendall(b"GET /idle HTTP/1.1\r\nHost: localhost\r\n\r\n")
                _, body = read_http_response(reader)
                assert body == expected
                time.sleep(0.2)
                try:
                    assert peer.recv(1) == b""
                except ssl.SSLError:
                    pass  # A timed-out TLS read can abort without close_notify.
                reader.close()
            stats = finish(f"{name}-persistent-idle-timeout", proc)
            assert stats["deadlines"] >= 1, stats

        # The streaming handler receives a large body incrementally, and the
        # response is sent in bounded chunks. Reuse the same connection after
        # the first stream to verify that framing is fully retired.
        upload = b"A" * 200000
        digest = 14695981039346656037
        for octet in upload:
            digest = ((digest ^ octet) * 1099511628211) & ((1 << 64) - 1)
        for name, secure in (("http", False), ("https", True)):
            proc, port = spawn(https=secure, deadline=5000,
                               keep_alive=(2, 1000), stream=True)
            with raw_peer(port, secure) as peer:
                reader = peer.makefile("rb", buffering=0)
                peer.sendall(b"POST /fixed HTTP/1.1\r\nHost: localhost\r\n"
                             b"Content-Length: 200000\r\n\r\n")
                for offset in range(0, len(upload), 4096):
                    peer.sendall(upload[offset:offset + 4096])
                headers, body = read_http_response(reader)
                assert body == b"B" * 200000
                assert headers[b"x-received-bytes"] == b"200000"
                assert headers[b"x-body-fnv"] == str(digest).encode()
                assert headers.get(b"connection") != b"close"
                peer.sendall(b"POST /chunked HTTP/1.1\r\nHost: localhost\r\n"
                             b"Transfer-Encoding: chunked\r\n\r\n")
                for offset in range(0, len(upload), 4096):
                    chunk = upload[offset:offset + 4096]
                    peer.sendall(f"{len(chunk):x}\r\n".encode() + chunk + b"\r\n")
                peer.sendall(b"0\r\n\r\n")
                headers, body = read_http_response(reader)
                assert body == b"B" * 200000
                assert headers[b"transfer-encoding"] == b"chunked"
                assert headers[b"x-received-bytes"] == b"200000"
                assert headers[b"x-body-fnv"] == str(digest).encode()
                assert headers[b"connection"] == b"close"
                reader.close()
            wait_retired(proc)
            stats = finish(f"{name}-stream-reuse", proc)
            assert stats["accepted"] == stats["completed"] == 1, stats

            proc, port = spawn(https=secure, deadline=5000, stream=True)
            with raw_peer(port, secure) as peer:
                peer.sendall(b"POST /fixed HTTP/1.1\r\nHost: localhost\r\n"
                             b"Content-Length: 67108865\r\n\r\n")
                try:
                    peer.recv(1)
                except (ConnectionResetError, ssl.SSLError):
                    pass
            with raw_peer(port, secure) as peer:
                peer.sendall(b"POST /fixed HTTP/1.1\r\nHost: localhost\r\n"
                             b"Content-Length: 200000\r\n\r\n" + upload[:1000])
            with raw_peer(port, secure) as peer:
                reader = peer.makefile("rb", buffering=0)
                peer.sendall(b"GET /fixed HTTP/1.1\r\nHost: localhost\r\n"
                             b"Connection: close\r\n\r\n")
                headers, body = read_http_response(reader)
                assert body == b"B" * 200000
                assert headers[b"x-received-bytes"] == b"0"
                reader.close()
            stats = finish(f"{name}-stream-failure-isolation", proc,
                           grace_ms=200)
            assert stats["failed"] >= 2 and stats["completed"] >= 1, stats

            proc, port = spawn(https=secure, deadline=5000,
                               workers=2, stream=True)
            baseline = resource_sample(proc)
            slow = raw_peer(port, secure)
            slow.sendall(b"GET /large-stream HTTP/1.1\r\nHost: localhost\r\n\r\n")
            time.sleep(0.1)
            loaded = resource_sample(proc)
            assert loaded["threads"] <= baseline["threads"] + 1, (baseline, loaded)
            with raw_peer(port, secure) as healthy:
                reader = healthy.makefile("rb", buffering=0)
                healthy.sendall(b"GET /fixed HTTP/1.1\r\nHost: localhost\r\n"
                                b"Connection: close\r\n\r\n")
                _, body = read_http_response(reader)
                assert body == b"B" * 200000
                reader.close()
            slow.close()
            stats = finish(f"{name}-slow-stream-isolation", proc,
                           grace_ms=200)
            assert stats["completed"] >= 1 and stats["peak_active"] >= 2, stats

            proc, port = spawn(https=secure, deadline=800,
                               max_active=1, stream=True)
            slow = raw_peer(port, secure)
            slow.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1024)
            slow.sendall(b"GET /large-stream HTTP/1.1\r\n"
                         b"Host: localhost\r\n\r\n")
            timeout = time.monotonic() + 3
            while current(proc)["deadlines"] == 0:
                assert time.monotonic() < timeout, "stalled stream exceeded deadline"
                time.sleep(0.02)
            slow.close()
            with raw_peer(port, secure) as healthy:
                reader = healthy.makefile("rb", buffering=0)
                healthy.sendall(b"GET /fixed HTTP/1.1\r\nHost: localhost\r\n"
                                b"Connection: close\r\n\r\n")
                _, body = read_http_response(reader)
                assert body == b"B" * 200000
                reader.close()
            stats = finish(f"{name}-stream-deadline-recovery", proc,
                           grace_ms=200)
            assert stats["deadlines"] >= 1 and stats["completed"] >= 1, stats

            proc, port = spawn(https=secure, deadline=3000, stream=True)
            malformed = [
                b"POST /fixed HTTP/1.1\r\nHost: localhost\r\n"
                b"Content-Length: 0\r\nTransfer-Encoding: chunked\r\n\r\n"
                b"0\r\n\r\nGET /fixed HTTP/1.1\r\nHost: localhost\r\n\r\n",
                b"POST /fixed HTTP/1.1\r\nHost: localhost\r\n"
                b"Content-Length: 1\r\nContent-Length: 2\r\n\r\nAA",
                b"GET /fixed HTTP/1.1\r\nHost: localhost\r\n"
                b"Bad Header: x\r\n\r\n",
                b"POST /fixed HTTP/1.1\r\nHost: localhost\r\n"
                b"Transfer-Encoding: chunked\r\n\r\n1\r\nA\n0\r\n\r\n",
                b"GET /fixed HTTP/1.0\r\nHost: localhost\r\n\r\n",
                b"POST /fixed HTTP/1.1\r\nHost: localhost\r\n"
                b"Expect: 100-continue\r\nContent-Length: 200000\r\n\r\n",
            ]
            for payload in malformed:
                with raw_peer(port, secure) as peer:
                    peer.sendall(payload)
                    try:
                        assert not peer.recv(1), "malformed request received a response"
                    except (ConnectionResetError, ssl.SSLError):
                        pass
            with raw_peer(port, secure) as healthy:
                reader = healthy.makefile("rb", buffering=0)
                healthy.sendall(b"GET /fixed HTTP/1.1\r\nHost: localhost\r\n"
                                b"Connection: close\r\n\r\n")
                _, body = read_http_response(reader)
                assert body == b"B" * 200000
                reader.close()
            stats = finish(f"{name}-stream-malformed-framing", proc,
                           grace_ms=200)
            assert stats["failed"] >= len(malformed) and stats["completed"] >= 1, stats

            proc, port = spawn(https=secure, max_active=2, workers=1,
                               pending=0, deadline=1500, stream=True)
            slow = raw_peer(port, secure)
            slow.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1024)
            slow.sendall(b"GET /large-stream HTTP/1.1\r\n"
                         b"Host: localhost\r\n\r\n")
            timeout = time.monotonic() + 2
            while current(proc)["running_handlers"] == 0:
                assert time.monotonic() < timeout, "stream handler did not start"
                time.sleep(0.01)
            with raw_peer(port, secure) as rejected:
                rejected.sendall(b"GET /fixed HTTP/1.1\r\n"
                                 b"Host: localhost\r\n\r\n")
                try:
                    rejected.recv(1)
                except (ConnectionResetError, ssl.SSLError):
                    pass
            slow.close()
            timeout = time.monotonic() + 2
            while current(proc)["active"]:
                assert time.monotonic() < timeout, "stream capacity did not recover"
                time.sleep(0.02)
            with raw_peer(port, secure) as healthy:
                reader = healthy.makefile("rb", buffering=0)
                healthy.sendall(b"GET /fixed HTTP/1.1\r\nHost: localhost\r\n"
                                b"Connection: close\r\n\r\n")
                _, body = read_http_response(reader)
                assert body == b"B" * 200000
                reader.close()
            stats = finish(f"{name}-stream-handler-saturation", proc,
                           grace_ms=200)
            assert stats["handler_rejections"] >= 1 and stats["completed"] >= 1, stats

            proc, port = spawn(https=secure, deadline=5000, stream=True)
            slow = raw_peer(port, secure)
            slow.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1024)
            slow.sendall(b"GET /large-stream HTTP/1.1\r\n"
                         b"Host: localhost\r\n\r\n")
            timeout = time.monotonic() + 2
            while current(proc)["running_handlers"] == 0:
                assert time.monotonic() < timeout, "stream handler did not start"
                time.sleep(0.01)
            stats = finish(f"{name}-stream-grace-expiration", proc,
                           grace_ms=50)
            slow.close()
            assert stats["cancelled"] >= 1 and stats["completed"] == 0, stats
    finally:
        for proc in live:
            if proc.poll() is None:
                os.killpg(proc.pid, signal.SIGKILL)
                proc.wait(timeout=3)
            records.append(dict(case="unretired-process", status=proc.returncode,
                                stdout=proc.stdout.read(), stderr=proc.stderr.read()))
        (work / "observations.json").write_text(json.dumps(records, indent=2))
    print(f"Rix concurrent integration passed: {len(records)} observations; {work}")


if __name__ == "__main__":
    main()
