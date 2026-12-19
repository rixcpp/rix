#!/usr/bin/env python3
"""File: tests/integration.py

Run bounded HTTP and HTTPS integration checks against installed Vix on Linux.

This script builds the standalone Rix HTTP and HTTPS examples, generates a
short-lived TLS certificate, and exercises their server lifecycle with external
curl clients. It verifies successful requests, port conflicts, client
termination, TLS certificate configuration, peer identity checks, and rejection
of untrusted certificates.

The checks use Release builds and record process exit codes, standard output,
and standard error in an observations.json file. Temporary artifacts can be
placed in a caller-selected directory with --artifacts. The Vix executable
can be selected with --vix.

This is a bounded integration test, not a comprehensive security audit or a
proof of platform-wide reliability. It requires Linux, Vix, OpenSSL, and curl.
"""

import argparse
import json
import os
from pathlib import Path
import re
import select
import signal
import socket
import subprocess
import tempfile
import time


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--vix", default="vix")
    parser.add_argument("--artifacts", type=Path)
    args = parser.parse_args()

    root = Path(__file__).resolve().parents[1]
    work = args.artifacts or Path(tempfile.mkdtemp(prefix="rix-server-integration-"))
    work.mkdir(parents=True, exist_ok=True)

    env = dict(os.environ, NO_COLOR="1")
    env.pop("VIX_NATIVE_ENGINE_PLANNER", None)

    records = []
    live = []

    def command(name, argv, expected=0, timeout=30):
        result = subprocess.run(
            argv,
            cwd=root,
            env=env,
            text=True,
            capture_output=True,
            timeout=timeout
        )
        records.append(
            dict(
                case=name,
                status=result.returncode,
                stdout=result.stdout,
                stderr=result.stderr
            )
        )
        assert result.returncode == expected, (name, result.stdout, result.stderr)
        return result

    command("build-http", [args.vix, "build", "http_example", "-r"], timeout=90)
    command("build-https", [args.vix, "build", "https_example", "-r"], timeout=90)

    cert = work / "server.pem"
    key = work / "server-key.pem"

    command(
        "fixture-certificate",
        [
            "openssl", "req", "-x509", "-newkey", "rsa:2048",
            "-nodes", "-days", "1", "-subj", "/CN=localhost",
            "-addext", "subjectAltName=DNS:localhost", "-keyout", str(key),
            "-out", str(cert)
        ]
    )

    def spawn(target, *values):
        proc = subprocess.Popen(
            [args.vix, "run", target, "-r", "--", *map(str, values)],
            cwd=root,
            env=env,
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            start_new_session=True
        )
        live.append(proc)

        ready, _, _ = select.select([proc.stdout], [], [], 20)

        if not ready:
            os.killpg(proc.pid, signal.SIGKILL)
            raise AssertionError(f"{target} did not report readiness")

        line = proc.stdout.readline().strip()
        match = re.fullmatch(r"LISTENING ([0-9]+)", line)

        if not match:
            stderr = proc.stderr.read() if proc.poll() is not None else ""
            os.killpg(proc.pid, signal.SIGKILL)
            raise AssertionError((target, line, stderr))

        return proc, int(match.group(1))

    def finish(name, proc, expected):
        try:
            status = proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            os.killpg(proc.pid, signal.SIGKILL)
            proc.wait(timeout=3)
            raise AssertionError(f"{name} did not retire")

        stdout = proc.stdout.read()
        stderr = proc.stderr.read()

        records.append(
            dict(
                case=name,
                status=status,
                stdout=stdout,
                stderr=stderr
            )
        )
        live.remove(proc)
        assert status == expected, (name, status, stdout, stderr)

    def curl(name, url, *extra, expected=0):
        return command(
            name,
            [
                "curl", "--silent", "--show-error", "--noproxy", "*",
                "--connect-timeout", "2", "--max-time", "5", *extra, url
            ],
            expected=expected,
            timeout=8
        )

    try:
        for index in range(3):
            server, port = spawn("http_example", 0)
            result = curl(f"http-{index}", f"http://127.0.0.1:{port}/health")
            assert result.stdout == "RIX_OK"
            finish(f"http-retired-{index}", server, 0)

        server, port = spawn("http_example", 0)
        command(
            "occupied-port",
            [args.vix, "run", "http_example", "-r", "--", str(port)],
            expected=2
        )
        assert curl("occupied-original", f"http://127.0.0.1:{port}/health").stdout == "RIX_OK"
        finish("occupied-original-retired", server, 0)

        server, port = spawn("http_example", 0)
        with socket.create_connection(("127.0.0.1", port), timeout=2):
            pass
        finish("client-disconnect", server, 1)

        rebound, _ = spawn("http_example", port)
        assert curl(
            "rebound-after-disconnect", f"http://127.0.0.1:{port}/health"
        ).stdout == "RIX_OK"
        finish("rebound-retired", rebound, 0)

        command(
            "invalid-https-certificate",
            [
                args.vix, "run", "https_example", "-r", "--", "0",
                str(work / "missing.pem"), str(key)
            ],
            expected=2
        )

        for index in range(2):
            server, port = spawn("https_example", 0, cert, key)
            result = curl(
                f"https-{index}",
                f"https://localhost:{port}/health",
                "--cacert", str(cert),
                "--resolve", f"localhost:{port}:127.0.0.1"
            )
            assert result.stdout == "RIX_SECURE_OK"
            finish(f"https-retired-{index}", server, 0)

        server, port = spawn("https_example", 0, cert, key)
        wrong = curl(
            "https-wrong-peer",
            f"https://127.0.0.1:{port}/health",
            "--cacert", str(cert),
            expected=51
        )
        assert "certificate" in wrong.stderr.lower()
        finish("https-wrong-peer-retired", server, 1)

        server, port = spawn("https_example", 0, cert, key)
        untrusted = curl(
            "https-untrusted",
            f"https://localhost:{port}/health",
            "--resolve", f"localhost:{port}:127.0.0.1",
            expected=60
        )
        assert "certificate" in untrusted.stderr.lower()
        finish("https-untrusted-retired", server, 1)
    finally:
        for proc in live:
            if proc.poll() is None:
                os.killpg(proc.pid, signal.SIGKILL)
                proc.wait(timeout=3)

        (work / "observations.json").write_text(json.dumps(records, indent=2))

    print(f"Rix HTTP/HTTPS integration passed: {len(records)} observations; {work}")


if __name__ == "__main__":
    main()
