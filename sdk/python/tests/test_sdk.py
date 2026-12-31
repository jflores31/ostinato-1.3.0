# SPDX-License-Identifier: GPL-3.0-or-later
"""The SDK against ostinato-controller and FakeDrone; everything on 127.0.0.1."""

import contextlib
import gc
import json
import os
import re
import socket
import ssl
import subprocess
import sys
import time
import traceback
import unittest
from unittest import mock
from urllib.parse import parse_qsl, urlsplit

import helpers
from helpers import once, relay, reply, serve, wait_until

from ostinato_next import (
    AuthError, Client, ConflictError, ConnectionFailed, ForbiddenError,
    NotFoundError, OstinatoError, RateLimitedError, ValidationError, models)
from ostinato_next.client import FINAL_STATES
from ostinato_next.scenario import port, scenario, udp_stream


def setUpModule():
    """One Controller with two drones: one whose transmits end by themselves
    and one whose transmits do not."""
    global controller, admin, operator, other, drone, endless, slow
    add = unittest.addModuleCleanup
    drones = [helpers.start_drone(add), helpers.start_drone(add, "--endless"),
              helpers.start_drone(add, "--slow-lease")]
    controller = helpers.Controller(add)
    admin, operator, other = (
        Client(controller.url, controller.keys[name])
        for name in ("admin", "operator", "other"))

    def added(address):
        agent_id = admin.request(
            "POST", "/agents", body={"address": address})["id"]
        wait_until(lambda: any(
            a["id"] == agent_id and a["state"] == "online"
            for a in admin.agents()) and admin.ports(agent_id))
        return address, agent_id

    drone, endless, slow = (added(address) for address in drones)


def a_stream(**more):
    return udp_stream(
        dst_mac="02:00:00:00:00:01", src_mac="02:00:00:00:00:02",
        dst_ip="192.0.2.2", src_ip="192.0.2.1", dst_port=5001, src_port=5000,
        **more)


def a_scenario(agent, number=1):
    return scenario(port(agent[0], str(number), a_stream()))


def leases_of(port_id):
    return [lease for lease in operator.request("GET", "/leases")["leases"]
            if lease["port"] == port_id]


def requests_of(seen, method, ending):
    return [r for r in seen
            if r[0] == method and r[1].split("?")[0].endswith(ending)]


class Case(unittest.TestCase):
    """Nothing may be left unclosed: -W error only prints it."""

    def setUp(self):
        ignored = []
        previous = sys.unraisablehook
        sys.unraisablehook = ignored.append
        self.addCleanup(setattr, sys, "unraisablehook", previous)

        def check():
            gc.collect()
            self.assertEqual([str(u.exc_value) for u in ignored], [])

        self.addCleanup(check)

    def end_job(self, job_id):
        operator.stop(job_id)
        return operator.wait(job_id, timeout=20, poll=0.1)


class RunTest(Case):
    def test_whole_run(self):
        document = a_scenario(drone)
        self.assertEqual(operator.validate(document), [])
        job = operator.create_job(document)
        self.assertEqual(job["state"], "draft")
        operator.start(job["id"])

        def counted():
            stats = operator.stats(job["id"])
            return (stats if stats["ports"] or stats["state"] in FINAL_STATES
                    else None)

        self.assertTrue(wait_until(counted)["ports"], operator.job(job["id"]))
        done = operator.wait(job["id"], timeout=30, poll=0.1)
        self.assertEqual(done["state"], "completed", done)
        sent = operator.report(job["id"])["ports"][0]
        self.assertEqual((sent["role"], sent["tx_pkts"]), ("transmit", 100))

    def test_ports_without_streams(self):
        receives = port(endless[0], 1, stream_stats=True)
        self.assertEqual(operator.validate(
            scenario(port(drone[0], 1, a_stream()), receives)), [])
        self.assertEqual(port("a", "trex:0", astf={}),
                         {"agent": "a", "port": "trex:0", "astf": {}})

    def test_stop_an_endless_job(self):
        job = operator.create_job(a_scenario(endless))
        operator.start(job["id"])
        self.addCleanup(self.end_job, job["id"])
        with self.assertRaises(TimeoutError):
            operator.wait(job["id"], timeout=1, poll=0.1)
        self.assertNotIn(operator.job(job["id"])["state"], FINAL_STATES)
        operator.stop(job["id"])
        done = operator.wait(job["id"], timeout=20, poll=0.1)
        self.assertEqual(done["state"], "cancelled", done)


class ExampleTest(Case):
    def run_example(self, url, *arguments, name="run_scenario.py"):
        environment = dict(
            os.environ, PYTHONPATH=str(helpers.SDK), OSTINATO_URL=url,
            OSTINATO_KEY=controller.keys["operator"])
        done = subprocess.run(
            [sys.executable, "-B", "-W", "error",
             str(helpers.SDK / "examples" / name), *arguments],
            env=environment, capture_output=True, text=True, timeout=60)
        self.assertNotIn("Exception ignored", done.stderr)
        self.assertNotIn(controller.keys["operator"],
                         done.stdout + done.stderr)
        return done

    def document(self, agent, number=1):
        path = controller.folder / "scenario.json"
        path.write_text(json.dumps(a_scenario(agent, number)))
        return str(path)

    def test_examples(self):
        listed = self.run_example(controller.url, name="list_ports.py")
        self.assertEqual(listed.returncode, 0, listed.stderr)
        self.assertIn(f"{drone[1]}:1", listed.stdout)

        report = controller.folder / "report.json"
        done = self.run_example(controller.url, self.document(drone),
                                "--report", str(report))
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertIn("ports", json.loads(report.read_text()))
        # Completed, but fakedronetool says that some frames did not go out
        self.assertIn("could not be sent", done.stdout)

        # Port 2 is leased to somebody else at drone: the job fails
        failed = self.run_example(controller.url, self.document(drone, 2))
        self.assertEqual(failed.returncode, 1, failed.stdout + failed.stderr)
        self.assertIn("failed", failed.stdout)

    def test_example_stops_what_it_started(self):
        url, seen = relay(self.addCleanup, controller.port,
                          once("POST", "/start"))
        done = self.run_example(url, self.document(endless))
        job_id = re.search(r"^job (\S+)", done.stdout, re.MULTILINE)[1]
        self.addCleanup(self.end_job, job_id)
        self.assertNotEqual(done.returncode, 0)
        self.assertEqual(len(requests_of(seen, "POST", "/start")), 1)
        self.assertEqual(len(requests_of(seen, "POST", "/stop")), 1,
                         done.stderr)
        job = operator.wait(job_id, timeout=20, poll=0.1)
        self.assertEqual(job["state"], "cancelled", job)


class ReserveTest(Case):
    def test_reserve(self):
        port_id = f"{drone[1]}:1"
        with operator.reserve(port_id) as reservation:
            self.assertEqual(reservation.lease["state"], "active")
            with self.assertRaises(ConflictError) as refused:
                with other.reserve(port_id):
                    pass
            self.assertEqual(refused.exception.code, "port_reserved")
            job = operator.create_job(a_scenario(drone))
            operator.start(job["id"])
            done = operator.wait(job["id"], timeout=30, poll=0.1)
            self.assertEqual(done["state"], "completed", done)
        self.assertIsNone(reservation.error)
        wait_until(lambda: not leases_of(port_id))

    def test_reserve_renews(self):
        port_id = f"{drone[1]}:1"
        wait_until(lambda: not leases_of(port_id))
        with operator.reserve(port_id, ttl_sec=5) as reservation:
            time.sleep(7)
            self.assertEqual([l["state"] for l in leases_of(port_id)],
                             ["active"])
        self.assertIsNone(reservation.error)
        wait_until(lambda: not leases_of(port_id))

    def test_reserve_again_at_once(self):
        port_id = f"{drone[1]}:1"
        for _ in range(5):      # the one before is still being released
            with operator.reserve(port_id) as reservation:
                self.assertEqual(reservation.lease["state"], "active")

    def test_reserve_says_it_was_lost(self):
        port_id = f"{drone[1]}:1"
        wait_until(lambda: not leases_of(port_id))
        with self.assertRaises(ConflictError):
            with operator.reserve(port_id, ttl_sec=5) as reservation:
                admin.request(
                    "DELETE", f"/leases/{reservation.lease['id']}")
                wait_until(lambda: reservation.error)
        wait_until(lambda: not leases_of(port_id))

    def test_reserve_lets_go_if_it_does_not_get_it(self):
        port_id = f"{slow[1]}:1"
        with self.assertRaises(TimeoutError):
            with operator.reserve(port_id, timeout=0.5):
                pass
        # Drone has not answered yet: it may show as releasing
        self.assertNotIn("active", [l["state"] for l in leases_of(port_id)])
        wait_until(lambda: not leases_of(port_id), 20)

    def test_reserve_refused(self):
        with self.assertRaises(ConflictError) as refused:
            with operator.reserve(f"{drone[1]}:2"):
                pass
        self.assertEqual(refused.exception.code, "port_leased")


class RetryTest(Case):
    def jobs(self):
        return {j["id"] for j in operator.request("GET", "/jobs")["jobs"]}

    def test_retry_creates_one_job(self):
        url, seen = relay(self.addCleanup, controller.port,
                          once("POST", "/jobs"))
        before = self.jobs()
        job = Client(url, controller.keys["operator"]).create_job(
            a_scenario(drone))
        self.assertEqual(len(requests_of(seen, "POST", "/jobs")), 2)
        self.assertEqual(self.jobs() - before, {job["id"]})

    def test_start_is_not_repeated(self):
        url, seen = relay(self.addCleanup, controller.port,
                          once("POST", "/start"))
        client = Client(url, controller.keys["operator"])
        job = client.create_job(a_scenario(drone))
        self.addCleanup(self.end_job, job["id"])
        with self.assertRaises(ConnectionFailed):
            client.start(job["id"])
        self.assertEqual(len(requests_of(seen, "POST", "/start")), 1)


class ErrorTest(Case):
    def raised(self, kind, call):
        with self.assertRaises(kind) as caught:
            call()
        self.assertIs(type(caught.exception), kind)
        return caught.exception

    def test_typed_errors(self):
        unknown = Client(controller.url, "nobody")
        viewer = Client(controller.url, controller.keys["viewer"])
        error = self.raised(AuthError, unknown.agents)
        self.assertEqual((error.status, error.code), (401, "unauthorized"))
        error = self.raised(
            ForbiddenError, lambda: viewer.create_job(a_scenario(drone)))
        self.assertEqual(error.code, "forbidden")
        error = self.raised(NotFoundError, lambda: operator.job("nothing"))
        self.assertEqual(error.code, "not_found")
        job = operator.create_job(a_scenario(drone))
        operator.stop(job["id"])
        error = self.raised(ConflictError, lambda: operator.start(job["id"]))
        self.assertEqual(error.code, "job_finished")
        error = self.raised(
            ValidationError,
            lambda: operator.validate(a_scenario(("127.0.0.1:1", ""))))
        self.assertEqual(error.status, 422)
        self.assertTrue(error.issues and error.issues[0]["code"])
        # Over the limit the Controller cuts, and its 413 may not arrive
        document = json.dumps(a_scenario(drone)).ljust(1024 * 1024)
        self.assertEqual(operator.validate(document), [])
        error = self.raised(OstinatoError,
                            lambda: operator.validate(document + " "))
        self.assertEqual((error.status, error.code), (413, "too_large"))

        # A fake server: what the Controller cannot be made to answer
        def fake(status, body=b"", headers=()):
            url, seen = serve(self.addCleanup,
                              lambda h, _: reply(h, status, body, headers))
            return Client(url, "key"), seen

        refusal = {"error": {"code": "too_many_jobs", "message": "no room"}}
        client, seen = fake(429, refusal)
        error = self.raised(RateLimitedError, client.agents)
        self.assertEqual((len(seen), error.retry_after), (1, None))
        client, seen = fake(429, refusal, [("Retry-After", "1")])
        started = time.monotonic()
        error = self.raised(RateLimitedError, lambda: client.start("x"))
        self.assertEqual((len(seen), error.retry_after), (3, 1))
        self.assertGreaterEqual(time.monotonic() - started, 2)
        client, seen = fake(429, refusal, [("Retry-After", "60")])
        self.raised(RateLimitedError, client.agents)
        self.assertEqual(len(seen), 1)
        client, seen = fake(429)    # a cap of connections or requests
        error = self.raised(RateLimitedError, lambda: client.start("x"))
        self.assertEqual((len(seen), error.code), (3, ""))

        client, seen = fake(413)
        error = self.raised(OstinatoError, client.agents)
        self.assertEqual((error.status, error.code), (413, ""))
        self.assertIn("413", error.message)
        client, seen = fake(500, b"<html>no</html>")
        error = self.raised(OstinatoError, client.agents)
        self.assertEqual((error.status, len(seen)), (500, 1))
        client, seen = fake(200, b"<html>no</html>")
        self.raised(OstinatoError, client.agents)
        client, seen = fake(200, b" " * (5 * 1024 * 1024))
        error = self.raised(OstinatoError, client.agents)
        self.assertIn("4 MiB", error.message)
        self.assertEqual(len(seen), 1)

        def cut(handler, _):
            handler.send_response(200)
            handler.send_header("Content-Length", "100")
            handler.end_headers()
            handler.wfile.write(b'{"agents":[]}')

        url, seen = serve(self.addCleanup, cut)
        self.raised(ConnectionFailed, Client(url, "key").agents)
        self.assertEqual(len(seen), 3)

        state_lost = {"error": {"code": "lease_not_ready", "message": "wait"}}
        url, seen = serve(self.addCleanup,
                          lambda h, _: reply(h, 409, state_lost))
        self.raised(ConflictError, lambda: Client(url, "key").start("x"))
        self.assertEqual(len(seen), 3)


class SecurityTest(Case):
    def test_key_not_shown(self):
        secret = "S3cretKeyOfTheTest_abc-123"
        client = Client(controller.url, secret + "\n")
        for text in (repr(client), str(client)):
            self.assertNotIn(secret, text)
            self.assertIn(controller.url, text)

        cut, _ = serve(self.addCleanup, lambda h, b: None)
        for call in (client.agents, Client(cut, secret).agents,
                     lambda: Client(cut, secret).start("x")):
            try:
                call()
                self.fail("no error")
            except OstinatoError as error:
                trace = "".join(traceback.format_exception(error))
                self.assertNotIn(secret, trace)

        for bad in (secret[:8] + "\n" + secret[8:], secret + " x", ""):
            with self.assertRaises(ValueError) as caught:
                Client(controller.url, bad).agents()
            trace = "".join(traceback.format_exception(caught.exception))
            self.assertNotIn(secret[:8], trace)
            self.assertNotIn(secret[8:], trace)

    def test_redirect_does_not_leak_key(self):
        elsewhere, stolen = serve(self.addCleanup,
                                  lambda h, _: reply(h, 200, {"agents": []}))
        for status in (301, 302, 307, 308):
            for target in (elsewhere + "/api/v1/agents", "/api/v1/again",
                           "http://["):
                url, seen = serve(
                    self.addCleanup, lambda h, _: reply(
                        h, status, headers=[("Location", target)]))
                for method in ("GET", "POST"):
                    with self.assertRaises(OstinatoError) as caught:
                        Client(url, "key").request(method, "/agents")
                    self.assertEqual(caught.exception.status, status)
                self.assertEqual(len(seen), 2)
        self.assertEqual(stolen, [])

    def test_system_proxy_is_not_used(self):
        proxy, asked = serve(self.addCleanup,
                             lambda h, _: reply(h, 200, {"agents": []}))
        with mock.patch.dict(os.environ, {"http_proxy": proxy,
                                          "HTTP_PROXY": proxy}):
            os.environ.pop("no_proxy", None)
            os.environ.pop("NO_PROXY", None)
            agents = Client(controller.url,
                            controller.keys["operator"]).agents()
        self.assertEqual(asked, [])
        self.assertTrue(agents)

    def test_no_clear_text_beyond_this_computer(self):
        with mock.patch.object(socket, "getaddrinfo") as looked_up, \
                mock.patch.object(socket, "create_connection") as connected:
            for url in ("http://192.0.2.1", "http://example.test",
                        "http://127.0.0.1.example.test", "http://[::2]",
                        "http://[::1]example.test",
                        "http://localhost@example.test",
                        "http://127.0.0.1%40example.test"):
                with self.subTest(url), self.assertRaises(ValueError):
                    Client(url, "key").agents()
            for url in ("http://localhost:1", "http://127.1.2.3",
                        "http://[::1]:1", "https://192.0.2.1"):
                Client(url, "key")
        looked_up.assert_not_called()
        connected.assert_not_called()
        for url in ("ftp://127.0.0.1", "127.0.0.1", "http://127.0.0.1/api",
                    "http://127.0.0.1?a=1", "http://u:p@127.0.0.1"):
            with self.subTest(url), self.assertRaises(ValueError):
                Client(url, "key")

    def test_tls(self):
        secured = helpers.Controller(self.addCleanup, tls=True)
        certificate = secured.folder / "server.pem"
        certificate.write_text(ssl.get_server_certificate(
            ("127.0.0.1", secured.port), timeout=10))
        key = secured.keys["viewer"]
        self.assertEqual(
            Client(secured.url, key, ca_file=certificate).agents(), [])

        client = Client(secured.url, key)
        with mock.patch.object(client._opener, "open",
                               wraps=client._opener.open) as opened:
            with self.assertRaises(ConnectionFailed):
                client.agents()
        self.assertEqual(opened.call_count, 1)


class OpenApiTest(Case):
    document = json.loads(
        (helpers.REPO / "controller" / "openapi.json").read_text("utf-8"))

    def test_calls_match_openapi(self):
        def answer(handler, _):
            if "/leases" not in handler.path:
                body = {"state": "completed", "id": "j", "agents": [],
                        "ports": [], "warnings": []}
            elif handler.command == "GET":
                body = {"leases": [{"id": "l", "state": "active"}]}
            else:
                body = {"id": "l", "state": "pending"}
            reply(handler, 200, body)

        url, seen = serve(self.addCleanup, answer)
        client = Client(url, "key")
        client.agents()
        client.ports("a")
        options = {"timeout_sec": 5, "replace_streams": True,
                   "override_limits": True}
        client.validate("{}", **options)
        client.create_job("{}", **options)
        client.start("j")
        client.job("j")
        client.wait("j")
        client.stop("j")
        client.stats("j")
        client.report("j")
        with client.reserve("a:1"):
            pass

        used = set()
        for method, target, headers, _ in seen:
            parts = urlsplit(target)
            path, operation = next(
                (path, operations[method.lower()])
                for path, operations in self.document["paths"].items()
                if re.fullmatch(re.sub(r"\{\w+\}", "[^/]+", path), parts.path)
                and method.lower() in operations)
            used.add((method, path))
            parameters = [
                self.document["components"]["parameters"][p["$ref"]
                                                          .split("/")[-1]]
                if "$ref" in p else p
                for p in operation.get("parameters", ())]
            named = {(p["in"], p["name"].lower()) for p in parameters}
            for name, _ in parse_qsl(parts.query):
                self.assertIn(("query", name), named, path)
            for name in headers:
                if name.lower() == "idempotency-key":
                    self.assertIn(("header", name.lower()), named, path)
        self.assertEqual(len(used), 12, used)

    def test_models_match_openapi(self):
        schemas = self.document["components"]["schemas"]
        for name in ("Agent", "Port", "Lease", "Job"):
            with self.subTest(name):
                self.assertEqual(
                    set(getattr(models, name).__annotations__),
                    set(schemas[name]["properties"]))
        going_on = {"draft", "validating", "reserving", "preparing",
                    "running", "stopping"}
        self.assertEqual(FINAL_STATES,
                         set(schemas["JobState"]["enum"]) - going_on)
