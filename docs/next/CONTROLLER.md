# ostinato-controller

An optional program with a REST API for programs that use Ostinato. The GUI, `ostinato-cli` and drone work without it. The reasons are in [ADR-0006](ADR-0006-controller.md); what it protects from is in [SECURITY_MODEL.md](SECURITY_MODEL.md).

**What it does today (OST-502b):** it lets a client in with a key, checks the role of the key, and answers two routes. It does not talk to any drone yet: agents arrive with OST-503, jobs with OST-504a and live events with OST-504b.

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
| `admin` | also register agents and administer (OST-503) |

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

Every error has the same shape:

```json
{"error": {"code": "unauthorized", "message": "...", "issues": []}}
```

- **401** is the same answer for a key that is missing, malformed, unknown, expired or revoked. Which of them it was is in the audit log.
- 403: the role of the key is not enough. 404: there is no such route. 405: the route has other methods, in `Allow`. 413: the body is too large for that route.
- **Some errors come from Qt before the request reaches the Controller, without that body:** 413, 414 and 431 for a request over the limits below, and 429 for too many connections or requests.
- **411:** a body needs `Content-Length`. `Transfer-Encoding: chunked` is not taken: Qt puts no limit to the number of chunks, and reads what may come after the last one as another request. 400: also a line of the headers that ends without a CR. Neither has a body, and a client that goes on sending may see only that the connection was closed.
- A proxy in front has to send `Content-Length`: nginx does, unless `proxy_request_buffering` is `off`.
- There is no CORS: a browser page is not a client of this API.

## Limits

| | |
|---|---|
| Connections | 64 |
| Body | the largest that a route takes, and 4 MiB at most; no route takes one yet |
| Headers | 16 KiB |
| URL | 8 KiB |
| Time to send a whole request | 30 s |
| Time without a request, or without reading an answer | 15 s |
| Time to finish the TLS handshake | 5 s, and as many at once as connections |
| Answers a client has not read | 1 MiB, then its connection is closed |
| From one address, **only when it listens beyond the local computer** | 16 connections and 50 requests a second |

- On `127.0.0.1` and `::1` there is no limit for each address, because all the programs of the computer share it, and so does everything that comes through a proxy. **A program of the same computer that takes the 64 places keeps the others out.**
- Qt receives the body before the key can be looked at, and keeps some 12 MB for one of 4 MiB (measured). So a body is received only up to the largest one a route takes, and today no route takes any. **With a route of 4 MiB, somebody without a key could make the Controller hold about 800 MB for 30 s**, in 64 connections.
- Many addresses at once can take the 64 places. For more than a trusted network, use the proxy below.

## Beyond this computer

**The recommended way is a reverse proxy on the same computer** (nginx, Caddy) with its own TLS and limits, and the Controller on `127.0.0.1`, where nobody can reach it without the proxy. Qt says of its HTTP server that it is not hardened against attacks from the network, and not to put it on the Internet.

A proxy on another computer counts as one address, and stays at its 16 connections.

Without a proxy, in a network you trust: an address in `Server/Address` and a certificate in `Server/TlsCertificate`.

## The data

`Storage/Folder` holds:

| | |
|---|---|
| `controller.db` | SQLite: the keys (their SHA-256, role, label and dates). A database of a newer version is not opened |
| `audit/` | the log of `serve`: `opened` when it started, `closed` when it stopped, and each key it refused, with the reason and the address |
| `audit-keys/` | the log of `key create` and `key revoke`, written **before** each of them is done |

- **Only the user of the Controller can read it**, on Linux and on Windows, if the Controller made the folder. On Linux it does not start with a folder that others can read. On Windows it warns about a folder that was already there, and uses it with the permissions it has.
- On Windows "only the user" leaves out the administrators and SYSTEM too: a backup program has to use its backup privilege, and an administrator has to take ownership.
- The audit log is always on; if it cannot be opened, the Controller does not start. It is the one of drone, and what it is good for is in [SAFETY.md](SAFETY.md). `ostinato-cli audit verify <folder>` checks each of the two folders.
- Refused keys are at most 60 entries a minute, with a count of the rest. No key, nor its SHA-256, is ever in the log.
- Another program that runs as the same user can read all of it.

## What it does not do

- Wrong keys do not make anybody wait, as wrong tokens do in drone: a person may choose a token, and nobody guesses 32 random bytes. On `127.0.0.1` one program with an expired key would keep the others out.
- Keys cannot be managed through the API, only with the `key` commands.
- It does not install itself as a service of Windows or of systemd.
