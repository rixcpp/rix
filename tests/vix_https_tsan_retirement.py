#!/usr/bin/env python3
"""Vix-only HTTPS retirement and ThreadSanitizer boundary reproducer.

Runs a standalone HTTPS fixture against a sequence of valid and malformed
HTTP requests to exercise Vix TLS and HTTP session retirement on Linux.

The fixture may be compiled with ThreadSanitizer instrumentation or supplied
as a prebuilt binary. Each iteration starts a fresh process, connects using a
locally generated TLS certificate, and checks its exit status and diagnostics.

On failure, the script preserves the fixture's standard error in the selected
artifacts directory. A run without reports is evidence only for the exercised
iterations; it does not prove that the implementation is free of data races.
"""

import argparse
import os
from pathlib import Path
import re
import select
import socket
import ssl
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--iterations", type=int, default=30)
    parser.add_argument("--artifacts", type=Path)
    parser.add_argument(
        "--binary",
        type=Path,
        help="prebuilt fixture linked against a TSan-instrumented Vix SDK",
    )
    args = parser.parse_args()

    root = Path(__file__).resolve().parents[1]
    output = args.artifacts or Path(tempfile.mkdtemp(prefix="rix-vix-tsan-"))
    output.mkdir(parents=True, exist_ok=True)

    if args.binary:
        binary = args.binary.resolve(strict=True)
        (output / "build.txt").write_text(f"Prebuilt fixture: {binary}\n")
    else:
        binary = output / "vix-https-tsan-retirement"
        source = root / "tests" / "vix_https_tsan_retirement.cpp"

        build = subprocess.run(
            [
                "vix",
                "build",
                str(source),
                "-r",
                "-c=-fsanitize=thread",
                "-l=-fsanitize=thread",
                "-o",
                str(binary),
            ],
            cwd=root,
            text=True,
            capture_output=True,
            timeout=90,
        )

        (output / "build.txt").write_text(build.stdout + build.stderr)
        assert build.returncode == 0, build.stderr

    cert, key = output / "cert.pem", output / "key.pem"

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
        timeout=20,
    )

    context = ssl.create_default_context(cafile=str(cert))
    requests = [
        b"GET / HTTP/1.1\r\nHost: localhost\r\n\r\n",
        b"GET / HTTP/1.1\r\nX-Large: " + b"x" * 32769 + b"\r\n\r\n",
        b"GET / HTTP/1.1\r\n" + b"X-Field: 1\r\n" * 101 + b"\r\n",
    ] * 2

    env = dict(os.environ, TSAN_OPTIONS="halt_on_error=1")

    for index in range(args.iterations):
        process = subprocess.Popen(
            [str(binary), str(cert), str(key)],
            cwd=root,
            env=env,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )

        failure = None

        try:
            if not select.select([process.stdout], [], [], 10)[0]:
                raise RuntimeError("Vix fixture did not report its port")

            ready = process.stdout.readline().strip()
            match = re.fullmatch(r"LISTENING (\d+)", ready)

            if not match:
                raise RuntimeError(f"unexpected readiness: {ready!r}")

            port = int(match.group(1))

            for request in requests:
                peer = context.wrap_socket(
                    socket.create_connection(("127.0.0.1", port), timeout=2),
                    server_hostname="localhost",
                )
                peer.settimeout(3)

                try:
                    peer.sendall(request)

                    try:
                        while peer.recv(65536):
                            pass
                    except OSError:
                        pass  # Malformed exchanges can retire without a response.
                finally:
                    peer.close()

            process.wait(timeout=10)
        except Exception as error:
            failure = error
        finally:
            if process.poll() is None:
                process.kill()
                process.wait(timeout=3)

            stderr = process.stderr.read()

        if process.returncode != 0 or "WARNING: ThreadSanitizer" in stderr or failure:
            report = output / f"iteration-{index}-stderr.txt"
            report.write_text(stderr)
            print(f"Iteration {index}: status {process.returncode}; report {report}")

            if failure:
                print(f"Client observation: {failure}")

            return 1

    print(f"No TSan report in {args.iterations} iterations; artifacts {output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
