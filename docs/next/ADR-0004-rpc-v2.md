# ADR-0004: RPC v2 with call ids, deadlines and optional TLS

Status: Phase S3 (OST-301), base commit `eccbfdd`, 2026-12-17.

- **State:** Accepted. OST-303a implements decisions 1 to 6, OST-303b decision 7.
- **Date:** 2026-12-17.
- **Decided by:** the project owner, on the orchestrator's proposal (OST-301). The owner's answer: "Sí, apruebo".

Evidence tags: **[observed]** checked in this repository; **[prototype]** measured with the prototype described under "Evidence"; **[documented]** from the Qt or protobuf documentation; **[not verified]**.

## Context

The RPC between the GUI (or python-ostinato) and drone is protobuf's generic services over one TCP connection. protobuf 36.2 still generates them (OST-304). **[observed]** `common/protocol.proto:21-22`, `rpc/pbrpcchannel.cpp`, `rpc/rpcconn.cpp`.

- **The frame** has 8 bytes: type u16, method u16 and length u32, big endian. There is no call id. **[observed]** `rpc/pbrpccommon.h:28-39`.
- **The client** sends one call at a time and queues the rest, up to `kMaxPendingRpcCalls = 1000`. **[observed]** `rpc/pbrpcchannel.h:40`, `pbrpcchannel.cpp:186-217`.
  - A reply is accepted when its method matches the pending one (`pbrpcchannel.cpp:299-300`). A late reply of an earlier call of the same method would be taken as the new one's.
- **The deadline** restarts with every byte read or written (`pbrpcchannel.cpp:487`, `:580-584`), so a drone that sends one byte every 29 s keeps a call alive for ever (C10).
- **`done` does not always run.** It never runs when a call ends by a disconnection, a timeout, bad data or the destruction of the channel; the queue is just dropped (C8). **[observed]** `pbrpcchannel.cpp:73-80`, `:108-141`, `:586-602`.
- **`done` runs inside `readyRead`** (`pbrpcchannel.cpp:452`). A modal dialog opened by a `done` stops the channel until it closes (C9).
- **Cancellation does nothing.** `StartCancel()` is empty and `IsCanceled()` is always false. **[observed]** `rpc/pbrpccontroller.h:55-67`.
- **drone serves one request at a time per connection**, each connection in its own `QThread`. A request that arrives while another is pending is refused with an ERROR ("only one RPC allowed at a time"). **[observed]** `rpc/rpcserver.cpp:63-90`, `rpc/rpcconn.cpp:390-398`.
- **Everything travels in clear**, the token of ADR-0003 included (ADR-0003, improvement 7). **[observed]** no `QSslSocket` in the code; `docs/next/SECURITY_MODEL.md:50`.

The wire format and the `.proto` files of 1.3.0 must stay compatible (Plan Maestro §24.3). `tst_compatfixtures` checks the 1.3.0 sessions, streams files and RPC frames byte for byte (OST-302).

## Decision

1. **Generic services stay** while protobuf generates them.
   - If a later version drops them (37.0 deprecates them), the way out is to dispatch on `ServiceDescriptor` with `MessageFactory::generated_factory()` and to write our own stub. The frame and the messages do not change.
2. **v2 is negotiated in `checkVersion`.** The client offers it, drone accepts it.
   - **Wire:** `optional uint32 rpc_features = 4;` in `VersionInfo` (what the client offers) and in `VersionCompatibility` (what drone accepts). Field 4 is free in both. **[observed]** `common/protocol.proto:24-38`.
   - **Bits:** bit 0 is `kRpcFeatureCallId`, the v2 frame. Every other bit is reserved: senders leave it 0, receivers ignore it.
   - **drone's answer** is the bits that the client set and drone supports. Without the field on both sides the connection stays v1, as today.
   - **Who stays v1:** an old client sends no field; an old drone ignores field 4, as proto2 does with unknown fields, and does not answer it; python-ostinato sends no field either.
3. **The v2 frame starts with the frame after the `checkVersion` reply.** `checkVersion` itself, and its reply, always use the v1 frame.
   - **Header:** 12 bytes, big endian: type u16, method u16, length u32, call id u32. The length still excludes the header. The size limits of `rpc/rpcmsglimit.h` do not change.
   - **Ids:** the client numbers its calls from 1 and skips 0 when the counter wraps. RESPONSE, ERROR and BINBLOB carry the id of their request. NOTIFY carries 0.
   - **Ordering:** the client sends nothing between `checkVersion` and its reply. It already waits for the reply before `getPortIdList` (`client/portgroup.cpp:254-264`).
4. **Calls in flight.**
   - **Client:** up to `kMaxCallsInFlight = 8` requests on the wire without waiting for replies. The rest wait in the queue, which keeps its limit of 1000. Each reply is matched by its id.
   - **drone:** serves the requests of a connection in order, one at a time, as today. There is no parallelism in the server.
     - In v2, a request that arrives while another is pending stays in the socket buffer. drone reads it after it has sent the previous reply, instead of refusing it.
     - Every complete request already in the buffer is served, even when no new `readyRead` comes. Today only one is read per `readyRead`, so a second request in the same segment would wait.
     - In v1, the ERROR of today is kept.
     - **The read buffer is bounded.** drone sets the read buffer of each connection (`QAbstractSocket::setReadBufferSize()`) to the largest frame plus its header. With the limit, unread requests stay in the kernel, and TCP pushes back on the client.
     - **drone stops reading requests while it holds more than 1 MiB of replies that it has not sent** (`kMaxUnsentReplyBytes`; it goes on when the socket has written them). The read buffer alone brakes nothing: drone serves a request as soon as it has it, so the replies of a client that never reads them would pile up in Qt's write buffer, which has no limit either. This is a brake on one slow reader, not a rate limit (Phase 4, SEC-001).
   - **An unknown id aborts the connection.** An id is known while its call is in flight, including a cancelled call whose reply has not come yet (decision 6). Any other id aborts, as an unexpected message does today (`pbrpcchannel.cpp:299-306`).
5. **Deadlines (C10).**
   - **The deadline is absolute.** A call must finish by the time it starts plus `max(CallTimeout, request length / kMinBlobRate)`, with `kMinBlobRate = 256 KiB/s`. The call starts when its request is written **or when the call in flight before it ends, whichever is later**: drone serves in order, so only the first call in flight has a deadline, and the eighth does not expire for the seven slow calls ahead of it. `CallTimeout` is the existing `RpcClient/CallTimeout` setting, 30 s by default (`client/settings.h:64-65`).
   - **A reply header can extend it.** When the header of a RESPONSE or a BINBLOB arrives, the deadline becomes the later of the current one and the send time plus `length / kMinBlobRate`. For example, a 1 GiB capture gets 68 min.
   - **Nothing else extends it.** Bytes no longer restart the timer.
   - **When a deadline passes**, the channel aborts the connection and emits `callTimedOut()`, as today. A drone that does not answer within the deadline is stuck, or so is the link. Every call in flight or queued then ends as in decision 6.
6. **`done` runs exactly once (C8, C9).**
   - **When:** every accepted call runs its `done` once:
     - with the reply;
     - with an ERROR;
     - on the deadline;
     - on a disconnection or bad data;
     - on the destruction of the channel;
     - on cancellation.

     Every case but the reply sets `SetFailed()` with the reason ("timed out", "disconnected", "cancelled"...).
   - **How:** `done` runs deferred, through `Qt::QueuedConnection`, after the channel has removed the call from its state. A modal dialog in a `done` therefore no longer stops the next call. Each `done` runs in the order its call ended, possibly inside the event loop of an earlier `done`.
     - The tests `doneThatTearsDownStopsReading`, `resetDuringDoneKeepsTheNewCall` and `longDoneReadsNothingMore` (`tests/tst_pbrpcchannel.cpp`) are rewritten for this. What they protect must still hold: no stale state, and a reset inside a `done` keeps the call made after it.
   - **Cancellation:** `PbRpcController::StartCancel()` cancels a call.
     - A call not yet sent leaves the queue.
     - A call already sent runs its `done` at once, with `SetFailed("cancelled")`. Its id stays in flight until its reply comes, and that reply is dropped. So the in-flight limit stays honest, and a late reply is never taken for another call.
7. **Optional TLS, on the same port.**
   - **drone settings** (in `drone.ini`):
     - `RpcServer/Tls` is `off`, `optional` or `required`; `off` by default.
     - `RpcServer/TlsCertificate` is the path of a PKCS#12 file that holds the certificate and its RSA private key (2048 bits or more), with no passphrase. The file is protected by its permissions, like `drone.ini` with its token.
     - A value other than the three, or a certificate that cannot be read while `Tls` is not `off`, makes drone fail to start with a message on stderr, as a bad token or address does.
     - **Relative path:** a relative `TlsCertificate` is resolved against the folder of the settings file (`drone.ini`), not the working directory. With `Tls` other than `off` the setting is required.
     - **Key check at start:** drone checks that the key is RSA of 2048 bits or more when it loads the file (`loadRpcTlsCertificate()`), so a weak or EC key stops the start instead of failing at the first handshake.
     - **Fingerprint:** SHA-256 of the DER certificate, in upper case hexadecimal separated by `:`, as `openssl x509 -noout -fingerprint -sha256` prints it. drone prints it on stderr at start (`TLS <mode>: certificate SHA-256 fingerprint ...`), and the GUI shows the same text.
     - The plan proposed a PEM certificate and key (`RpcServer/TlsKey`), with an ECDSA P-256 key. Neither works on Windows: Qt's schannel backend loads no PEM key and no EC key, in PEM or in PKCS#12. PKCS#12 with RSA works with schannel and with OpenSSL. **[prototype]**
   - **Detection, by the first byte:**
     - `0x16` starts a TLS handshake record. Any RPC frame, v1 or v2, starts with `0x00`, the high byte of its type.
     - drone creates a `QSslSocket` from the descriptor, `peek()`s the first byte and then calls `startServerEncryption()`, or goes on in clear. Bytes peeked before the handshake reach it intact **[prototype]**. `QSslServer` is not used, because it starts the handshake at once.
     - With `off`, drone does not peek: a TLS client gets the error of an unknown message type, as today.
   - **`required`:** a client in clear gets a v1 ERROR frame, "TLS required by this drone", and the connection is closed. A 1.3.0 GUI shows that text.
   - **Protocol and handshake:**
     - TLS 1.2 or later (`QSsl::TlsV1_2OrLater`). Both backends negotiated TLS 1.3 with `TLS_AES_256_GCM_SHA384` **[prototype]**.
     - A handshake that does not end within 10 s closes the connection. Only the tests change that time (`RpcServer::setTlsHandshakeTimeout()`). Since OST-500b the client has the same limit (`PbRpcChannel::setTlsHandshakeTimeout()`): it reports `SslHandshakeFailedError` and closes, and the GUI connects again as after any other failure.
     - **Write brake:** with TLS, the brake of decision 4 counts `bytesToWrite() + encryptedBytesToWrite()` and also restarts on `encryptedBytesWritten()`: `bytesToWrite()` of a `QSslSocket` only counts what is not encrypted yet. **[documented]** (Qt 6.12, `QSslSocket::encryptedBytesToWrite()`). The brake counts the second term only on an encrypted connection.
   - **GUI:**
     - **Turning TLS on:** "Use TLS" per endpoint, in the port group menu next to "Set token...". It is stored in the QSettings group `RpcTls` with the key `<host>:<port>`, as the tokens are in `RpcTokens` (`client/rpctokenstore.h:31-38`). Port groups live in session files (`client/portswindow.cpp:307-308`), and this setting belongs to this machine, as the token does: the session format does not change.
     - **Pinning:** the client pins the SHA-256 fingerprint of the certificate, in the group `RpcCertificates` with the key `<host>:<port>`.
     - **First use:** there is no pin yet. The client aborts the handshake and shows the fingerprint. If the user trusts it, the client stores it and connects again. It never asks inside `sslErrors()`.
     - **Matching pin:** the client ignores the errors of a self-signed certificate. The check is idempotent, because schannel emits `sslErrors()` twice per handshake **[prototype]**. The pin is checked again on `encrypted()`, so a certificate trusted by the system but different from the pin is refused too.
     - **One queue for both dialogs:** a certificate to trust enters the same prompt queue as the token (`TokenPromptQueue`, unchanged), so the GUI never shows two dialogs at once. "Cancel" is the default button of the certificate dialog: Enter does not trust, and Cancel leaves the port group disconnected.
     - **Different pin:** an error that shows both fingerprints, with no connection. The client never falls back to clear text. "Forget certificate" in the port group menu removes the pin.
     - **"TLS required":** the error tells the user to turn on "Use TLS" for that port group.
     - **The local drone:** the GUI's own drone stays in clear on 127.0.0.1, with the automatic token of OST-021.
   - **Deployment:**
     - **Windows:** the distribution already has `bin/tls/qschannelbackend.dll` and `qcertonlybackend.dll` from windeployqt (`docs/next/DEPENDENCIES.md:15`). No OpenSSL DLL is needed or shipped.
     - **Linux:** Qt's OpenSSL backend loads the system's `libssl.so.3`.
     - OST-303b checks with `dist-test.ps1` that `bin/tls/` is in the distribution.
   - **Test certificate:** `tests/tls/test-rsa.p12` is committed for the tests only, with no passphrase, and its `README.md` says so. It holds an RSA 2048 key, the CN `ostinato-test` and the SAN `localhost` and `127.0.0.1`, valid for 10 years. drone never uses it unless a test points `RpcServer/TlsCertificate` at it. Three files are committed in `tests/tls/`: `test-rsa.p12` (good), `test-rsa1024.p12` and `test-ec.p12` (the two that `loadRpcTlsCertificate()` must refuse), and a `README.md` with the commands that made them and the fingerprint of the first.
8. **The system key store (ADR-0003, improvement 6) waits for Phase 4** (SEC-001, SEC-005). On Linux it needs libsecret, a new dependency. With TLS the token no longer travels in clear, which was the urgent part.
9. **Challenge-response (ADR-0003, improvement 7) is rejected** while TLS covers confidentiality. It is reconsidered if TLS turns out to be little used.

## Alternatives considered

| Alternative | Why not |
|---|---|
| gRPC | A rewrite of both sides and new dependencies (gRPC, c-ares, re2...). It breaks 1.3.0 clients and python-ostinato, which speak the current frame. |
| A separate TLS port | A second port to open in firewalls and to tell clients about. First-byte detection on one port works with both backends **[prototype]**. |
| STARTTLS after `checkVersion` | The token would travel in clear in `checkVersion`, before TLS. A man in the middle could also strip the upgrade. |
| Parallel requests in drone | `MyService` is shared by every connection and served in order. Ordering replies, and locking, would change drone's behaviour for no gain the GUI needs: the in-flight window already hides the round trip. |
| Per-call timeout that keeps the connection | The call would end, but drone would still be busy with it, and the next calls would wait behind it anyway. Aborting, as today, gives a clean reconnection. |
| PEM certificate and key | Not loaded by the schannel backend **[prototype]**. |
| ECDSA P-256 key | Not loaded by the schannel backend, in PEM or PKCS#12 **[prototype]**. |

## Consequences

### Positive

- **Every `done` runs once**, so no controller or response leaks, and no caller waits for ever (C8).
- **A modal dialog in a `done` no longer stops the channel** (C9).
- **A drone that trickles bytes no longer holds a call** (C10). Large captures keep their time, through the blob rate.
- **A late or stray reply is never taken for another call.**
- **Up to 8 calls in flight** save round trips with remote drones.
- **With TLS, the token and the traffic are encrypted**, and the pinned certificate authenticates drone.

### Negative

- **Two frame formats** live side by side, chosen per connection, and both must be tested.
- **The `done` order and reentrancy change** (decision 6). Code that relied on `done` running inside `readyRead` must be checked: `client/portgroup.cpp`, every `done` callback.
- **Trust on first use is only as good as the first connection.** The fingerprint shown should be checked against the one drone prints at startup (OST-303b: drone prints it on stderr when TLS is on).
- **The private key of the test certificate is public.** It must never be used outside tests. A key scanner could flag it, although a PKCS#12 file does not match the PEM patterns.
- **One thread per connection waits for the first byte**, as it waits for the first frame today. The handshake timeout bounds TLS connections. Rate limits stay in Phase 4 (SEC-001).

### Compatibility

| Client | drone | Result |
|---|---|---|
| 1.3.0 GUI or python-ostinato | this drone, `Tls=off` or `optional` | v1 in clear, as today |
| 1.3.0 GUI or python-ostinato | this drone, `Tls=required` | ERROR "TLS required by this drone", then closed |
| this GUI | 1.3.0 drone | `rpc_features` is not answered: v1 in clear |
| this GUI, "Use TLS" on | 1.3.0 drone, or `Tls=off` | the handshake fails, and the GUI says TLS failed; no fallback to clear text |
| this GUI | this drone | v2; TLS when "Use TLS" is on and drone allows it |

Sessions and streams files do not change. The only `.proto` change is the optional field 4 of decision 2.

## Tests that OST-303a and OST-303b must bring

**OST-303a** (`tst_pbrpcchannel`, `tst_rpcserver`, `tst_compatfixtures`):

- **Negotiation:**
  - v2 is used only when both sides set bit 0;
  - an old-style client (no field) and an old-style drone (no answer) stay on v1;
  - the `checkVersion` frames stay v1.
- **Server, in-flight calls:** 8 requests in one write are all answered, in order, with their ids. A ninth waits in the queue.
- **Server, read buffer:** a client that writes requests and never reads leaves drone's read buffer at its limit.
- **Unknown ids:** a reply with an unknown id aborts.
- **Late replies:** the reply of a cancelled call is dropped, and the next call gets its own reply.
- **Deadlines:**
  - a drone that sends one byte every second still times out at `CallTimeout`;
  - a BINBLOB header of N bytes extends the deadline to N / 256 KiB/s.
- **`done` exactly once** on each way a call ends: reply, ERROR, deadline, disconnection, bad data, destruction of the channel and cancellation, with the queue full. It always runs deferred, never inside `readyRead`.
- **v1 unchanged:**
  - drone in v1 still refuses a second pending request with the ERROR of today;
  - the 1.3.0 RPC fixtures of `tst_compatfixtures` pass unchanged.

**OST-303b** (`tst_rpcserver`, a new `tst_rpctls`, settings tests):

- **Detection and modes:** each case of the prototype, in each mode: TLS with the right pin, in clear, `required` against clear text, wrong pin, `off` against a TLS client.
- **Settings:** a bad `RpcServer/Tls` value, or a certificate that cannot be read, stops drone at startup.
- **Handshake:** one that stalls closes after 10 s.
- **GUI:**
  - first use stores the pin only after the user's yes;
  - a pin mismatch never connects;
  - "Forget certificate" removes the pin;
  - TLS required gives the hint.
- **Distribution:** `dist-test.ps1` checks `bin/tls/`. A connection through the distribution works with TLS on the loopback.

## Evidence

The prototype is outside the repository: a single self-test program of Qt Network.
- **Server:** a `QTcpServer` that peeks the first byte and calls `startServerEncryption()`.
- **Client:** a `QSslSocket` that pins the SHA-256 fingerprint.
- **Cases:** seven of them, each one connection that sends a v1 REQUEST frame and expects it echoed back (or refused).
- **Build:** Qt 6.12.1 on both platforms.
- **Certificates:** made with `openssl req -x509 -newkey rsa:2048 -nodes -subj "/CN=ostinato-test" -addext "subjectAltName=DNS:localhost,IP:127.0.0.1"` (and `-newkey ec -pkeyopt ec_paramgen_curve:prime256v1`), packed with `openssl pkcs12 -export`. The OpenSSL is 4.1.0, the one of Git for Windows.

| Backend | Key and format | Result |
|---|---|---|
| schannel (Windows 10.0.26100) | RSA 2048 or 3072, PKCS#12 with or without a passphrase (AES-256 or 3DES) | 7 of 7; TLS 1.3, `TLS_AES_256_GCM_SHA384` |
| schannel | EC P-256, PEM | the key loads, but the handshake fails: "No credentials" |
| schannel | EC P-256, PKCS#12 (AES-256, 3DES, legacy) | `importPkcs12()` fails: "Cannot provide a certificate with no key" |
| OpenSSL 3.0.13 (Ubuntu 24.04, WSL) | EC P-256 PEM, EC PKCS#12, RSA PKCS#12 with or without a passphrase | 7 of 7; TLS 1.3, `TLS_AES_256_GCM_SHA384` |

The cases in clear (`optional` and `off`), `required` against clear text, and the wrong pin behaved as decided in every row, the failing ones included.

## Links

- ADR-0003 ([ADR-0003-rpc-token.md](ADR-0003-rpc-token.md)): the token, and its improvements 6 and 7.
- [SECURITY_MODEL.md](SECURITY_MODEL.md): the TLS row.
- Plan of the phase: `docs/superpowers/plans/2026-12-17-ostinato-next-fase-s3-protobuf-rpc.md` (OST-301, OST-303a, OST-303b).
