# ADR-0003: optional shared token on the drone RPC

Status: Phase 1 (OST-018), base commit 88b3fd4, 2026-12-06.

- **State:** Accepted, with pending improvements 1 and 2 taken into OST-018 (Decision 8 and 9).
- **Date:** 2026-12-06.
- **Decided by:** the project owner, on the orchestrator's proposal (OST-018). The owner's answer: "Si con las mejoras".

Evidence tags: **[observed]** checked in this repository; **[documented]** from the Plan Maestro or the Qt documentation; **[not verified]**.

## Context

Whoever reaches drone's TCP port controls it: they can start traffic on any port, capture, and read captures. **[observed]** `docs/next/SECURITY_MODEL.md:26` and `:45`; `server/myservice.cpp` checks nothing.
- Since OST-015 the drone started by the GUI listens only on 127.0.0.1 (`client/mainwindow.cpp:103`). Every local user of the machine can still reach it.
- A drone started by hand listens on all interfaces when neither `-a` nor `RpcServer/Address` is given (`server/rpclisten.h:33-36`).

The only request accepted before the version check is `checkVersion` (`rpc/rpcconn.cpp:332-339`). Today it carries only `version` and `client_name` (`common/protocol.proto:24-27`).
- On a version mismatch, drone answers `kIncompatible` with a note and closes the connection (`server/myservice.cpp:824-828`, `rpc/rpcconn.cpp:202-204`).
- The connection is marked "compatible" after any `checkVersion` reply, whatever the result (`rpc/rpcconn.cpp:197-200`). The close is what stops it being used.

TLS belongs to the new RPC layer of stage S3 (OST-301/303). Roles and leases belong to Phase 4 (AUT-007).

## Decision

Add an **optional shared token**, checked in `checkVersion`, now. It is off by default, so drone behaves as upstream until a token is set.

1. **Wire.** Both fields are proto2 `optional`, which keeps the wire compatible both ways (see Consequences).
   - `common/protocol.proto`: `optional string auth_token = 3;` in `VersionInfo`.
   - `optional bool auth_failed = 3;` in `VersionCompatibility`.
   - A new `Compatibility` enum value is not used: in proto2 an unknown enum value in a `required` field makes an old client fail to parse the reply.
2. **drone.** The token is the key `RpcServer/Token` in `drone.ini` (`server/drone_main.cpp:106-117`).
   - Empty or absent means no authentication, as today.
   - A token shorter than 16 characters makes drone fail to start with a message on stderr, as an invalid address does since OST-015.
   - There is no command-line option, because a command line is visible in the process list.
   - When a token is set, drone prints one line at startup saying so, without the token.
3. **Check.** `MyService::checkVersion` checks the token **before** the version, so a client without the token learns nothing more.
   - It compares SHA-256 digests (`QCryptographicHash`) of the two UTF-8 strings in constant time: the time does not depend on where they differ, nor on their lengths. The function is `bool rpcTokenMatches(const QByteArray &expected, const QByteArray &given)`, in a new header `rpc/rpctoken.h`.
   - A missing token and a wrong one get the same reply: `kIncompatible`, `auth_failed = true`, the note "Authentication required: the token is missing or wrong", and `TriggerDisconnect()`. These are the same mechanics as a version mismatch.
   - drone writes to stderr which client it refused at the version check and why, never the token. The line comes from the connection (`rpc/rpcconn.cpp`), the only place that knows the client's address.
4. **Logs.** No log shows the token. The debug dumps of requests print the `checkVersion` request with `auth_token` replaced by `<redacted>`:
   - drone: `rpc/rpcconn.cpp:402-409`;
   - client: `rpc/pbrpcchannel.cpp:204`, `:222`, `:251` and `:466`.
5. **GUI.**
   - `PortGroup` sends the token of its `host:port` in `checkVersion` (`client/portgroup.cpp:184-186`).
   - On `auth_failed` the GUI asks for the token instead of showing the "incompatible version" box (`client/portgroup.cpp:212-234`). The dialog has a password field and a "Remember the token for this drone" check box, unchecked by default. OK stays disabled while the field is empty.
     - OK reconnects with the new token.
     - Cancel leaves the port group disconnected, as an incompatible drone is today.
   - A remembered token goes into the GUI settings, under the group `RpcTokens` and the key `<host>:<port>`. The settings are `ostinato.ini` in portable mode, otherwise the user's registry (`client/main.cpp:109-114`).
   - A wrong remembered token makes the prompt appear again. Answering it without "Remember" removes the remembered token. There is no other new UI in OST-018.
   - The token entered stays in memory for that port group, so a reconnection during the same run does not ask again.
6. **Sessions.** The token is **not** written to `.ossn` files.
   - A session keeps `server_name` and `server_port` only (`common/fileformat.proto:46-51`, `client/portswindow.cpp:252-255`).
   - On opening a session, each port group uses the remembered token of its `host:port`, or prompts.
7. **Local drone.** The drone started by the GUI gets no automatic token in OST-018. If its `drone.ini` sets one, the GUI prompts for `127.0.0.1:7878` like for any other drone.
   - **Done in OST-021 (pending improvement 3):** the GUI makes a random token (32 bytes from the system generator, 64 hexadecimal characters) at each start and puts it in the environment of the drone it starts, in `OSTINATO_DRONE_TOKEN`, never in its own environment and never on the command line. drone takes it in `main()` and removes it from its environment before anything can start a child process. It accepts it and `RpcServer/Token` at the same time (any of them, in constant time). `LocalDrone/AutomaticToken=false` in the GUI settings turns it off.
   - The GUI keeps it, and the tokens typed in this run, in memory only (`RpcTokenMemory`): a port group sends the typed one, else the automatic one, else the remembered one. The port group recreated when a session opens keeps using it.
   - Limit: with two GUIs at once only the first starts its drone; the second asks for the token of that drone in the dialog.
8. **Invalid version (pending improvement 1).** A `checkVersion` whose version cannot be read still fails the call, as today (`server/myservice.cpp:834-836`). From now on it also triggers the disconnect, as a version mismatch does. This holds with or without a token.
9. **One prompt at a time (pending improvement 2).** The GUI never shows two token prompts at once. While one is open, the other port groups that need a token wait in a queue. Each is asked for in turn once the open prompt is answered.

## Alternatives considered

| Alternative | Why it was rejected or postponed |
|---|---|
| Wait for TLS (S3) and add nothing now | Leaves every drone open until the RPC rewrite, which is not scheduled yet. The token stays useful with TLS: TLS hides it, and the token authenticates the client (unless client certificates replace it). |
| TLS now (`QSslSocket`) | It needs certificates and a way to hand them out, plus changes to the socket type in `PbRpcChannel` and `RpcConnection`. That is the S3 design (OST-301/303), not a Phase 1 task. |
| Challenge-response (HMAC over a nonce, so the token never travels) | It needs an extra round trip or a drone-first message, so the protocol changes more. Without TLS, someone who can read the traffic can take over the authenticated TCP session anyway, so the gain is small. Reconsider with S3. |
| Windows Credential Manager for the GUI's token | On Windows it is a system API (`CredWriteW`), not a new library. Linux would need libsecret or QtKeychain, a new dependency in the build and in CI. The token travels in clear on the wire anyway, so a stronger store does not buy much yet. **[not verified]** no prototype was built. |
| Token in the `.ossn` session | Sessions are files that people share. A secret inside them leaks with the file. |
| `-t <token>` on drone's command line | A command line is visible in the process list. On Linux `/proc/<pid>/cmdline` is world-readable. |
| An IP allowlist instead of a token | It does not tell apart the local users of one machine, and an address can be spoofed on a LAN. It is a separate item (SEC-002, Phase 4). |
| A new enum value `kAuthRequired` | An old client would fail to parse the reply (see Decision 1). With `auth_failed`, an old client sees an ordinary `kIncompatible` with a readable note. |

## Consequences

### Positive
- A drone started by hand on a network can be limited to the people who know the token. So can the drone on a machine shared by several users.
- The wire stays compatible both ways:
  - a 1.3.0 client, or a new client without a token, works with a drone without a token;
  - a client with a token works with an old drone, which ignores field 3;
  - an old client talking to a drone with a token gets `kIncompatible` and the readable note.
- The change is small and can be tested offline: one header, the `checkVersion` check, the GUI prompt and the log redaction.

### Negative
- **The token travels in clear.** It protects against whoever reaches the port, not against whoever can read the traffic or take over the TCP session.
  - On the machine itself, a user who can capture on the Npcap loopback adapter can read it. **[not verified]** whether Npcap restricts loopback capture to administrators depends on an install option.
  - drone's own captures of the loopback port record the RPC traffic, tokens included.
  - The README and `SECURITY_MODEL.md` must say this plainly.
- The token is plain text in `drone.ini` and in the GUI settings (the registry under the user's key, or `ostinato.ini`), protected only by the file or registry permissions.
- A client outside the repository, such as python-ostinato (only referred to in `server/myservice.cpp:821-822`), must send field 3 to talk to a drone with a token.
- The prompt is the only way to change a remembered token. To forget one, answer the prompt without "Remember", or edit the settings.

### Risks
- There was no rate limit (SEC-001), so tokens could be tried online; since OST-507c an address that sends a wrong one waits (improvement 4). The 16-character minimum and the closed connection after each failure also make that slow. A random token is recommended (the README gives a command to generate one).
- A wrong token used to look like a version problem. `auth_failed` and the prompt keep the two cases apart, and a test covers it.
- `SECURITY_MODEL.md` has two stale citations, to fix in the same change: `:27` (the gate is now at `rpc/rpcconn.cpp:332-339`) and `:46` (`rpc/pbrpcchannel.cpp:77` no longer creates the socket).

## Pending improvements (not decided by this ADR)

Recorded on 2026-12-06 at the owner's request, before approval. The owner accepted improvements 1 and 2 into OST-018 (Decision 8 and 9). The rest wait for the task named; the master plan records where each one goes (OST-021, OST-022, OST-020, OST-301/303 and OST-507).

| # | Improvement | Why | Proposed for |
|---|---|---|---|
| 1 | Close the connection when `checkVersion` gets an invalid version too. Today `server/myservice.cpp:834-836` fails the call without `TriggerDisconnect()`. | Without a token, a client can retry `checkVersion` without limit. With a token, the check comes first and already closes. | OST-018 (accepted) |
| 2 | One token prompt at a time. When a session opens several port groups that need a token, the prompts wait in a queue instead of stacking modal dialogs. | Decision 5 would otherwise open one modal dialog per port group at once. | OST-018 (accepted) |
| 3 | An automatic token for the GUI's own drone. The GUI makes a random token at each start and hands it to drone through an environment variable, not the command line. | Protects a machine shared by several users without any setup. | Done in OST-021 |
| 4 | A pause after a failed authentication from the same address, growing with each failure. | Slows down online guessing (SEC-001). | Done in OST-507c: 1, 2, 4... 60 s, the right token included; a missing token does not count ([SAFETY.md](SAFETY.md)) |
| 5 | "Set token..." and "Forget token" in the port group menu. | Today the only way to change a token is the prompt, or editing the settings. | Done in OST-021 (they never connect or disconnect: the token is used from the next connection) |
| 6 | Keep the GUI's token in the system key store: Credential Manager on Windows, libsecret on Linux. | Stronger than plain text in the registry or `ostinato.ini`. It needs a Linux dependency. | Phase 4 (SEC-001, SEC-005): see [ADR-0004](ADR-0004-rpc-v2.md), decision 8 |
| 7 | TLS, and a challenge-response so the token never travels. | Without them the token travels in clear (see Negative). | TLS: [ADR-0004](ADR-0004-rpc-v2.md), decision 7 (OST-303b). Challenge-response: rejected while TLS covers it (ADR-0004, decision 9) |
| 8 | Accept a second token while the first one is replaced. | Lets the token change without cutting every client at once. | Done in OST-507c: `RpcServer/PreviousToken` |
| 9 | Leave drone's own RPC port out of captures on the loopback adapter. | drone's loopback captures record the RPC traffic, tokens included. | To evaluate; it changes what a capture contains |
| 10 | Record failed authentications in the audit log. | SEC-005. | OST-507b (`auth_failed`, with the address of the client and never the token) |
| 11 | Check the range of `server_port` when opening a session (`client/portswindow.cpp:217`). | The value is cast to `quint16` unchecked. Same code path, but unrelated to the token. | Small task of its own |

## Tests that the implementation must bring (OST-018 brief)

- **`rpcTokenMatches`:** equal strings, different strings, an empty string, and different lengths.
- **drone end to end on `127.0.0.1:0`:**
  - without a token, a client without a token is accepted;
  - with a token, a client without a token and one with a wrong token both get `kIncompatible`, `auth_failed` and a closed connection;
  - the right token is accepted;
  - a 15-character token makes the start fail.
- **Log redaction:** the debug text of a `checkVersion` request does not contain the token.
- **GUI:** `auth_failed` leads to the prompt, not to the incompatible box (logic test, offscreen). The token is not written to a saved session.
