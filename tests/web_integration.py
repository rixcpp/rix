#!/usr/bin/env python3
"""Rix application integration tests using external HTTP and HTTPS clients.

File: tests/web_integration.py

Description:
    Build and launch the Rix web-contract test application, then exercise its
    HTTP and HTTPS interfaces from independent Python clients.

    The checks cover routing, persistent connections, middleware, CORS, cookies,
    custom errors, validation, file transfers, multipart uploads, and SSE.
    They also exercise interrupted transfers, resource limits, connection
    shutdown, and response completion callbacks.

Execution:
    The script starts the application with Vix, creates temporary test assets,
    verifies response status and content, and cleans up the child process and
    temporary files after execution.

    Optional flags select development builds, TLS, custom error handlers, and
    the scope of CORS middleware.

Notes:
    The tests require Vix and, for HTTPS mode, OpenSSL in the execution
    environment. A successful run checks the selected integration scenarios;
    it does not constitute a complete security or concurrency audit.
"""

import argparse
import http.client
import json
import hashlib
import os
from pathlib import Path
import re
import select
import ssl
import socket
import subprocess
import tempfile
import time


ROOT = Path(__file__).resolve().parents[1]
PARSER = argparse.ArgumentParser()
PARSER.add_argument("--development", action="store_true")
PARSER.add_argument("--https", action="store_true")
PARSER.add_argument("--custom-errors", action="store_true")
PARSER.add_argument("--cors", choices=("global", "group"))
ARGS = PARSER.parse_args()
MODE = [] if ARGS.development else ["-r"]
subprocess.run(
    ["vix", "build", "web_contract", *MODE],
    cwd=ROOT,
    check=True,
    timeout=90,
    capture_output=True,
    text=True
)

WORK = tempfile.TemporaryDirectory(prefix="rix-web-contract-")
extra = []
if ARGS.https:
    cert, key = Path(WORK.name) / "cert.pem", Path(WORK.name) / "key.pem"
    subprocess.run(
        [
            "openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
            "-days", "1", "-subj", "/CN=localhost",
            "-addext", "subjectAltName=DNS:localhost",
            "-keyout", str(key), "-out", str(cert)
        ],
        check=True,
        timeout=15,
        capture_output=True
    )
    extra = [str(cert), str(key)]

artifact, partial = Path(WORK.name) / "artifact.bin", Path(WORK.name) / "partial.bin"

env = dict(
    os.environ,
    RIX_TEST_ARTIFACT=str(artifact),
    RIX_TEST_PARTIAL=str(partial),
    RIX_TEST_MULTIPART_DIR=WORK.name
)
if ARGS.custom_errors:
    env["RIX_TEST_CUSTOM_ERRORS"] = "1"
if ARGS.cors:
    env["RIX_TEST_CORS"] = ARGS.cors

process = subprocess.Popen(
    ["vix", "run", "web_contract", *MODE, "--", *extra],
    cwd=ROOT,
    stdin=subprocess.PIPE,
    stdout=subprocess.PIPE,
    stderr=subprocess.PIPE,
    text=True,
    env=env
)

checks = 0
try:
    assert select.select([process.stdout], [], [], 90 if ARGS.development else 20)[0]
    ready = process.stdout.readline().strip()
    port = int(re.fullmatch(r"LISTENING (\d+)", ready).group(1))
    if ARGS.https:
        context = ssl.create_default_context(cafile=str(cert))
        connection = http.client.HTTPSConnection(
            "localhost", port, timeout=4, context=context
        )
    else:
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
        elif status == 400:
            error = json.loads(data)
            assert error["error"] == "validation_failed" and error["field"] and error["message"]
        checks += 1
        return response

    check("GET", "/", 200, "Hello from Rix!")
    first_socket = connection.sock
    response = check("GET", "/health", 200, {"status": "ok"})
    assert response.getheader("Content-Type") == "application/json"
    head = check("HEAD", "/health", 200, "")
    assert int(head.getheader("Content-Length")) == len(b'{"status":"ok"}')
    head = check("HEAD", "/head-test", 200, "")
    assert head.getheader("Content-Length") == "8"
    check("GET", "/head-test", 200, "getbody")
    head = check("HEAD", "/large-head", 200, "")
    assert head.getheader("Content-Length") == "100000"
    check("PATCH", "/patch-test", 200, "patched")
    options = check("OPTIONS", "/health", 204, "")
    assert options.getheader("Allow") == "GET, HEAD, OPTIONS"
    check("OPTIONS", "/explicit-options", 200, "explicit")
    if ARGS.cors:
        cors_path = "/health" if ARGS.cors == "global" else "/api/ping"
        origin = "https://allowed.example"
        simple = check("GET", cors_path, 200,
                       {"status": "ok"} if ARGS.cors == "global" else "pong",
                       headers={"Origin": origin})
        assert simple.getheader("Access-Control-Allow-Origin") == origin
        assert simple.getheader("Access-Control-Allow-Credentials") == "true"
        assert simple.getheader("Access-Control-Expose-Headers") == "X-Visible"
        assert "Origin" in simple.getheader("Vary")
        denied_simple = check("GET", cors_path, 200,
                              {"status": "ok"} if ARGS.cors == "global" else "pong",
                              headers={"Origin": "https://denied.example"})
        assert denied_simple.getheader("Access-Control-Allow-Origin") is None
        preflight_headers = {"Origin": origin,
                             "Access-Control-Request-Method": "GET",
                             "Access-Control-Request-Headers": "X-Token"}
        preflight = check("OPTIONS", cors_path, 204, "", headers=preflight_headers)
        assert preflight.getheader("Access-Control-Allow-Origin") == origin
        assert preflight.getheader("Access-Control-Allow-Methods") == "GET, POST, PATCH"
        assert preflight.getheader("Access-Control-Allow-Headers") == "X-Token"
        assert preflight.getheader("Access-Control-Max-Age") == "600"
        assert preflight.getheader("Allow") == "GET, HEAD, OPTIONS"
        assert all(name in preflight.getheader("Vary") for name in
                   ("Origin", "Access-Control-Request-Method", "Access-Control-Request-Headers"))
        denied = check("OPTIONS", cors_path, 403, "CORS preflight denied",
                       headers={**preflight_headers, "Origin": "https://denied.example"})
        assert denied.getheader("Access-Control-Allow-Origin") is None
        check("OPTIONS", cors_path, 403, "CORS preflight denied",
              headers={**preflight_headers, "Access-Control-Request-Method": "POST"})
        check("OPTIONS", cors_path, 403, "CORS preflight denied",
              headers={**preflight_headers, "Access-Control-Request-Headers": "X-Other"})
        if ARGS.cors == "global":
            varied = check("GET", "/cors-vary", 200, "vary",
                           headers={"Origin": origin})
            assert varied.getheader("Vary") == "Accept-Encoding, Origin"
            explicit = check("OPTIONS", "/explicit-options", 200, "explicit",
                             headers=preflight_headers)
            assert explicit.getheader("Access-Control-Allow-Origin") == origin

    check("OPTIONS", "/not-a-route", 404,
          {"error": "custom_not_found"} if ARGS.custom_errors else "Not Found")
    assert connection.sock is first_socket, "HTTP/1.1 connection was not reused"
    assert response.getheader("X-Outer") == "done"
    assert response.getheader("X-Inner") == "done"
    if not ARGS.https:
        # A buffered reply must not stall its body behind the peer's delayed
        # ACK on a persistent connection. The former split head/body writes
        # took about 41 ms for every exchange on Linux loopback.
        started = time.monotonic()
        for _ in range(32):
            check("GET", "/", 200, "Hello from Rix!")
            assert connection.sock is first_socket
        assert time.monotonic() - started < 1.0, "persistent buffered replies stalled"

    check("GET", "/packages/static", 200, "static")
    check("GET", "/api/ping", 200, "pong")
    grouped = check("GET", "/api/projects/demo/item", 200,
                    {"project": "demo", "order": "parent,child,route"})
    assert grouped.getheader("X-Group-Parent") == "done"
    assert grouped.getheader("X-Group-Child") == "done"
    check("GET", "/api/projects/static/item", 200, "static project")
    check("GET", "/packages/example", 200, {"name": "example"})
    check("POST", "/packages", 201, {"message": "Package published"})
    check("POST", "/echo", 200, {"nested": {"count": 2}, "available": True},
          headers={"Content-Type": "application/json"},
          payload=json.dumps({"nested": {"count": 2}, "available": True}))
    check("POST", "/echo", 400, {"error": "invalid JSON"}, payload="{")
    check("GET", "/search?q=hello", 200, {"q": "hello", "header": "yes"},
          headers={"X-Test": "yes"})
    check("GET", "/cookies/read", 200, {"session": "good"},
          headers={"Cookie": "session=bad,comma; session=good; other=x"})
    check("GET", "/cookies/read", 200, {"session": None},
          headers={"Cookie": 'session="unterminated'})

    cookies = check("GET", "/cookies/set", 200, "cookies")
    set_cookies = cookies.msg.get_all("Set-Cookie")
    assert set_cookies is not None and len(set_cookies) == 3, set_cookies
    assert set_cookies[0].startswith("session=one; Path=/app; Domain=example.com")
    assert "; Secure; SameSite=None" in set_cookies[0]
    assert set_cookies[1].startswith("other=two; Path=/")
    assert set_cookies[2].startswith("session=; Path=/app; Domain=example.com")
    assert "; Max-Age=0" in set_cookies[2]
    assert "; Expires=Thu, 01 Jan 1970 00:00:00 GMT" in set_cookies[2]

    check("GET", "/empty", 204, "")
    check("GET", "/unchanged", 304, "")
    check("GET", "/discard", 204, "")
    check("GET", "/missing", 404,
          {"error": "custom_not_found"} if ARGS.custom_errors else "Not Found")
    if ARGS.custom_errors:
        check("GET", "/custom-handler-throws", 500, "Internal Server Error")
    rejected = check("POST", "/health", 405,
                     "Custom Method Not Allowed" if ARGS.custom_errors else "Method Not Allowed")
    assert rejected.getheader("Allow") == "GET, HEAD, OPTIONS"
    rejected = check("GET", "/patch-test", 405,
                     "Custom Method Not Allowed" if ARGS.custom_errors else "Method Not Allowed")
    assert rejected.getheader("Allow") == "PATCH, OPTIONS"
    check("GET", "/fail", 500,
          {"error": "custom_internal", "diagnostic_available": True}
          if ARGS.custom_errors else "Internal Server Error")

    invalid = socket.create_connection(("127.0.0.1", port), timeout=3)
    if ARGS.https:
        invalid = context.wrap_socket(invalid, server_hostname="localhost")
    invalid.settimeout(3)
    invalid.sendall(b"GET /invalid-response HTTP/1.1\r\nHost: localhost\r\n"
                    b"Connection: close\r\n\r\n")
    try:
        assert invalid.recv(4096) == b"", "invalid response was transmitted"
    except (ConnectionResetError, ssl.SSLError):
        pass
    invalid.close()

    check("GET", "/health", 200, {"status": "ok"})

    check("GET", "/protected", 401, {"error": "unauthorized"})
    authorized = check("GET", "/protected", 200, {"trace": "inner"},
                       headers={"Authorization": "Bearer test"})
    assert authorized.getheader("X-Authorized") == "yes"
    check("GET", "/once", 200, "1")
    check("POST", "/validate", 200, {"name": "example"},
          payload=json.dumps({"name": "example", "count": 2, "available": True}))
    check("POST", "/validate-throw", 200, {"name": "ok"}, payload='{"name":"ok"}')
    check("POST", "/validate-throw", 400,
          {"field": "name"} if ARGS.custom_errors else
          {"error": "validation_failed", "field": "name", "message": "field is required"},
          payload='{}')

    valid_advanced = {"user": {"name": "Ada", "age": 120},
                      "tags": ["a"], "score": 1.0, "active": True}
    check("POST", "/advanced/item?limit=1", 200,
          {"name": "Ada", "id": "item"}, payload=json.dumps(valid_advanced))
    check("POST", "/advanced/item?limit=10&tag=stable", 200,
          {"name": "Ada", "id": "item"}, payload=json.dumps(valid_advanced))

    def reject_advanced(body, field, path="/advanced/item?limit=1"):
        global checks
        connection.request("POST", path, body=body)
        result = connection.getresponse()
        data = json.loads(result.read())
        assert result.status == 400 and data["field"] == field, (path, result.status, data)
        if not ARGS.custom_errors:
            assert data["error"] == "validation_failed" and data["message"]
        checks += 1

    reject_advanced("{", "body")
    for changes, field in (
            ({"user": "wrong"}, "/user"),
            ({"user": {"age": 5}}, "/user/name"),
            ({"user": {"name": 4, "age": 5}}, "/user/name"),
            ({"user": {"name": "Eve", "age": 5}}, "/user/name"),
            ({"user": {"name": "Bob", "age": 5}}, "/user/name"),
            ({"tags": []}, "tags"),
            ({"tags": ["a", 2]}, "tags[1]"),
            ({"score": 1.1}, "score"),
            ({"score": "high"}, "score"),
            ({"user": {"name": "Ada", "age": 121}}, "/user/age"),
            ({"active": "yes"}, "active"),
            ({"note": 4}, "note")):
        invalid = dict(valid_advanced, **changes)
        reject_advanced(json.dumps(invalid), field)
    reject_advanced(json.dumps(valid_advanced), "query.limit", "/advanced/item?limit=0")
    reject_advanced(json.dumps(valid_advanced), "query.limit", "/advanced/item?limit=foo")
    reject_advanced(json.dumps(valid_advanced), "query.tag",
                    "/advanced/item?limit=1&tag=other")
    reject_advanced(json.dumps(valid_advanced), "param.id",
                    "/advanced/1234567890123?limit=1")
    for invalid in ("{", "{}", '{"name":7,"count":2,"available":true}',
                    '{"name":"x","count":101,"available":true}',
                    '{"name":"x","count":2,"available":"yes"}'):
        check("POST", "/validate", 400, payload=invalid)
    check("GET", "/validate/example?tag=stable", 200,
          {"name": "example", "tag": "stable"})
    check("GET", "/validate/bad.value?tag=stable", 400)
    check("GET", "/validate/example?tag=", 400)
    check("GET", "/health", 200, {"status": "ok"})
    check("POST", "/artifact", 401, {"error": "unauthorized"}, payload=b"denied")
    check("GET", "/artifact-missing", 404,
          {"error": "custom_not_found"} if ARGS.custom_errors else "Not Found")
    check("GET", "/completed-transfers", 200, {"count": 0})
    assert not artifact.exists()

    payload = bytes(range(256)) * 4096
    check("POST", "/artifact", 201, {"bytes": len(payload)},
          headers={"Authorization": "Bearer test",
                   "Content-Type": "application/octet-stream"}, payload=payload)
    assert artifact.exists() and artifact.stat().st_size == len(payload)
    head_file = check("HEAD", "/artifact", 200, "")
    assert int(head_file.getheader("Content-Length")) == len(payload)
    connection.request("GET", "/artifact")
    downloaded = connection.getresponse()
    contents = downloaded.read()
    assert downloaded.status == 200 and contents == payload
    assert downloaded.getheader("Content-Type") == "application/octet-stream"
    assert int(downloaded.getheader("Content-Length")) == len(payload)
    assert hashlib.sha256(contents).digest() == hashlib.sha256(payload).digest()
    checks += 1
    check("GET", "/completed-transfers", 200, {"count": 2})

    events = check("GET", "/sse", 200)
    assert events.getheader("Content-Type") == "text/event-stream; charset=utf-8"
    assert events.getheader("Cache-Control") == "no-cache"
    # check() has consumed the body; repeat to inspect exact framing content.
    connection.request("GET", "/sse")
    events = connection.getresponse()
    assert events.status == 200
    assert events.read() == (b": ready\n\nid: 7\nevent: update\nretry: 1500\n"
                             b"data: first\ndata: second\n\nid: 8\ndata: next\n\n")
    checks += 1
    event_head = check("HEAD", "/sse", 200, "")
    assert event_head.getheader("Content-Type") == "text/event-stream; charset=utf-8"

    if ARGS.https:
        disconnect = http.client.HTTPSConnection("localhost", port, timeout=4,
                                                  context=context)
    else:
        disconnect = http.client.HTTPConnection("127.0.0.1", port, timeout=4)
    disconnect.request("GET", "/sse-disconnect")
    stream = disconnect.getresponse()
    assert stream.status == 200 and stream.readline().startswith(b"id: 0")
    disconnect.close()
    checks += 1

    if ARGS.https:
        limited = http.client.HTTPSConnection("localhost", port, timeout=4,
                                              context=context)
    else:
        limited = http.client.HTTPConnection("127.0.0.1", port, timeout=4)
    limited.request("GET", "/sse-limit")
    limited_reply = limited.getresponse()
    assert limited_reply.status == 200
    try:
        limited_reply.read()
        assert False, "SSE stream exceeded its event limit without failing"
    except http.client.IncompleteRead as incomplete:
        assert incomplete.partial == b"data: first\n\n"
    limited.close()
    checks += 1

    slow = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    slow.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1024)
    slow.settimeout(4)
    slow.connect(("127.0.0.1", port))
    if ARGS.https:
        slow = context.wrap_socket(slow, server_hostname="localhost")
    slow.sendall(b"GET /sse-slow HTTP/1.1\r\nHost: localhost\r\n\r\n")
    time.sleep(0.15)
    slow.close()
    check("GET", "/health", 200, {"status": "ok"})
    checks += 1

    def multipart(parts, boundary="RixBoundary7"):
        result = bytearray()
        for name, value, filename in parts:
            result.extend(
                f"--{boundary}\r\nContent-Disposition: form-data; name=\"{name}\"".encode()
            )
            if filename is not None:
                result.extend(
                    f"; filename=\"{filename}\"\r\nContent-Type: application/octet-stream".encode()
                )
            result.extend(b"\r\n\r\n" + value + b"\r\n")
        result.extend(f"--{boundary}--\r\n".encode())
        return bytes(result)

    mixed = multipart([("tag", b"one", None), ("tag", b"two", None),
                       ("upload", b"binary\x00body", "a.bin"),
                       ("upload", b"second", "b.bin")])
    connection.request("POST", "/multipart", body=mixed,
                       headers={"Content-Type": "multipart/form-data; boundary=RixBoundary7"})
    reply = connection.getresponse()
    parsed = json.loads(reply.read())
    assert reply.status == 200 and parsed["fields"] == [
        {"name": "tag", "value": "one"}, {"name": "tag", "value": "two"}]
    assert [item["filename"] for item in parsed["files"]] == ["a.bin", "b.bin"]
    assert [Path(item["path"]).read_bytes() for item in parsed["files"]] == [
        b"binary\x00body", b"second"]
    checks += 1

    created = set(Path(WORK.name).glob("rix-upload-*"))
    for bad_body, expected in (
            (b"not multipart", 400),
            (multipart([("upload", b"bad", "../escape")]), 400),
            (multipart([("tag", b"x" * 257, None)]), 413),
            (multipart([("upload", b"x" * (1024 * 1024 + 1), "large")]), 413),
            (multipart([("upload", b"a", "one"), ("upload", b"b", "two"),
                        ("upload", b"c", "three")]), 413),
            (multipart([("upload", b"first", "one")])[:-8], 400)):
        check("POST", "/multipart", expected, {"error": "multipart_failed"},
              headers={"Content-Type": "multipart/form-data; boundary=RixBoundary7"},
              payload=bad_body)
        assert set(Path(WORK.name).glob("rix-upload-*")) == created
    check("POST", "/multipart-storage-fail", 500, {"error": "storage_failed"},
          headers={"Content-Type": "multipart/form-data; boundary=RixBoundary7"},
          payload=multipart([("upload", b"data", "safe.bin")]))
    assert set(Path(WORK.name).glob("rix-upload-*")) == created

    interrupted = socket.create_connection(("127.0.0.1", port), timeout=3)
    if ARGS.https:
        interrupted = context.wrap_socket(interrupted, server_hostname="localhost")
    interrupted.sendall(b"POST /partial HTTP/1.1\r\nHost: localhost\r\n"
                        b"Content-Length: 100000\r\n\r\nshort")
    interrupted.close()
    for _ in range(30):
        if not partial.exists():
            break
        time.sleep(0.05)
    assert not partial.exists(), "incomplete upload was retained"
    checks += 1
    interrupted = socket.create_connection(("127.0.0.1", port), timeout=3)
    if ARGS.https:
        interrupted = context.wrap_socket(interrupted, server_hostname="localhost")
    interrupted.sendall(b"POST /multipart HTTP/1.1\r\nHost: localhost\r\n"
                        b"Content-Type: multipart/form-data; boundary=RixBoundary7\r\n"
                        b"Content-Length: 100000\r\n\r\n"
                        b"--RixBoundary7\r\nContent-Disposition: form-data; "
                        b"name=\"upload\"; filename=\"safe.bin\"\r\n\r\npartial")
    for _ in range(40):
        if set(Path(WORK.name).glob("rix-upload-*")) != created:
            break
        time.sleep(0.025)
    assert set(Path(WORK.name).glob("rix-upload-*")) != created, "upload file was not created"
    interrupted.close()
    for _ in range(30):
        if set(Path(WORK.name).glob("rix-upload-*")) == created:
            break
        time.sleep(0.05)
    assert set(Path(WORK.name).glob("rix-upload-*")) == created
    checks += 1

    shutdown_stream = socket.create_connection(("127.0.0.1", port), timeout=4)
    if ARGS.https:
        shutdown_stream = context.wrap_socket(shutdown_stream, server_hostname="localhost")
    shutdown_stream.sendall(b"GET /sse-shutdown HTTP/1.1\r\nHost: localhost\r\n\r\n")
    initial = shutdown_stream.recv(4096)
    assert b"HTTP/1.1 200" in initial and b"text/event-stream" in initial
    checks += 1

    connection.close()
    process.stdin.write("\n")
    process.stdin.flush()
    process.stdin.close()
    assert process.wait(timeout=10) == 0, process.stderr.read()
    shutdown_stream.close()
    print(f"Rix application integration passed: {checks} exchanges")
finally:
    if process.poll() is None:
        process.kill()
        process.wait(timeout=3)
    WORK.cleanup()
