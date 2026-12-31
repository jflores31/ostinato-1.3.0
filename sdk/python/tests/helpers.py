# SPDX-License-Identifier: GPL-3.0-or-later
"""The processes and servers of the tests, all on 127.0.0.1."""

import http.client
import json
import os
import queue
import socket
import subprocess
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

SDK = Path(__file__).resolve().parents[1]
REPO = SDK.parents[1]
# No skip without them: the test fails
CONTROLLER = os.environ["OSTINATO_CONTROLLER"]
FAKEDRONE = os.environ["OSTINATO_FAKEDRONE"]


def wait_until(condition, seconds=20):
    """What condition() gives, once it is true."""
    deadline = time.monotonic() + seconds
    while True:
        value = condition()
        if value:
            return value
        if time.monotonic() > deadline:
            raise AssertionError(f"not reached in {seconds} s")
        time.sleep(0.05)


def _lines(stream):
    """The lines of a pipe in a queue; it is drained to its end."""
    lines = queue.Queue()

    def read():
        with stream:
            for line in stream:
                lines.put(line)
        lines.put("")

    threading.Thread(target=read, daemon=True).start()
    return lines


def start_drone(add_cleanup, *options):
    """A fakedronetool; its address."""
    process = subprocess.Popen(
        [FAKEDRONE, *options], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL, text=True)

    def stop():
        process.stdin.close()
        try:
            process.wait(10)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(10)

    add_cleanup(stop)
    address = _lines(process.stdout).get(timeout=15).strip()
    if not address:
        raise AssertionError("fakedronetool did not start")
    return address


class Controller:
    """An ostinato-controller with its own folder, port and keys."""

    def __init__(self, add_cleanup, tls=False):
        folder = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        add_cleanup(folder.cleanup)
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            self.port = probe.getsockname()[1]
        self.folder = Path(folder.name)
        self.ini = self.folder / "controller.ini"
        certificate = ""
        if tls:
            certificate = "TlsCertificate={}\n".format(
                (REPO / "tests" / "tls" / "test-rsa.p12").as_posix())
        self.ini.write_text(
            f"[Server]\nPort={self.port}\n{certificate}"
            "[Storage]\nFolder=data\n")
        self.ini.chmod(0o600)
        self.url = f"{'https' if tls else 'http'}://127.0.0.1:{self.port}"
        self.keys = {
            name: self._create_key(role)
            for name, role in (("admin", "admin"), ("operator", "operator"),
                               ("other", "operator"), ("viewer", "viewer"))}

        process = subprocess.Popen(
            [CONTROLLER, "serve", "--config", str(self.ini)],
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True,
            errors="replace")

        def stop():
            process.kill()
            process.wait(10)

        add_cleanup(stop)
        lines = _lines(process.stderr)
        said = []
        while not said or "listening on" not in said[-1]:
            said.append(lines.get(timeout=15))
            if not said[-1]:
                raise AssertionError("the Controller ended: " + "".join(said))

    def _create_key(self, role):
        done = subprocess.run(
            [CONTROLLER, "key", "create", "--role", role, "--label", role,
             "--config", str(self.ini)],
            capture_output=True, check=True, timeout=30)
        return json.loads(done.stdout)["key"]


def serve(add_cleanup, answer):
    """A server of the test. answer(handler, body) writes what it answers, or
    nothing to cut the connection. Returns its URL and the requests it got."""
    seen = []

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def handle_any(self):
            body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
            seen.append((self.command, self.path, dict(self.headers), body))
            self.close_connection = True
            try:
                answer(self, body)
            except (BrokenPipeError, ConnectionError):
                pass    # the client went: it does not read 5 MiB

        do_GET = do_POST = do_DELETE = handle_any

    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, args=(0.05,),
                              daemon=True)
    thread.start()

    def stop():
        server.shutdown()
        server.server_close()
        thread.join(10)

    add_cleanup(stop)
    return f"http://127.0.0.1:{server.server_address[1]}", seen


def reply(handler, status, body=b"", headers=()):
    if isinstance(body, dict):
        body = json.dumps(body).encode()
    handler.send_response(status)
    for name, value in headers:
        handler.send_header(name, value)
    handler.send_header("Content-Length", str(len(body)))
    handler.end_headers()
    handler.wfile.write(body)


def relay(add_cleanup, port, swallow):
    """Stands between a client and the Controller: swallow(method, path) says
    which answers are lost after the Controller has done what was asked."""

    def answer(handler, body):
        upstream = http.client.HTTPConnection("127.0.0.1", port, timeout=20)
        try:
            upstream.request(
                handler.command, handler.path, body,
                {name: value for name, value in handler.headers.items()
                 if name.lower() not in ("host", "connection")})
            response = upstream.getresponse()
            data = response.read()
        finally:
            upstream.close()
        if not swallow(handler.command, handler.path):
            reply(handler, response.status, data)

    return serve(add_cleanup, answer)


def once(method, ending):
    """For relay(): loses the first answer to that request."""
    left = [1]

    def swallow(asked, path):
        if asked != method or not path.split("?")[0].endswith(ending):
            return False
        left[0] -= 1
        return left[0] >= 0

    return swallow
