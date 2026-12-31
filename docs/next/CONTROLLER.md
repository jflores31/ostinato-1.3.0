# ostinato-controller

An optional program with a REST API for programs that use Ostinato. The GUI, `ostinato-cli` and drone work without it. The reasons are in [ADR-0006](ADR-0006-controller.md); what it protects from is in [SECURITY_MODEL.md](SECURITY_MODEL.md).

**What it does today (OST-502b, OST-503, OST-504a, OST-504c, OST-505b):** it lets a client in with a key, checks the role of the key, knows a list of drones (whether each one answers, its ports and what it can do), **leases ports**, and **runs jobs: a scenario that is checked, sent, stopped and reported**, and that can be watched live.

## Start it

```
ostinato-controller key create --role operator --label ci --days 90
ostinato-controller serve
```

The first command writes a JSON document with the key. **It is shown only that once.** Then:

```
curl -H "Authorization: Bearer <key>" http://127.0.0.1:7880/api/v1/openapi.json
```

On Windows the program is `bin\ostinato-controller.exe`. On Linux it does not run as root, not even for the `key` commands: it never opens a network card, and what root made the usual user could not read.

`serve` stops with Ctrl+C. Without any key it starts and says so.

## controller.ini

Next to the program or, if it is not there, in the settings folder of the user, as `drone.ini` (`%APPDATA%\Ostinato\controller.ini` on Windows, `~/.config/Ostinato/controller.ini` on Linux). `--config <file>` uses another one. All the keys are optional.

| Key | Default | |
|---|---|---|
| `Server/Address` | `127.0.0.1` | an IP address. With one that is not local and no certificate, the Controller does not start |
| `Server/Port` | `7880` | |
| `Server/TlsCertificate` | -- | a PKCS#12 file with no passphrase and an RSA key of 2048 bits or more, as in `drone.ini` |
| `Storage/Folder` | the local data folder of the user | the database, the audit log and the files of the jobs; a relative one is next to `controller.ini` |
| `Storage/MaxBytes` | `2147483648` | for the files of all the jobs, 2 GiB |
| `Limits/MaxRate` | `1000` | Mbit/s on the wire that a job may ask of each port; `0`: no limit |
| `Limits/MaxDuration` | `3600` | seconds of a job; `0`: no limit |

With a key it does not know, a value that is not valid or a file it cannot read, the Controller does not start, and says which one.

## Keys and roles

| Role | May |
|---|---|
| `viewer` | read |
| `operator` | also make, start and stop jobs, anybody's; and lease ports, and release its own leases |
| `admin` | also add, change and remove agents, delete jobs, go over the limits, and release any lease |

- `key create --role <role> --label <text> [--days N]`: 90 days if you do not say, from 1 to 3650. The label has up to 64 characters.
- `key list`: id, role, label and dates of each key, never the key.
- `key revoke <id>`: from the next request on, also with `serve` running.
- To change a key, create another one, change the clients, and revoke the first.
- A key is 32 random bytes. The database keeps only its SHA-256, so a lost key cannot be recovered.
- A key goes only in the `Authorization: Bearer` header. In the URL it is not looked at: a URL ends up in logs.

## The API

| Route | Role | Answer |
|---|---|---|
| `GET /api/v1/health` | none | `{"ok":true}`, and nothing about the version or the computer |
| `GET /api/v1/openapi.json` | `viewer` | the description of the API |
| `GET /api/v1/agents` | `viewer` | every agent, with its state |
| `POST /api/v1/agents` | `admin` | 201 and the agent, without waiting for drone |
| `PATCH /api/v1/agents/{id}` | `admin` | the agent, whose token or pin changes, and which is tried again |
| `DELETE /api/v1/agents/{id}` | `admin` | 204 |
| `GET /api/v1/agents/{id}/capabilities` | `viewer` | what drone says of itself and of each port |
| `GET /api/v1/ports?agent_id=<id>` | `viewer` | its ports; `agent_id` is needed |
| `POST /api/v1/ports/{id}/leases?ttl_sec=` | `operator` | 202 and the lease, without waiting for drone |
| `GET /api/v1/leases` | `viewer` | the leases asked for through this Controller |
| `DELETE /api/v1/leases/{id}` | `operator` | 202 and the lease |
| `POST /api/v1/scenarios/validate` | `viewer` | 200 with `warnings`, or 422 with `issues`; nothing is kept |
| `POST /api/v1/jobs` | `operator` | 201 and the job, a `draft` |
| `GET /api/v1/jobs?limit=&before=` | `viewer` | the jobs, newest first, 100 at most; `before` is the id of the last one you have |
| `GET /api/v1/jobs/{id}` | `viewer` | one job, with its error, `issues` and `warnings` |
| `POST /api/v1/jobs/{id}/start` | `operator` | 202 |
| `POST /api/v1/jobs/{id}/stop` | `operator` | 202 |
| `GET /api/v1/jobs/{id}/stats` | `viewer` | the last counters while it sends, one reading a second |
| `GET /api/v1/jobs/{id}/events` | `viewer` | a WebSocket with what happens to the job ([Live events](#live-events)); 426 without one |
| `GET /api/v1/jobs/{id}/artifacts` | `viewer` | its files: name, bytes and SHA-256 |
| `GET /api/v1/reports/{id}` | `viewer` | the report; the id is that of the job |
| `DELETE /api/v1/jobs/{id}` | `admin` | 204; 409 while it runs |

Every error has the same shape:

```json
{"error": {"code": "unauthorized", "message": "...", "issues": []}}
```

- **401** is the same answer for a key that is missing, malformed, unknown, expired or revoked. Which of them it was is in the audit log. With a body of more than 8 KiB it comes at once, without waiting for the body, whatever the route: what is still sent is thrown away, and the connection serves nothing else.
- **429 `check_later`:** the key has asked for too many checks of scenarios (see [Limits](#limits)). `Retry-After` says how many seconds to wait.
- 403: the role of the key is not enough. 404: there is no such route, agent or job. 405: the route has other methods, in `Allow`. 413: the body is too large for that route.
- **Some errors come from Qt before the request reaches the Controller, without that body:** 413, 414 and 431 for a request over the limits below, and 429 for too many requests. The 429 for too many connections is of the Controller, with no body either.
- **411:** a body needs `Content-Length`. `Transfer-Encoding: chunked` is not taken: Qt puts no limit to the number of chunks, and reads what may come after the last one as another request. 400: also a line of the headers that ends without a CR. Neither has a body, and a client that goes on sending may see only that the connection was closed.
- A proxy in front has to send `Content-Length`: nginx does, unless `proxy_request_buffering` is `off`.
- **500 `answer_too_large`:** no answer is over 768 KiB. 503 `audit_unavailable`: the audit log could not be written, and nothing was changed.
- There is no CORS: a browser page is not a client of this API.

### From Python

[`sdk/python`](../../sdk/python/README.md) is a client of this API for Python 3.10 or later, with nothing else to install. It waits for a job, renews a lease while a `with` lasts, has a class for each kind of error and repeats only what can be repeated. It is in the source code, not in the distribution, and it does not listen to the live events.

## Agents

An agent is a drone that the Controller knows, 64 at most. An `admin` adds it:

```
curl -H "Authorization: Bearer <key>" -d '{"address": "127.0.0.1:7878", "token": "<token of drone>"}' http://127.0.0.1:7880/api/v1/agents
```

- **`address`** is `host` or `host:port`. It cannot be changed, so that the token of one drone never goes to another by mistake: remove the agent and add it again.
- **`token`** is the `RpcServer/Token` of drone. **It goes only to this computer, or with `tls_pin`**; anything else is a 422 `token_needs_tls`.
- **`tls_pin`** is the SHA-256 of the certificate of drone, and turns TLS on. There is no TLS without it.
- With `PATCH`, what is left out stays as it was, and `null` removes it.
- No answer has the token or the pin, only whether there is one (`has_token`, `tls`).

**Every 10 s the Controller connects to each drone, asks and leaves.** So it does not keep a place in drone, nor stops `RpcServer/StopTransmitOnLastDisconnect` from working. No route waits for a drone: each one answers with the last that was known, and `checked_at` says when drone last answered.

| `state` | |
|---|---|
| `connecting` | it has not answered yet, since it was added or changed or the Controller started |
| `online` | it answers |
| `offline` | three failures in a row, or one that will not go away by itself: `auth_failed`, `tls_pin_mismatch`, `incompatible` |

- `error.code` is why the last attempt failed. The texts of drone are not in it.
- **`auth_failed`: the token is wrong, and it is not tried again** until a `PATCH` or a restart. drone makes a whole address wait after each wrong token, the GUI of the same computer too.
- **`auth_paused`:** drone is making the address of the Controller wait because of somebody else's wrong tokens. The state does not change, and the Controller waits as long as drone says.
- **A drone that is building a long packet list answers, but not about its ports.** It stays `online`, `warnings` says that the ports are the last it told, and they are asked for again every 60 s until it answers.
- What a drone told is kept in memory: after a restart it is asked for again.

**What a drone says is not trusted.** Of each one, 256 ports, texts of 256 characters and 512 KiB in all are kept; what is left out is `null`, and `warnings` says so.

**Add only drones that you trust, and with `tls_pin` those of other computers, also one that has no token:** without it, anybody on the way can answer in place of drone.

- An answer of drone over 1 MiB is not read: the connection is closed, and `warnings` says so. The largest of a drone with 256 ports has about 200 KiB (calculated).
- **A hostile answer under 1 MiB still takes up to 205 MiB of memory while it is read** (measured, for one agent), and several agents add up: 64 hostile ones at once went over 6 GB, where the measurement was stopped.
- On a computer that you share, use `tls_pin` for its own drone too: while drone is stopped, another user can listen on its port, and would get the token at the next attempt.
- An `admin` can make the Controller connect to any address and port it reaches. The API gives back only the code of the error, never what was answered.

## Port leases

A lease ([SAFETY.md](SAFETY.md)) keeps a port for you between two requests: drone takes no change to it from anybody else, and stops it when the lease ends. The id of the port is the one of `GET /ports`:

```
curl -H "Authorization: Bearer <key>" -X POST "http://127.0.0.1:7880/api/v1/ports/<agent>:1/leases?ttl_sec=120"
curl -H "Authorization: Bearer <key>" http://127.0.0.1:7880/api/v1/leases
curl -H "Authorization: Bearer <key>" -X DELETE http://127.0.0.1:7880/api/v1/leases/<id>
```

- **`ttl_sec`** is 60 if you do not say, from 5 to 300. **Nobody renews it for you:** ask again for the same port, with the same key, before `expires`. If you forget it, it ends by itself.
- No route waits for drone: the answer is the lease as it is at that moment, and `GET /leases` says how it went.

| `state` | |
|---|---|
| `pending` | drone has not answered yet |
| `active` | the port is yours until `expires`. If a renewal fails, it stays like this with its `error`, and `expires` says until when |
| `releasing` | it was released, and drone has not said yes. If drone does not answer, it stays here with its `error` until it expires: the port is still taken there. `DELETE` again tries again |
| `failed` | drone did not give it, and `error.code` says why: `port_leased` (with who has it), `port_busy`, `leases_unsupported`, `unreachable`... |
| `lost` | it was active and it ended: it expired, or somebody took it away |

- One that is released is gone from the list. `failed` and `lost` stay 5 minutes, or until the same key asks for the port again; `DELETE` takes them off the list.
- **It belongs to the key that asked for it.** Another key gets 409 `port_reserved`, and cannot release it unless it is an `admin`. The other clients of drone see the owner `controller lease` and the first 8 characters of its id.
- Answers of `POST`: 404 if there is no such port; 409 `agent_not_ready` if drone has not told its ports yet, `agent_refused_token` if it refused the token, `lease_not_ready` while your lease of that port is being released; **429 `too_many_leases`** with 256 leases, with 16 requests to drones in progress or 4 to the same one, or after 60 new ones of a key in a minute. `Retry-After` says how long to wait. Releasing is never refused for lack of room: it waits for its turn, 4 at a time for each drone.
- **If the answer of drone to a new lease is lost**, it is `failed` with `connection_lost`, and drone may hold the port for up to 30 s: nobody knows the id it gave.
- An agent with a `pending` or `active` lease is not removed (409 `agent_in_use`).
- **A job uses the leases of the key that starts it,** also those of ports that only receive. While it runs, the lease has its id in `job` and `expires` is `null`, because the job renews it: `POST` of your key answers 202 and changes nothing, and `DELETE` is 409 `lease_in_use`, also for an `admin`: stop the job first. When the job ends you have the lease again, with its whole `ttl_sec` from that moment.
- **The job does not give it back**, and it is `lost` with `not_returned`, if drone had ended it, if drone does not answer, or if the port still sends: drone stops the port at the end of the lease.
- **They are kept only in memory.** When the Controller closes, after the jobs, it releases them in what is left of the same 10 s; what is not released, and all of them if the Controller dies, ends at its `expires`.

## Jobs

A job is a scenario ([SCENARIO_FORMAT.md](SCENARIO_FORMAT.md)) that the Controller runs. The body is the document as it is, 1 MiB at most (some 2700 streams of five layers), and the options go in the address:

```
curl -H "Authorization: Bearer <key>" --data-binary @scenario.json "http://127.0.0.1:7880/api/v1/jobs?timeout_sec=60"
curl -H "Authorization: Bearer <key>" -X POST http://127.0.0.1:7880/api/v1/jobs/<id>/start
curl -H "Authorization: Bearer <key>" http://127.0.0.1:7880/api/v1/reports/<id>
```

| Option | |
|---|---|
| `timeout_sec` | 300 if you do not say, or `Limits/MaxDuration` if it is less. **A job that still sends then is stopped, and is `failed` with `timeout`**, with its report |
| `replace_streams` | `true`: deletes the streams that its ports have. Without it, a port with streams fails the job (`port_has_streams`) |
| `override_limits` | `true`: no limit of `Limits/`. Only an `admin` makes and starts such a job, and the audit log says so |

- **A job leaves its streams in the port**, so the next one there needs `replace_streams`. **It deletes them all, also those that somebody made with the GUI.**
- **`Idempotency-Key`** (a header of 1 to 128 characters of `A-Z a-z 0-9 . _ -`): the same value from the same key, with the same body and options, gives the job made before, with 200; with others, 409 `idempotency_conflict`. It lasts as long as the job.
- `start` of a job that runs and `stop` of one that has ended do nothing, and answer 202. A job runs once: to repeat it, make another.
- 16 jobs run at once (429 `too_many_jobs`), and 10 000 are kept. Over that, or over `Storage/MaxBytes`, no job is made or started (507 `storage_full`) until an `admin` deletes some: nothing is deleted by itself. The reports of the jobs that already run can go over it, by some 16 MiB each.

### States

`draft`, then `validating`, `reserving`, `preparing`, `running` and `stopping`, and one of these at the end:

| | |
|---|---|
| `completed` | it ended by itself; `warnings` says if some frames could not be sent, or if none was |
| `failed` | `error.code` says why |
| `cancelled` | somebody stopped it |
| `lost` | the Controller was closed or died before it ended, or its end could not be stored |

`stop_requested` says that somebody asked for it, although the state has not changed yet.

### What is checked, and when

- **When it is made, without asking any drone:** the document, that each drone is an agent, the limits, and, with what each drone last told, that its ports exist and can do what is asked. What cannot be known goes in `warnings`. The answer has every problem found in `issues`, 100 at most.
- **When it starts, with drone in front:** all of it again, before anything is changed there. A job that does not pass is `failed`.
- `start` answers 409 `port_in_use` if another job of this Controller uses one of its ports, also only to receive, with the id of that job in `error.job`; `agent_not_ready` if it is not known which port is meant; and `agent_refused_token` if drone has refused the token.
- **With a lease of this Controller on one of its ports** ([Port leases](#port-leases)), `start` answers 409 `port_reserved` if it is of another key, also when an `admin` starts the job, and `lease_not_ready` if it is yours and is being asked for, renewed or released: try again in a moment.
- **A port that another program has reserved is not known until the job runs:** it is `failed` with `port_leased`, and the message says who has it.
- **The same drone added with two addresses** (`127.0.0.1` and `localhost`) is two agents, and `port_in_use` does not see it. Two jobs cannot send on one port then either, because of the lease; but one that only receives can clear the counters of the other.

### The limits

- **`Limits/MaxRate` is about what the scenario asks, not about what goes out on the wire.** It counts the frame check sequence, the preamble and the gap, with at least 64 bytes for each frame; each stream in a sequential port, the sum in an interleaved one. A stream with no rate goes as fast as it can, so it is over any limit. The TCP connections of a scenario (`astf`) are refused with any limit, with the issue `rate_unknown`, because nobody knows how much TCP will send: only an `admin` can run them, with `override_limits`.
  - **Bursts:** it limits the average, and each burst, which goes as fast as the port can, to what fits in one second at the limit, as if all its frames were the longest of the stream. In an interleaved port, all its bursts together, and one frame of each stream of packets: they all start at once.
  - **Several lengths:** it counts their mean, or that of the frames that drone repeats if it is longer. If the lengths go up or down in order and take more than a second to start over, it counts the longest one: the stream goes on with those for seconds or minutes. Of a list of lengths that takes more than a second to start over, it counts the second with the most bytes.
  - **An interleaved port is counted as drone sends it.** It repeats one turn, which can hold up to twice what a slow stream asks for; `exact_rates` keeps it within 1 %.
- **For a guarantee, set `Safety/` in drone too** ([SAFETY.md](SAFETY.md)): it counts frames, limits the destinations, which the Controller does not, and holds for every client.

### If something breaks, the traffic stops

- **A job runs only with the ports it sends on reserved** ([SAFETY.md](SAFETY.md)). If the Controller dies or the network fails, drone stops them when the lease ends, 30 s at most. A drone of 1.3.0 has no leases: the job fails with `leases_unsupported` before it changes anything. Such a drone still works with the GUI and `ostinato-cli`.
- When the Controller starts again, what was running is `lost`. Until the old lease ends, a job on the same ports fails with `port_leased`.
- **When the Controller closes** it stops all the jobs at once and waits 10 s for them all. It cuts those that are left, which end as `lost`, and drone stops them within 30 s.
- **`stop` with a drone that does not answer:** the others stop within 10 s. Several drones that do not answer add up, some 5 s each.
- **`stop` while the lists are built can take minutes** if they are long. Nothing is being sent then, and nothing is sent afterwards.
- `stop` also works when the audit log or the database cannot be written.

### The files

`jobs/<id>/` in the data folder has `scenario.json`, as it came, and `report.json`. If the report does not fit in an answer (768 KiB), `summary.json` is the same without the counters of each stream, and it is what the API gives, with a warning; the whole one is in the folder, unless it is over 16 MiB: then only the summary is kept. A job that sent nothing has no report. `start` checks the SHA-256 of `scenario.json`, and does not run one that was changed (409 `scenario_changed`).

### Live events

`ws://127.0.0.1:7880/api/v1/jobs/<id>/events` (`wss://` with TLS) tells a program what happens to a job, without asking again and again. The key goes in the `Authorization` header, as in any other request: a client that cannot set it, as the page of a browser, cannot watch.

Each message is a text with one JSON object:

```json
{"time": "2026-12-31T10:00:00.000Z", "type": "state", "data": {"id": "...", "state": "running"}}
{"time": "2026-12-31T10:00:01.000Z", "type": "stats", "data": {"ports": []}}
```

- **`state`:** `data` is the job, as `GET /jobs/{id}` gives it. The first message is always the state now, and another one comes with each change.
- **`stats`:** the counters of `GET /jobs/{id}/stats`, about once a second while it sends. They are totals since the start.
- **Nothing is kept for who was not there.** After a cut, connect again: the first message says how the job is, and the next counters include what was missed. A chart has a gap.
- **Who reads slowly gets fewer counters**, never old ones, and does not slow down the others nor a `stop`.
- What the client sends is ignored. A message of more than 1 KiB closes the connection with 1009.
- The Controller sends a ping every 15 s, and any WebSocket library answers it alone. Without an answer the connection is cut in 45 s.

How it ends:

| Code and reason | |
|---|---|
| 1000 `ended` | the job ended; its last state came before. Also at once for a job that had ended |
| 1000 `deleted` | an `admin` deleted the job |
| 1008 `key_not_valid` | the key was revoked or expired: it is noticed in a second or two |
| 1001 `closing` | the Controller is closing. It may not arrive, and then the connection is just cut |
| 1011 `internal` | the database could not be read |

**A WebSocket that is refused gets no JSON**, only the first line of the answer, with the code of the error in it: `HTTP/1.1 401 unauthorized`, `404 not_found`, `429 too_many_listeners`, and `400 bad_request` on a route that is not a WebSocket, where nothing is run.

**32 connections can watch at once**, all the jobs together. They count among the 64 connections, and the other half is for the rest of the requests, as a `stop`. When the Controller listens beyond the local computer, 8 of the 16 connections of one address can watch, for the same reason: behind a proxy or a NAT everybody has the same one.

## Limits

| | |
|---|---|
| Connections | 64 |
| Of them, watching live events | 32, and 8 of the 16 of one address |
| Body | the largest that a route takes, today 1 MiB (a scenario), and 4 MiB at most |
| Headers | 16 KiB |
| URL | 8 KiB |
| Time to send a whole request | 30 s |
| Time without a request, or without reading an answer | 15 s |
| Time to finish the TLS handshake | 5 s, and as many at once as connections |
| Answers a client has not read | 1 MiB, then its connection is closed |
| Time of each key to check scenarios | 1 s, and it comes back at a fifth of the time that passes |
| From one address, **only when it listens beyond the local computer** | 16 connections and 50 requests a second |

- On `127.0.0.1` and `::1` there is no limit for each address, because all the programs of the computer share it, and so does everything that comes through a proxy. **A program of the same computer that takes the 64 places keeps the others out.**
- **A body of more than 8 KiB is received only with a valid key.** Without one, 64 connections make the Controller hold 7 MiB, or 21 with TLS (measured). With one, Qt keeps about three times the body, today 1 MiB at most.
- To check a scenario of 1 MiB takes up to some 0.6 s and 90 MiB (measured), and the other requests wait, `stop` too. **So each key has a credit of 1 s for `validate`, `POST /jobs` and `start`,** which reads the scenario again; without it they are a 429 `check_later`. **`stop` spends none and is never refused.** Right after a scenario of the worst kind is made, its `start` may have to wait a second or two.
- The credit is of each key: several keys that ask for checks all the time add up. Revoke them with `key revoke`. To stop the traffic without the API, use the GUI: stopping a port of drone asks nobody. The jobs that run do not notice.
- Many addresses at once can take the 64 places. For more than a trusted network, use the proxy below.

## Beyond this computer

**The recommended way is a reverse proxy on the same computer** (nginx, Caddy) with its own TLS and limits, and the Controller on `127.0.0.1`, where nobody can reach it without the proxy. Qt says of its HTTP server that it is not hardened against attacks from the network, and not to put it on the Internet.

For the live events, nginx has to pass the WebSocket on: `proxy_http_version 1.1`, `proxy_set_header Upgrade $http_upgrade` and `proxy_set_header Connection "upgrade"` in their route. This has not been tested here with a proxy.

A proxy on another computer counts as one address, and stays at its 16 connections.

Without a proxy, in a network you trust: an address in `Server/Address` and a certificate in `Server/TlsCertificate`.

## The data

`Storage/Folder` holds:

| | |
|---|---|
| `controller.db` | SQLite: the keys (their SHA-256, role, label and dates) and the agents, **with the tokens of the drones in clear text**, and the jobs. A token that is changed or removed does not stay in the file. A database of a newer version is not opened |
| `jobs/` | a folder for each job, with its scenario and its report. Deleting the job deletes the files it made there, and the folder if nothing else is in it |
| `audit/` | the log of `serve`: `opened` when it started, `closed` when it stopped, each key it refused, with the reason and the address, `agent_add`, `agent_change`, `agent_remove`, `lease_requested`, `job_created`, `job_started` and `job_deleted`, written **before** each of them is done, with the id of the key that asked, and `lease_ended`, `job_stop_requested` and `job_ended` |
| `audit-keys/` | the log of `key create` and `key revoke`, written **before** each of them is done |

- **Only the user of the Controller can read it. With a folder that others can reach it does not start**, nor do the `key` commands. On Windows it looks at the owner and the permissions of the folder and of `controller.db`: only the user, the administrators and SYSTEM may be there. Let the Controller make the folder, or take the others out of its permissions.
- On Windows, the folder that the Controller makes leaves out the administrators and SYSTEM too: a backup program has to use its backup privilege, and an administrator has to take ownership.
- The audit log is always on; if it cannot be opened, the Controller does not start. It is the one of drone, and what it is good for is in [SAFETY.md](SAFETY.md). `ostinato-cli audit verify <folder>` checks each of the two folders.
- **The entries of a job** have the key, the SHA-256 of the scenario, the drones and ports, whether it goes over the limits, and how it ended. If `job_started` cannot be written, the job does not start (503). Each one has its `job_ended`, also after the Controller died: it is written when it starts again, as `lost` and with the code `found_at_start`. If the database could not be written when the job ended there are two, and the first one is right. If the log cannot be written when a job ends, the traffic stops all the same and the program says it on the standard error.
- **The entries of a lease** have the key and the port. If `lease_requested` cannot be written, drone is not asked (503). Each one has its `lease_ended`, with `released`, `failed` or `lost`, a code, and who released it; but not if the Controller died, because no file remembers the leases. Renewals are not written.
- Refused keys are at most 60 entries a minute, with a count of the rest. No key, nor its SHA-256, nor the token or the pin of a drone, nor the id that drone gives a lease, is ever in the log.
- Another program that runs as the same user can read all of it.

## What it does not do

- Wrong keys do not make anybody wait, as wrong tokens do in drone: a person may choose a token, and nobody guesses 32 random bytes. On `127.0.0.1` one program with an expired key would keep the others out.
- Keys cannot be managed through the API, only with the `key` commands.
- It does not install itself as a service of Windows or of systemd.
