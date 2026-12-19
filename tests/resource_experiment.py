#!/usr/bin/env python3
"""File: tests/resource_experiment.py

Run repeatable Linux Release resource observations for Rix.

This test exercises bounded HTTP and HTTPS servers under stalled connections,
sequential requests, slow handlers, and oversized messages. It records process
resource samples, latency measurements, and server counters in a JSON report.

The recorded observations are not process memory limits or universal resource
guarantees. The test requires Linux /proc, Vix, OpenSSL, and the Rix examples.
"""

import json
import os
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import select
import socket
import ssl
import statistics
import subprocess
import tempfile
import time


ROOT = Path(__file__).resolve().parents[1]


def server_pid(parent):
    pending = [parent.pid]

    while pending:
        pid = pending.pop()

        try:
            pending += [
                int(value)
                for value in Path(f"/proc/{pid}/task/{pid}/children").read_text().split()
            ]

            if Path(f"/proc/{pid}/exe").resolve().name in (
                "http_multi_example",
                "https_multi_example",
            ):
                return pid
        except (FileNotFoundError, ProcessLookupError):
            pass

    raise AssertionError("Rix child process not found")


def sample(pid):
    status = Path(f"/proc/{pid}/status").read_text()
    stat = Path(f"/proc/{pid}/stat").read_text().split()
    value = lambda name: int(re.search(rf"^{name}:\s+(\d+)", status, re.M).group(1))

    return dict(
        rss_kib=value("VmRSS"),
        peak_rss_kib=value("VmHWM"),
        threads=value("Threads"),
        descriptors=len(list(Path(f"/proc/{pid}/fd").iterdir())),
        cpu_ticks=int(stat[13]) + int(stat[14]),
    )


def current(proc):
    proc.stdin.write("stats\n")
    proc.stdin.flush()

    assert select.select([proc.stdout], [], [], 2)[0]

    line = proc.stdout.readline().strip()
    match = re.fullmatch(
        r"CURRENT active=(\d+) handshakes=(\d+) pending_handlers=(\d+) "
        r"running_handlers=(\d+) reserved=(\d+) peak_reserved=(\d+) "
        r"resource_rejections=(\d+) deadlines=(\d+)",
        line,
    )

    assert match, line

    return dict(
        zip(
            (
                "active",
                "handshakes",
                "pending_handlers",
                "running_handlers",
                "reserved",
                "peak_reserved",
                "resource_rejections",
                "deadlines",
            ),
            map(int, match.groups()),
        )
    )


def exchange(port, secure, context, path="/health", body=b""):
    start = time.monotonic_ns()
    peer = socket.create_connection(("127.0.0.1", port), timeout=2)

    if secure:
        peer = context.wrap_socket(peer, server_hostname="localhost")

    peer.settimeout(3)
    request = (
        f"POST {path} HTTP/1.1\r\nHost: localhost\r\n"
        f"Content-Length: {len(body)}\r\nConnection: close\r\n\r\n"
    ).encode() + body

    try:
        peer.sendall(request)
        chunks = []

        while True:
            chunk = peer.recv(65536)

            if not chunk:
                break

            chunks.append(chunk)

        payload = b"".join(chunks)
    finally:
        peer.close()

    return ((time.monotonic_ns() - start) / 1e6, payload)


def main():
    output = Path(
        os.environ.get("RIX_RESOURCE_OUTPUT", "/tmp/rix-resource-observations.json")
    )
    env = dict(os.environ, NO_COLOR="1")

    with tempfile.TemporaryDirectory(prefix="rix-resource-") as temporary:
        cert, key = Path(temporary) / "cert.pem", Path(temporary) / "key.pem"

        subprocess.run(
            [
                "openssl",
                "req",
                "-x509",
                "-newkey",
                "rsa:2048",
                "-nodes",
                "-days",
                "1",
                "-subj",
                "/CN=localhost",
                "-addext",
                "subjectAltName=DNS:localhost",
                "-keyout",
                str(key),
                "-out",
                str(cert),
            ],
            check=True,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )

        context = ssl.create_default_context(cafile=str(cert))
        observations = []

        for secure in (False, True):
            target = "https_multi_example" if secure else "http_multi_example"

            for repetition in range(3):
                values = ["0", "2", "2", "2", "2500", "3000"]

                if secure:
                    values += [str(cert), str(key)]

                proc = subprocess.Popen(
                    ["vix", "run", target, "-r", "--", *values],
                    cwd=ROOT,
                    env=env,
                    stdin=subprocess.PIPE,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE,
                    text=True,
                    start_new_session=True,
                )

                sockets = []

                try:
                    started = time.monotonic()
                    assert select.select([proc.stdout], [], [], 15)[0]

                    ready = proc.stdout.readline().strip()
                    port = int(re.fullmatch(r"LISTENING (\d+)", ready).group(1))
                    pid = server_pid(proc)
                    idle = sample(pid)

                    for _ in range(2):
                        sockets.append(
                            socket.create_connection(("127.0.0.1", port), timeout=2)
                        )

                    for _ in range(30):
                        full = current(proc)

                        if full["active"] == 2:
                            break

                        time.sleep(0.03)

                    saturated = sample(pid)
                    assert full["active"] == 2 and full["reserved"] == 524288, full

                    for sock in sockets:
                        sock.close()

                    sockets.clear()
                    time.sleep(0.1)
                    assert current(proc)["active"] == 0

                    latencies = []

                    for index in range(20):
                        path = "/large-response" if index == 0 else "/health"
                        elapsed, payload = exchange(
                            port,
                            secure,
                            context,
                            path,
                            b"x" * 32768 if index == 1 else b"",
                        )
                        assert payload.startswith(b"HTTP/1.1 200"), payload[:100]
                        latencies.append(elapsed)

                    with ThreadPoolExecutor(max_workers=1) as pool:
                        slow = pool.submit(exchange, port, secure, context, "/slow")
                        time.sleep(0.08)
                        fast_ms, fast_payload = exchange(port, secure, context)
                        slow_ms, slow_payload = slow.result(timeout=4)

                        assert fast_payload.startswith(b"HTTP/1.1 200")
                        assert slow_payload.startswith(b"HTTP/1.1 200")
                        assert fast_ms < 250, fast_ms

                    try:
                        exchange(port, secure, context, "/oversize-response")
                    except (ConnectionResetError, BrokenPipeError):
                        pass

                    try:
                        peer = socket.create_connection(("127.0.0.1", port), timeout=2)

                        if secure:
                            peer = context.wrap_socket(peer, server_hostname="localhost")

                        peer.sendall(
                            b"POST /health HTTP/1.1\r\nHost: localhost\r\n"
                            b"Content-Length: 65537\r\n\r\n"
                        )
                        peer.close()
                    except (ConnectionResetError, BrokenPipeError):
                        pass

                    time.sleep(0.1)
                    recovered = current(proc)
                    after = sample(pid)
                    elapsed_seconds = time.monotonic() - started
                    cpu_ticks = after["cpu_ticks"] - idle["cpu_ticks"]

                    proc.stdin.write("stop\n")
                    proc.stdin.flush()

                    assert proc.wait(timeout=8) == 0, proc.stderr.read()
                    terminal = proc.stderr.read()
                    assert "STATS" in terminal, terminal

                    observations.append(
                        dict(
                            protocol="https" if secure else "http",
                            repetition=repetition,
                            idle=idle,
                            saturated=saturated,
                            full=full,
                            recovered=recovered,
                            after=after,
                            latency_ms_p50=statistics.median(latencies),
                            latency_ms_p95=sorted(latencies)[18],
                            slow_handler_ms=slow_ms,
                            unrelated_ms=fast_ms,
                            successful=22,
                            rejected_messages=2,
                            elapsed_seconds=elapsed_seconds,
                            elapsed_cpu_ticks=cpu_ticks,
                            cpu_percent_one_core=100 * cpu_ticks
                            / os.sysconf("SC_CLK_TCK")
                            / elapsed_seconds,
                        )
                    )
                finally:
                    for sock in sockets:
                        sock.close()

                    if proc.poll() is None:
                        proc.kill()
                        proc.wait(timeout=3)

        metadata = dict(
            vix=subprocess.check_output(["vix", "--version"], text=True).strip(),
            compiler=subprocess.check_output(
                ["g++", "--version"], text=True
            ).splitlines()[0],
            kernel=os.uname().release,
            curl=subprocess.check_output(
                ["curl", "--version"], text=True
            ).splitlines()[0],
            openssl=subprocess.check_output(["openssl", "version"], text=True).strip(),
            cpu_model=next(
                line.split(":", 1)[1].strip()
                for line in Path("/proc/cpuinfo").read_text().splitlines()
                if line.startswith("model name")
            ),
            cpu_count=os.cpu_count(),
            memory_kib=int(
                next(
                    line.split()[1]
                    for line in Path("/proc/meminfo").read_text().splitlines()
                    if line.startswith("MemTotal:")
                )
            ),
            config=dict(
                max_active=2,
                workers=2,
                pending_handlers=2,
                deadline_ms=2500,
                message_budget="default: 524288",
            ),
            workload=dict(
                repetitions=3,
                stalled_connections=2,
                sequential_requests=20,
                request_body_bytes=32768,
                response_body_bytes=32768,
                overlapped_slow_handler_ms=300,
                oversized_requests_per_run=1,
                oversized_responses_per_run=1,
            ),
            clock_ticks_per_second=os.sysconf("SC_CLK_TCK"),
        )

        output.write_text(
            json.dumps(dict(metadata=metadata, observations=observations), indent=2) + "\n"
        )
        print(f"Resource observations: {len(observations)} runs; {output}")


if __name__ == "__main__":
    main()
