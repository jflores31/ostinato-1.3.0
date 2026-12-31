# ostinato-next

Python client of the REST API of `ostinato-controller`. Python 3.10 or later, standard library only.

Install it with `pip install .` from this folder, or put this folder in `PYTHONPATH`.

```python
import os

from ostinato_next import Client
from ostinato_next.scenario import port, scenario, udp_stream

client = Client(os.environ["OSTINATO_URL"], os.environ["OSTINATO_KEY"])
agent = client.agents()[0]
stream = udp_stream(dst_mac="02:00:00:00:00:01", src_mac="02:00:00:00:00:02",
                    dst_ip="192.0.2.2", src_ip="192.0.2.1",
                    dst_port=5001, src_port=5000, rate=1000, duration_sec=10)
# The port as the document names it: its number in text, or its exact name
document = scenario(port(agent["address"], "1", stream))

with client.reserve(f"{agent['id']}:1"):
    job = client.create_job(document)
    client.start(job["id"])
    done = client.wait(job["id"])
    print(done["state"], client.report(job["id"]))
```

`examples/list_ports.py` and `examples/run_scenario.py <scenario.json> [--report file.json]` take the address and the key from `OSTINATO_URL` and `OSTINATO_KEY`. Do not put the key in a command line: other programs see it. With a certificate of your own, put its file in `SSL_CERT_FILE`.

## What to know

- **A job that fails is not an exception:** `wait()` returns it and `state` says it. With `timeout`, `wait()` raises `TimeoutError` and the job goes on.
- **Errors** are `OstinatoError` and its classes (`ostinato_next.errors`), with `status`, `code`, `message`, `issues`, `job` and `retry_after`.
- **`start()` is not repeated.** After `ConnectionFailed` the job may have started: ask `job(job_id)`, or `stop(job_id)`.
- **Retries:** three attempts at most. After no answer, only what can be repeated: the `GET`s, `validate`, `stop`, asking for or releasing a lease and `create_job` (it sends an `Idempotency-Key`). A TLS failure is not retried.
- **`reserve()`** renews the lease from a thread while its `with` lasts. **It keeps the port as long as the program lives, even if the main thread hangs:** `ttl_sec` only says how soon drone frees it once the program is gone. If the lease is lost, `Reservation.error` says it and leaving the `with` raises it. Reserve a port once at a time: a second `with` on it shares the lease, and the first one to leave releases it. If a job still uses the lease when the `with` ends, the port stays yours until `ttl_sec` after the end of the job.
- **A scenario** has 1 MiB at most: over it, `OstinatoError` with status 413, and nothing is sent.
- **On Windows write `127.0.0.1`, not `localhost`:** Windows tries `::1` first, and each request takes 2 s more.
- **The key** goes only in the `Authorization` header. `http://` is accepted only for this computer (`localhost`, `127.0.0.0/8`, `::1`), redirects are not followed and the proxies of the system are not used.
- **TLS** is always checked, against the authorities of the system or against `ca_file`.
- `request(method, path, query=..., body=...)` reaches the routes the client does not wrap (adding drones, deleting jobs, artifacts), with the same errors.
- Live events (WebSocket) are not covered.

The tests run with `ctest` (`tst_sdk_python`), against the built Controller.
