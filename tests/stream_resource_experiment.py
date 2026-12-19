#!/usr/bin/env python3
"""Measure HTTP and HTTPS streaming resource behavior on Linux.

File: tests/stream_resource_experiment.py

Description:
    Run repeatable Release-mode streaming workloads against the Rix multi-server
    examples. Measure large uploads, fixed-size responses, persistent resource
    consumption, small-response latency, and slow-reader interference.

    Both HTTP and HTTPS are exercised three times. Each run records process
    samples and latency measurements, including transfer throughput and
    single-core-equivalent CPU usage, in a JSON observations report.

Execution:
    Launch the example through Vix, or use prebuilt HTTP/HTTPS binaries when
    both RIX_HTTP_BIN and RIX_HTTPS_BIN are supplied. Generate a temporary TLS
    certificate for HTTPS, collect Linux process measurements, and request a
    graceful server shutdown after each run.

Requirements:
    Linux, Vix (unless prebuilt binaries are supplied), OpenSSL, and the
    resource_experiment module from the Rix test suite.

Notes:
    These observations depend on the test host, operating system scheduling,
    network behavior, and server configuration. They are measurements, not
    guarantees of memory bounds or latency in every deployment.
"""

import hashlib
import json
import os
from pathlib import Path
import re
import select
import socket
import ssl
import statistics
import subprocess
import tempfile
import time

from resource_experiment import ROOT, current, sample, server_pid


def response(peer):
    reader = peer.makefile("rb", buffering=0)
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

    length = int(headers[b"content-length"])
    assert length <= 16 * 1024 * 1024

    digest = hashlib.sha256()
    remaining = length

    while remaining:
        data = reader.read(min(65536, remaining))
        assert data, "response ended before declared length"
        digest.update(data)
        remaining -= len(data)

    reader.close()
    return length, digest.hexdigest(), headers


def main():
    output = Path(
        os.environ.get(
            "RIX_STREAM_RESOURCE_OUTPUT",
            "/tmp/rix-stream-resource-observations.json"
        )
    )
    candidate = os.environ.get("RIX_HTTP_BIN") and os.environ.get("RIX_HTTPS_BIN")
    observations = []

    with tempfile.TemporaryDirectory(prefix="rix-stream-resource-") as directory:
        cert, key = Path(directory) / "cert.pem", Path(directory) / "key.pem"

        subprocess.run(
            [
                "openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
                "-days", "1", "-subj", "/CN=localhost",
                "-addext", "subjectAltName=DNS:localhost",
                "-keyout", str(key), "-out", str(cert)
            ],
            check=True,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL
        )

        context = ssl.create_default_context(cafile=str(cert))

        for secure in (False, True):
            target = "https_multi_example" if secure else "http_multi_example"

            for repetition in range(3):
                values = ["0", "4", "2", "2", "30000", "5000"]

                if secure:
                    values += [str(cert), str(key)]

                values.append("--stream")

                command = (
                    [os.environ["RIX_HTTPS_BIN" if secure else "RIX_HTTP_BIN"]]
                    if candidate
                    else ["vix", "run", target, "-r", "--"]
                )

                proc = subprocess.Popen(
                    [*command, *values],
                    cwd=ROOT,
                    stdin=subprocess.PIPE,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE,
                    text=True,
                    start_new_session=True
                )

                try:
                    assert select.select([proc.stdout], [], [], 20)[0]
                    line = proc.stdout.readline().strip()
                    port = int(re.fullmatch(r"LISTENING (\d+)", line).group(1))
                    pid = server_pid(proc)
                    idle = sample(pid)

                    def connect():
                        peer = socket.create_connection(
                            ("127.0.0.1", port), timeout=3
                        )
                        if secure:
                            peer = context.wrap_socket(
                                peer, server_hostname="localhost"
                            )
                        peer.settimeout(5)
                        return peer

                    start = time.monotonic()
                    peer = connect()
                    upload_bytes = 16 * 1024 * 1024
                    peer.sendall(
                        (
                            "POST /fixed HTTP/1.1\r\nHost: localhost\r\n"
                            f"Content-Length: {upload_bytes}\r\n"
                            "Connection: close\r\n\r\n"
                        ).encode()
                    )

                    block = b"A" * 16384

                    for _ in range(upload_bytes // len(block)):
                        peer.sendall(block)

                    size, digest, headers = response(peer)
                    peer.close()

                    assert size == 200000
                    assert digest == hashlib.sha256(b"B" * size).hexdigest()
                    assert headers[b"x-received-bytes"] == str(upload_bytes).encode()

                    large_ms = (time.monotonic() - start) * 1000
                    after_large = sample(pid)

                    latencies = []

                    for _ in range(20):
                        peer = connect()
                        started = time.monotonic()
                        peer.sendall(
                            b"GET /fixed HTTP/1.1\r\nHost: localhost\r\n"
                            b"Connection: close\r\n\r\n"
                        )
                        size, digest, _ = response(peer)
                        peer.close()

                        assert size == 200000
                        assert digest == hashlib.sha256(b"B" * size).hexdigest()

                        latencies.append((time.monotonic() - started) * 1000)

                    slow = connect()
                    slow.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1024)
                    slow.sendall(
                        b"GET /large-stream HTTP/1.1\r\n"
                        b"Host: localhost\r\n\r\n"
                    )
                    time.sleep(0.1)

                    saturated = sample(pid)
                    healthy = connect()
                    healthy_start = time.monotonic()
                    healthy.sendall(
                        b"GET /fixed HTTP/1.1\r\nHost: localhost\r\n"
                        b"Connection: close\r\n\r\n"
                    )
                    size, _, _ = response(healthy)
                    healthy.close()
                    unrelated_ms = (time.monotonic() - healthy_start) * 1000

                    assert size == 200000

                    slow.close()
                    time.sleep(0.1)

                    recovered = current(proc)
                    after = sample(pid)
                    elapsed_seconds = time.monotonic() - start
                    cpu_ticks = after["cpu_ticks"] - idle["cpu_ticks"]

                    proc.stdin.write("grace 200\n")
                    proc.stdin.flush()
                    assert proc.wait(timeout=9) == 0, proc.stderr.read()
                    terminal = proc.stderr.read()
                    assert "STATS" in terminal, terminal

                    observations.append(
                        dict(
                            protocol="https" if secure else "http",
                            repetition=repetition,
                            idle=idle,
                            after_large=after_large,
                            slow_reader=saturated,
                            after=after,
                            recovered=recovered,
                            upload_bytes=upload_bytes,
                            response_bytes=200000,
                            large_exchange_ms=large_ms,
                            upload_mib_per_second=(upload_bytes / (1024 * 1024))
                            / (large_ms / 1000),
                            small_latency_ms_p50=statistics.median(latencies),
                            small_latency_ms_p95=sorted(latencies)[18],
                            unrelated_ms=unrelated_ms,
                            elapsed_seconds=elapsed_seconds,
                            elapsed_cpu_ticks=cpu_ticks,
                            cpu_percent_one_core=100
                            * cpu_ticks
                            / os.sysconf("SC_CLK_TCK")
                            / elapsed_seconds,
                            completed_small=21
                        )
                    )
                finally:
                    if proc.poll() is None:
                        proc.kill()
                        proc.wait(timeout=3)

    version = os.environ.get("RIX_VIX_VERSION") or subprocess.check_output(
        ["vix", "--version"], text=True
    ).strip()

    metadata = dict(
        vix=version,
        candidate_binaries=bool(candidate),
        compiler=os.environ.get("RIX_COMPILER_VERSION")
        or subprocess.check_output(
            ["g++", "--version"], text=True
        ).splitlines()[0],
        kernel=os.uname().release,
        openssl=subprocess.check_output(
            ["openssl", "version"], text=True
        ).strip(),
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
            max_active=4,
            workers=2,
            pending_handlers=2,
            deadline_ms=30000,
            max_stream_request_bytes=64 * 1024 * 1024,
            max_stream_response_bytes=64 * 1024 * 1024,
            stream_chunk_bytes=16384
        ),
        repetitions=3
    )

    output.write_text(
        json.dumps(dict(metadata=metadata, observations=observations), indent=2)
        + "\n"
    )
    print(f"Streaming resource observations: {len(observations)} runs; {output}")


if __name__ == "__main__":
    main()
