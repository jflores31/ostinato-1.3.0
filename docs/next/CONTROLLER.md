# ostinato-controller

An optional program with a REST API for programs that use Ostinato. The GUI, `ostinato-cli` and drone work without it. The reasons are in [ADR-0006](ADR-0006-controller.md); what it protects from is in [SECURITY_MODEL.md](SECURITY_MODEL.md).

**What it does today (OST-502b, OST-503):** it lets a client in with a key, checks the role of the key, and knows a list of drones: whether each one answers, its ports and what it can do. It does not send any traffic yet: jobs arrive with OST-504a and live events with OST-504b.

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
| `Storage/Folder` | the local data folder of the user | the database and the audit log; a relative one is next to `controller.ini` |

With a key it does not know, a value that is not valid or a file it cannot read, the Controller does not start, and says which one.

## Keys and roles

| Role | May |
|---|---|
| `viewer` | read |
| `operator` | also run jobs (OST-504a) |
| `admin` | also add, change and remove agents |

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

Every error has the same shape:

```json
{"error": {"code": "unauthorized", "message": "...", "issues": []}}
```

- **401** is the same answer for a key that is missing, malformed, unknown, expired or revoked. Which of them it was is in the audit log.
- 403: the role of the key is not enough. 404: there is no such route, or no such agent. 405: the route has other methods, in `Allow`. 413: the body is too large for that route.
- **Some errors come from Qt before the request reaches the Controller, without that body:** 413, 414 and 431 for a request over the limits below, and 429 for too many connections or requests.
- **411:** a body needs `Content-Length`. `Transfer-Encoding: chunked` is not taken: Qt puts no limit to the number of chunks, and reads what may come after the last one as another request. 400: also a line of the headers that ends without a CR. Neither has a body, and a client that goes on sending may see only that the connection was closed.
- A proxy in front has to send `Content-Length`: nginx does, unless `proxy_request_buffering` is `off`.
- **500 `answer_too_large`:** no answer is over 768 KiB. 503 `audit_unavailable`: the audit log could not be written, and nothing was changed.
- There is no CORS: a browser page is not a client of this API.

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

## Limits

| | |
|---|---|
| Connections | 64 |
| Body | the largest that a route takes, today 8 KiB, and 4 MiB at most |
| Headers | 16 KiB |
| URL | 8 KiB |
| Time to send a whole request | 30 s |
| Time without a request, or without reading an answer | 15 s |
| Time to finish the TLS handshake | 5 s, and as many at once as connections |
| Answers a client has not read | 1 MiB, then its connection is closed |
| From one address, **only when it listens beyond the local computer** | 16 connections and 50 requests a second |

- On `127.0.0.1` and `::1` there is no limit for each address, because all the programs of the computer share it, and so does everything that comes through a proxy. **A program of the same computer that takes the 64 places keeps the others out.**
- Qt receives the body before the key can be looked at, and keeps some 12 MB for one of 4 MiB (measured). So a body is received only up to the largest one a route takes, today 8 KiB. **With a route of 4 MiB, somebody without a key could make the Controller hold about 800 MB for 30 s**, in 64 connections.
- Many addresses at once can take the 64 places. For more than a trusted network, use the proxy below.

## Beyond this computer

**The recommended way is a reverse proxy on the same computer** (nginx, Caddy) with its own TLS and limits, and the Controller on `127.0.0.1`, where nobody can reach it without the proxy. Qt says of its HTTP server that it is not hardened against attacks from the network, and not to put it on the Internet.

A proxy on another computer counts as one address, and stays at its 16 connections.

Without a proxy, in a network you trust: an address in `Server/Address` and a certificate in `Server/TlsCertificate`.

## The data

`Storage/Folder` holds:

| | |
|---|---|
| `controller.db` | SQLite: the keys (their SHA-256, role, label and dates) and the agents, **with the tokens of the drones in clear text**. A token that is changed or removed does not stay in the file. A database of a newer version is not opened |
| `audit/` | the log of `serve`: `opened` when it started, `closed` when it stopped, each key it refused, with the reason and the address, and `agent_add`, `agent_change` and `agent_remove`, written **before** each of them is done, with the id of the key that asked |
| `audit-keys/` | the log of `key create` and `key revoke`, written **before** each of them is done |

- **Only the user of the Controller can read it. With a folder that others can reach it does not start**, nor do the `key` commands. On Windows it looks at the owner and the permissions of the folder and of `controller.db`: only the user, the administrators and SYSTEM may be there. Let the Controller make the folder, or take the others out of its permissions.
- On Windows, the folder that the Controller makes leaves out the administrators and SYSTEM too: a backup program has to use its backup privilege, and an administrator has to take ownership.
- The audit log is always on; if it cannot be opened, the Controller does not start. It is the one of drone, and what it is good for is in [SAFETY.md](SAFETY.md). `ostinato-cli audit verify <folder>` checks each of the two folders.
- Refused keys are at most 60 entries a minute, with a count of the rest. No key, nor its SHA-256, nor the token or the pin of a drone, is ever in the log.
- Another program that runs as the same user can read all of it.

## What it does not do

- Wrong keys do not make anybody wait, as wrong tokens do in drone: a person may choose a token, and nobody guesses 32 random bytes. On `127.0.0.1` one program with an expired key would keep the others out.
- Keys cannot be managed through the API, only with the `key` commands.
- It does not install itself as a service of Windows or of systemd.
