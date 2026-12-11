#!/usr/bin/env python3
"""Bounded external-client checks for Rix's essential web layer."""

import argparse
import http.client
import json
from pathlib import Path
import re
import select
import subprocess


ROOT = Path(__file__).resolve().parents[1]
PARSER = argparse.ArgumentParser()
PARSER.add_argument("--development", action="store_true")
ARGS = PARSER.parse_args()
MODE = [] if ARGS.development else ["-r"]
subprocess.run(["vix", "build", "web_contract", *MODE], cwd=ROOT, check=True,
               timeout=90, capture_output=True, text=True)
process = subprocess.Popen(["vix", "run", "web_contract", *MODE], cwd=ROOT,
                           stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, text=True)
checks = 0
try:
    assert select.select([process.stdout], [], [], 20)[0]
    ready = process.stdout.readline().strip()
    port = int(re.fullmatch(r"LISTENING (\d+)", ready).group(1))
    connection = http.client.HTTPConnection("127.0.0.1", port, timeout=4)

    def check(method, path, status, body=None, headers=None, payload=None):
        global checks
        connection.request(method, path, body=payload, headers=headers or {})
        response = connection.getresponse()
        data = response.read()
        assert response.status == status, (method, path, response.status, data)
        if body is not None:
            expected = json.loads(data) if isinstance(body, dict) else data.decode()
            assert expected == body, (path, expected, body)
        checks += 1
        return response

    check("GET", "/", 200, "Hello from Rix!")
    first_socket = connection.sock
    response = check("GET", "/health", 200, {"status": "ok"})
    assert response.getheader("Content-Type") == "application/json"
    assert connection.sock is first_socket, "HTTP/1.1 connection was not reused"
    check("GET", "/packages/static", 200, "static")
    check("GET", "/packages/example", 200, {"name": "example"})
    check("POST", "/packages", 201, {"message": "Package published"})
    check("POST", "/echo", 200, {"nested": {"count": 2}, "available": True},
          headers={"Content-Type": "application/json"},
          payload=json.dumps({"nested": {"count": 2}, "available": True}))
    check("POST", "/echo", 400, {"error": "invalid JSON"}, payload="{")
    check("GET", "/search?q=hello", 200, {"q": "hello", "header": "yes"},
          headers={"X-Test": "yes"})
    check("GET", "/missing", 404, "Not Found")
    check("POST", "/health", 405, "Method Not Allowed")
    check("GET", "/fail", 500, "Internal Server Error")
    check("GET", "/health", 200, {"status": "ok"})
    connection.close()
    process.stdin.write("\n")
    process.stdin.flush()
    process.stdin.close()
    assert process.wait(timeout=10) == 0, process.stderr.read()
    print(f"Rix essential web integration passed: {checks} exchanges")
finally:
    if process.poll() is None:
        process.kill()
        process.wait(timeout=3)
