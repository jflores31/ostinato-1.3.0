# ADR-0006: Controller, storage, port leases and API keys

Status: Phase 4 (OST-501), base commit `66d019a`, 2026-12-24.

- **State:** Accepted. OST-505 and OST-507a to OST-507c implement the part of drone; OST-502b to OST-505b the controller.
- **Date:** 2026-12-24.
- **Decided by:** the project owner, on the orchestrator's proposal (OST-501). The owner's answer, for this ADR and the brief of OST-505: "apruebo el ADR-0006 y el plan de OST-505".
- **Requirements:** AUT-001, AUT-004 to AUT-007 and SEC-001 to SEC-006 of the Master Plan v1.8, with its sections 31.2 and 31.3.

Evidence tags: **[observed]** checked in this repository or in the installed Qt kit; **[documented]** from the Qt documentation; **[not verified]**.

## Context

Today every client talks to drone directly, and drone does not tell them apart:

- **Two clients can use the same port at once.** Any connection may change the streams of a port, start it or stop it. Nothing says who has it. **[observed]** `server/myservice.cpp`
- **A client that dies leaves its traffic running.** drone sends until somebody stops it. **[observed]** The connection only ends its own thread (`rpc/rpcserver.cpp:63-92`).
- **One token, no roles.** Whoever has it can do everything (ADR-0003).
- **There is no API for programs.** `ostinato-cli` runs one scenario and exits; it keeps nothing between two runs.

The Master Plan asks for a REST API with jobs, roles, an agent registry and live events, and for traffic that stops when its controller is lost.

## Decision

1. **The controller is a separate and optional program, `ostinato-controller`.**
   - It speaks the RPC of drone, as the GUI and the CLI do, and never opens a network card. On Linux it refuses to start as root (SEC-003).
   - It listens on `127.0.0.1` unless `controller.ini` says otherwise. With any address that is not local and no TLS certificate, it does not start.
   - The GUI, the CLI and drone work without it, as today.
   - Why not in drone: drone is the program that usually runs with more rights, and a web server is the part most exposed to hostile input.
2. **Leases live in drone** (AUT-005), because every client goes through it. The controller only asks for them.
   - **Optional.** A port without a lease works as today. With one, only the connection that holds it may configure the port or send on it. Reading and capturing are always allowed, and so is **stopping**: an emergency stop asks nobody.
   - **The lease is the watchdog** (SEC-006). It lasts from 5 s to 5 min, 30 s by default. Every call of its owner starts the term again. If the owner goes silent, drone stops the traffic of its ports, and the capture if the owner started it. So the traffic of a dead controller, or of one cut off from the network, stops without anybody's help.
   - **A client that loses its lease does not become a client without one.** Its writes to those ports fail with `lease_expired` until it asks for another; otherwise a start that arrives late would send with no watchdog.
   - **The lease id is a secret of 16 random bytes.** Whoever presents it from another connection takes the lease over, so a reconnection does not lose it. It never goes to a log, to `PortState` or to the REST API, which has ids of its own.
   - **Recovery.** A forgotten client could renew for ever. Any client that drone accepts can break a lease on purpose (`take_away`): the traffic stops, the owner gets `lease_expired` in its next write or renewal, and the audit log says who did it. Reading does not ask, so a client that only polls would take that stop for a normal end: clients renew every third of the term, and once more before they accept a result.
   - **A port that is transmitting without a lease cannot be leased** (`port_busy`); otherwise the lease would stop, when it expired, traffic that was never of its owner. A port with a capture in course can.
   - **A port that is being stopped belongs to nobody** until the stop has ended; otherwise drone could stop the traffic that a new owner has just started.
   - **`ostinato-cli run` takes a lease** on the ports that send, when drone has leases. The ports that only receive stay free. Killing the CLI then stops the traffic within 30 s; today it goes on until the streams end.
   - **What it does not do:** a lease puts clients that cooperate in order. It does not protect from an authenticated and hostile one, because drone has no roles.
3. **Storage: SQLite through Qt SQL**, in one file of the data folder of the user that runs the controller, readable by that user only.
   - Tables: `meta`, `keys`, `agents` and, from OST-504a, the one of the jobs. The scenario and the report of a job are files in `jobs/<uuid>/`, with fixed names, so no text of a request ever becomes a path. The live events are not kept (changed in OST-505b): the first message is the state now, and the counters are totals.
   - `meta` holds the version of the schema. The controller does not open a newer one, and copies the file before it migrates an older one.
   - The driver comes with the Qt kit in use **[observed]** (`plugins/sqldrivers/qsqlite.dll`); only that one is installed.
4. **Nothing is deleted on its own.** When the data folder is over `Storage/MaxBytes` (2 GiB by default), new jobs are refused with `storage_full`, and an `admin` deletes the jobs that are no longer needed.
5. **API keys with a role** (AUT-007).
   - A key is `ostk_` and 32 random bytes in base64url. The database keeps its SHA-256, role, label, expiry date and revocation. A slow hash adds nothing to 256 random bits: it is for passwords that a person chose.
   - Roles: `viewer` reads, `operator` runs jobs, `admin` registers agents, deletes jobs and overrides limits.
   - `ostinato-controller key create` writes the key once and it cannot be shown again. A key is rotated by creating another one and revoking the first.
   - It travels only in `Authorization: Bearer`, never in a URL. There is no CORS: a browser is not a client of this API.
6. **Credentials of the agents.** The token of each drone and the fingerprint of its certificate are in the database, **in clear**: the controller has to send the token. File permissions protect them, and the API never returns them. The token goes only to a local address, or over TLS with a pinned fingerprint. The system key store (ADR-0003, improvement 6) stays postponed: on Linux it needs another dependency.
7. **REST** (section 31.3): `/api/v1`, JSON, and one shape of error, `{"error": {"code", "message", "issues"}}`.
   - 422 for what an engine cannot do, with the issues of `validateStreams()`; 409 for a port that another job of the same controller uses; `Idempotency-Key` when a job is created. A port that somebody else holds is known only when drone is asked, and no route waits for a drone: the job then ends `failed` with `port_leased` and the owner (changed in OST-504a).
   - `openapi.json` is written by hand, and a test compares it with the table of routes in both directions.
   - The server is **Qt HTTP Server** and the live events are **Qt WebSockets**, both of the Qt version in use: the only new dependencies of the phase. Qt says not to expose that server to the internet directly **[documented]** ("Qt HTTP Server Security Considerations"). Hence decision 1, and a reverse proxy in front for anything beyond the local network.
   - The connection, rate and size limits of the server are set by hand, because those of Qt are off or high by default **[documented]**. Those of connections are the Controller's own: Qt 6.12.1 never takes one that asked for a WebSocket off its count **[observed]** (changed before OST-505b). The limit per address has to be off behind a proxy, where every connection comes from the same one **[documented]**. It is not a setting (changed in OST-502b): it applies only when the controller listens beyond the local computer, and the proxy goes on the same one. Qt documents a timeout for idle connections only; whether it cuts a request that arrives byte by byte is **[not verified]**, and OST-502b starts with that test.
8. **Limits of traffic** (SEC-001, SEC-002). drone has them **off** by default, so that today's sessions keep working. The jobs of the controller have them **on**: 1 Gbit/s per port and one hour per job. Overriding them takes the `admin` role and is written to the audit log. The controller counts what the scenario asks for, drone counts the frames it built: only the limits of drone are a guarantee of what leaves (OST-504a).
   - A job needs a drone with leases: nothing would stop the traffic of a 1.3.0 one if the controller died (OST-504a).
   - A lease that is asked for through the API is renewed by who asked for it, not by the controller: a client that dies does not keep the port. A job uses the leases of the key that starts it and gives them back (OST-504c).
   - A limit of rate is that of the average and that of what goes out together: one second of it at most (OST-504c).
9. **Audit log** (SEC-005): JSON lines, each one with the SHA-256 of the line before.
   - It shows damage and careless edits. **It does not stop whoever can write to the folder**, who can compute the whole chain again or cut its end. An HMAC would not either: the key would have to be readable by the user that writes the log.
   - What does help is the last hash kept somewhere else: `ostinato-cli audit verify --contains <hash>` says whether that entry is still in the chain.
   - In drone it is optional; when it is on and cannot be written, drone does not send. In the controller it is always on.

## Alternatives considered

| Alternative | Why not |
|---|---|
| The API inside drone | one program less, but a web server in the process with access to the network cards |
| Leases in the controller only | the GUI and the CLI would not see them, and nothing would stop the traffic of a controller that dies |
| Stop when the connection closes, instead of a lease | TCP may take minutes to notice a peer that is gone, and every short cut of the network would stop the traffic |
| Our own HTTP server | no download, but a parser of hostile input to write and maintain |
| cpp-httplib, or Rust with axum | another dependency with its own TLS and threads, for what a module of the same Qt already does |
| PostgreSQL | a server to install and administer, for one user and a few tables |
| Users with passwords, OAuth or JWT | more code and more to administer than a laboratory needs; the table of roles stays the same if they arrive later |
| Mutual TLS | certificates to issue and renew for every client; the bearer key over TLS gives the same roles |
| Server-sent events instead of WebSocket | AUT-006 names WebSocket and asks for a heartbeat and backpressure |
| An HMAC in the audit log | see decision 9 |

## Consequences

- **Compatibility.** Leases are bit 2 of `rpc_features` and two calls at the end of `OstService`. A 1.3.0 client, a 1.3.0 drone and python-ostinato see the frames of today. A client without the bit can still be refused on a leased port: it gets the kind of error that drone already gives for a port it cannot change.
- **Two programs to run** for whoever wants the API, and one more file with secrets, the database of the controller.
- **No scheduler.** A job that finds its port taken fails; it does not wait for it.
- **The controller has no high availability.** If it dies, its traffic stops, and on the next start its running jobs are `lost`.
- **Same-user attacks stay out of scope:** a program that runs as the user of the controller reads its database, as it reads `drone.ini` today.

## Tests that the implementation must bring

- **Leases** (OST-505): all ports or none, expiry while a start is in progress leaves no traffic, takeover after a reconnection, `take_away` tells the owner, a new owner is not stopped by the old expiry, a port that is transmitting is not leased, a client that loses its lease does not report success, one row per write call, and a 1.3.0 client sees the frames of today.
- **Controller** (OST-502b): every route has a role, roles against routes, no start with a remote address and no TLS, no start as root, no key in the log or the database, and a drip-fed request is cut.
- **Jobs** (OST-504a): killing the controller stops the traffic, two jobs of the controller on one port give a 409, a drone that stops answering does not delay the stop of the others, and a restart marks the running jobs `lost`.
- **Audit log** (OST-507b): a changed, missing or repeated line is found, a rewritten chain loses the saved hash, and no token is ever written.
