# SPDX-License-Identifier: GPL-3.0-or-later
"""Client of the REST API of ostinato-controller (docs/next/CONTROLLER.md)."""

import contextlib
import http.client
import ipaddress
import json
import re
import ssl
import threading
import time
import urllib.error
import urllib.request
import uuid
from urllib.parse import quote, urlencode, urlsplit

from .errors import (BY_STATUS, ConflictError, ConnectionFailed,
                     NotFoundError, OstinatoError)
from .models import Agent, Job, Port

FINAL_STATES = frozenset({"completed", "failed", "cancelled", "lost"})
_MAX_ANSWER = 4 * 1024 * 1024
_MAX_BODY = 1024 * 1024     # what the API takes of a scenario
_PAUSES = (0.5, 1.0)        # between the three attempts
_MAX_RETRY_AFTER = 10


class _NoRedirect(urllib.request.HTTPRedirectHandler):
    """The API has none, and one would take the key elsewhere."""

    def http_error_302(self, *args):
        return None

    http_error_301 = http_error_303 = http_error_302
    http_error_307 = http_error_308 = http_error_302


def _is_this_computer(host):
    if host == "localhost":
        return True
    try:
        return ipaddress.ip_address(host).is_loopback
    except ValueError:
        return False        # a name: it is not looked up


def _may_repeat(error, repeatable):
    if isinstance(error, ConnectionFailed):
        return repeatable and not isinstance(
            getattr(error.__cause__, "reason", error.__cause__), ssl.SSLError)
    if error.status != 429:
        return False
    # Nothing was done yet. Without a body it is a cap of Qt or of connections
    if error.retry_after is None:
        return error.code == ""
    return error.retry_after <= _MAX_RETRY_AFTER


def _id(text):
    return quote(text, safe=":")


def _options(timeout_sec, replace_streams, override_limits):
    query = {}
    if timeout_sec is not None:
        query["timeout_sec"] = timeout_sec
    if replace_streams:
        query["replace_streams"] = "true"
    if override_limits:
        query["override_limits"] = "true"
    return query


class Client:
    """url is http[s]://host[:port]; http only to this computer. It follows no
    redirect and uses no proxy of the system."""

    def __init__(self, url, key, *, ca_file=None, timeout=30):
        parts = urlsplit(url)
        # '%': urllib would decode the host that was checked into another one
        # The pattern: an older urlsplit takes "[::1]name" for "::1"
        if (parts.scheme not in ("http", "https") or not parts.hostname
                or parts.username is not None or "%" in parts.netloc
                or not re.fullmatch(r"(\[[^\[\]]*\]|[^\[\]:]*)(:\d*)?",
                                    parts.netloc)
                or parts.path not in ("", "/") or parts.query
                or parts.fragment):
            raise ValueError("the URL is http[s]://host[:port] and no more")
        parts.port      # ValueError if it is not one
        if parts.scheme == "http" and not _is_this_computer(parts.hostname):
            raise ValueError("http:// would send the key in clear text: it is "
                             "only for this computer, use https://")
        key = key.strip()
        # http.client writes a header it refuses in its exception
        if not re.fullmatch(r"[A-Za-z0-9_-]+", key):
            raise ValueError("that is not a key of the Controller")
        self._url = f"{parts.scheme}://{parts.netloc}"
        self._key = key
        self._timeout = timeout
        handlers = [urllib.request.ProxyHandler({}), _NoRedirect]
        if parts.scheme == "https":
            handlers.append(urllib.request.HTTPSHandler(
                context=ssl.create_default_context(cafile=ca_file)))
        self._opener = urllib.request.build_opener(*handlers)

    def __repr__(self):
        return f"Client({self._url!r})"

    def agents(self) -> list[Agent]:
        return self.request("GET", "/agents")["agents"]

    def ports(self, agent_id) -> list[Port]:
        return self.request(
            "GET", "/ports", query={"agent_id": agent_id})["ports"]

    def validate(self, scenario, *, timeout_sec=None, replace_streams=False,
                 override_limits=False) -> list[str]:
        """The warnings; ValidationError if it cannot be a job."""
        return self.request(
            "POST", "/scenarios/validate", body=scenario, repeatable=True,
            query=_options(timeout_sec, replace_streams,
                           override_limits))["warnings"]

    def reserve(self, port_id, *, ttl_sec=60, timeout=30) -> "Reservation":
        """A lease of the port for the length of a 'with'."""
        return Reservation(self, port_id, ttl_sec, timeout)

    def create_job(self, scenario, *, timeout_sec=None, replace_streams=False,
                   override_limits=False, idempotency_key=None) -> Job:
        return self.request(
            "POST", "/jobs", body=scenario, repeatable=True,
            query=_options(timeout_sec, replace_streams, override_limits),
            headers={"Idempotency-Key": idempotency_key or str(uuid.uuid4())})

    def start(self, job_id) -> Job:
        """Not repeated after ConnectionFailed: ask job(job_id) what became of
        it."""
        return self._call("POST", f"/jobs/{_id(job_id)}/start",
                          again="lease_not_ready")

    def job(self, job_id) -> Job:
        return self.request("GET", f"/jobs/{_id(job_id)}")

    def wait(self, job_id, *, timeout=None, poll=1.0) -> Job:
        """The job once it has ended, however it ended; TimeoutError leaves it
        running."""
        end = time.monotonic() + (float("inf") if timeout is None else timeout)
        while True:
            job = self.job(job_id)
            if job["state"] in FINAL_STATES:
                return job
            left = end - time.monotonic()
            if left <= 0:
                raise TimeoutError(f"job {job_id} is still {job['state']}")
            time.sleep(min(poll, left))

    def stop(self, job_id) -> Job:
        return self.request("POST", f"/jobs/{_id(job_id)}/stop",
                            repeatable=True)

    def stats(self, job_id) -> dict:
        return self.request("GET", f"/jobs/{_id(job_id)}/stats")

    def report(self, job_id) -> dict:
        return self.request("GET", f"/reports/{_id(job_id)}")

    def request(self, method, path, *, query=None, body=None, headers=None,
                repeatable=None) -> dict | None:
        """Any route under /api/v1. repeatable: whether it may be sent again
        when no answer came (only GET, unless said)."""
        return self._call(
            method, path, query=query, body=body, headers=headers,
            repeatable=method == "GET" if repeatable is None else repeatable)

    def _call(self, method, path, *, query=None, body=None, headers=None,
              repeatable=False, again=None):
        """again: a code of 409 after which it is sent again."""
        if not path.startswith("/"):
            raise ValueError("the path starts with /")
        url = f"{self._url}/api/v1{path}"
        if query:
            url += "?" + urlencode(query)
        headers = dict(headers or {}, Authorization=f"Bearer {self._key}")
        if body is not None:
            if not isinstance(body, (bytes, str)):
                body = json.dumps(body, allow_nan=False)
            if isinstance(body, str):
                body = body.encode()
            if len(body) > _MAX_BODY:
                # The Controller cuts, and its 413 may not arrive
                raise OstinatoError("the body is over 1 MiB", status=413,
                                    code="too_large")
            headers["Content-Type"] = "application/json"
        request = urllib.request.Request(url, body, headers, method=method)
        for pause in (*_PAUSES, None):
            try:
                return self._once(request)
            except OstinatoError as error:
                if pause is None or not (
                        _may_repeat(error, repeatable)
                        or (error.status == 409 and error.code == again)):
                    raise
                time.sleep(max(pause, error.retry_after or 0))

    def _once(self, request):
        try:
            try:
                response = self._opener.open(request, timeout=self._timeout)
            except urllib.error.HTTPError as error:
                response = error
            with response:
                data = response.read(_MAX_ANSWER + 1)
                # read(n) says nothing if the answer is cut short
                if len(data) <= _MAX_ANSWER and response.length:
                    raise http.client.IncompleteRead(data, response.length)
                status = response.status
                retry_after = response.headers.get("Retry-After", "")
        except (OSError, http.client.HTTPException) as error:
            raise ConnectionFailed(f"no answer: {error}") from error
        if len(data) > _MAX_ANSWER:
            raise OstinatoError("the answer is over 4 MiB", status=status)
        retry_after = int(retry_after) if retry_after.isdecimal() else None
        if 200 <= status < 300:
            if status == 204:
                return None
            try:
                return json.loads(data)
            except ValueError:
                raise OstinatoError("the answer is not JSON",
                                    status=status) from None
        try:
            refusal = json.loads(data)["error"]
            code, message = refusal["code"], refusal["message"]
        except (ValueError, KeyError, TypeError):
            refusal, code = {}, ""
            message = f"the Controller answered {status}"
        raise BY_STATUS.get(status, OstinatoError)(
            message, status=status, code=code, issues=refusal.get("issues"),
            job=refusal.get("job"), retry_after=retry_after)


class Reservation:
    """A lease of a port, renewed while the 'with' lasts. lease is the last
    answer; error, why it was lost. If the program dies, it runs out."""

    def __init__(self, client, port_id, ttl_sec, timeout):
        self.lease = None
        self.error = None
        self._client = client
        self._port_id = port_id
        self._ttl = ttl_sec
        self._timeout = timeout
        self._stop = threading.Event()
        self._thread = None

    def __enter__(self):
        deadline = time.monotonic() + self._timeout
        self.lease = self._ask()
        try:
            while self.lease["state"] != "active":
                if self.lease["state"] != "pending":
                    raise self._refused()
                if time.monotonic() >= deadline:
                    raise TimeoutError(
                        f"port {self._port_id} is not leased yet")
                time.sleep(0.1)
                self.lease = self._find()
            self._thread = threading.Thread(target=self._renew, daemon=True)
            self._thread.start()
        except BaseException:
            # __exit__ is not called: let go of what was asked for
            with contextlib.suppress(Exception):
                self._release(self.lease["id"])
            raise
        return self

    def __exit__(self, kind, value, traceback):
        self._stop.set()
        self._thread.join()
        try:
            self._release(self.lease["id"])
        except OstinatoError:
            if kind is None and self.error is None:
                raise
        if kind is None and self.error is not None:
            raise self.error

    def _renew(self):
        renewed = time.monotonic()
        while not self._stop.wait(self._ttl / 3):
            try:
                asked = time.monotonic()
                # First look: asking for a lost lease makes a new one
                lease = self._find()
                if lease["state"] == "active":
                    lease = self._ask()
                    if lease["id"] != self.lease["id"]:     # lost in between
                        self._release(lease["id"])
                        lease = {**self.lease, "state": "lost", "error": None}
                self.lease = lease
                if lease["state"] != "active":
                    self.error = self._refused()
                    return
                renewed = asked
            except Exception as error:
                # One that fails is tried again while the term lasts
                if time.monotonic() - renewed >= self._ttl:
                    self.error = error
                    return

    def _ask(self):
        # lease_not_ready: the one before is still being released
        return self._client._call(
            "POST", f"/ports/{_id(self._port_id)}/leases",
            query={"ttl_sec": self._ttl}, repeatable=True,
            again="lease_not_ready")

    def _find(self):
        for lease in self._client.request("GET", "/leases")["leases"]:
            if lease["id"] == self.lease["id"]:
                return lease
        return {**self.lease, "state": "lost", "error": None}

    def _refused(self):
        error = self.lease.get("error") or {}
        return ConflictError(error.get("message", "the lease was lost"),
                             status=409, code=error.get("code", ""))

    def _release(self, lease_id):
        try:
            self._client.request("DELETE", f"/leases/{_id(lease_id)}",
                                 repeatable=True)
        except NotFoundError:
            pass
        except ConflictError as error:
            if error.code != "lease_in_use":    # a job gives it back when done
                raise
