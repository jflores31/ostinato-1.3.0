# Security model

Status: Phase 1 (OST-010), base commit 61c49b8, 2026-12-04; "Capture reader (Rust)" and "External processes" updated in OST-107 (Phase 2) and OST-112 (Phase 2b).

Evidence tags: **[observed]** checked in this repository with a `path:line`; **[documented]** from the Plan Maestro (sections 16.2, 18) or Qt; **[not verified]**. Phase assignments marked "proposed" are proposals of OST-010.

## Summary

drone is a network agent that crafts and sends arbitrary packets and is controlled over a TCP port with **no authentication and no encryption**. Anyone who can reach that port can control the ports of the machine. The only protection today is where drone listens. **[observed]** see the sections below.

## Assets and actors

| Asset | Why it matters |
|---|---|
| The drone host and its network interfaces | arbitrary frames can be sent and captured |
| Session and stream files (`.ossn`, `.ostm`) | loaded from disk by the GUI and by drone (through RPC) |
| Capture files (PCAP) | imported by the GUI |
| User scripts | JavaScript that runs inside the GUI and drone |

Actors: the local user, a peer on the same network, an author of a file the user opens.

## Attack surface

| Surface | Where | What is there now | Phase |
|---|---|---|---|
| RPC listener on TCP 7878 | `server/rpclisten.h:28-50`, `server/drone.cpp:55-73`, `:112`, `rpc/rpcserver.cpp:45` | no TLS; address from `-a` or `RpcServer/Address`, default all interfaces only for a drone started by hand; an invalid address makes the start fail. Optional token: with `RpcServer/Token` in `drone.ini` (at least 16 characters; `server/drone.cpp:75-131`) only the clients that send it in `checkVersion` get past the version check (`server/versioncheck.h:42-78`, applied at `server/versioncheck.h:91-107`, compared in constant time at `rpc/rpctoken.h:51-64`); the others get `auth_failed` and the connection is closed (`rpc/rpcconn.cpp:206-229`). The token travels in clear text and no log shows it (`rpc/rpctoken.h:138-156`). Without the key nothing is checked. Since OST-021 the drone started by the GUI also gets a random token in the environment variable `OSTINATO_DRONE_TOKEN` (`rpc/rpctoken.h:81-104`: variable, generator, take; drone takes it and removes it from its environment in `main()` before anything can start a child process, `server/drone_main.cpp:99`), and accepts it and the one in `RpcServer/Token` (any of them, in constant time: `rpc/rpctoken.h:66-79`, `server/versioncheck.h:42-78`). Off with `LocalDrone/AutomaticToken=false` in the GUI settings | token: done in OST-018; automatic token of the GUI's drone: done in OST-021; TLS and the rest: Phase 4 (AUT-007, SEC-001 to SEC-006) |
| RPC message size | `rpc/rpcmsglimit.h:31-46`, `rpc/rpcconn.cpp:318-333` | server limit 64 MiB, 64 KiB before `checkVersion`; only `checkVersion` is accepted before the version check (`rpc/rpcconn.cpp:357-363`); an id repeated in a request counts once (`uniqueIds()`, `server/myservice.cpp`) in `getPortConfig`, `getCapabilities`, `getStats`, `getStreamConfig`, `getStreamStats`, `getDeviceGroupConfig` and `startTransmit`, because the reply was as many times larger | done in OST-005b (`4dec910`) |
| RPC client reading | `rpc/pbrpcchannel.cpp:268-318` (header checks: type, length, unexpected messages), `:467-537` (reading loop), `:82-95` and `:569-585` (call timeout), `:185-197` (queue limit), `:175-183` (call while not connected), `client/portgroup.cpp:77-85` | a response, error or notification that declares more than 64 MiB is rejected when its header arrives, and so is a response, error or binary blob nobody is waiting for (or for another method) and a message of an unknown type, which cut the connection; a binary blob has no limit because it goes to a file, not to memory; a call that makes no progress (no byte sent or received) for `RpcClient/CallTimeout` ms (30 s) drops the connection and the GUI reconnects; at most 1000 calls wait in the queue; a call made while not connected fails at once. The client reads straight from the socket (`:467-537`): a header split across reads, and a body that arrives in pieces, are put together before they are used, so the stream cannot desynchronize; a body that is not valid protobuf fails the call (response) or is dropped with a warning (notification) | done in OST-016 and OST-016b |
| Local drone started by the GUI | `client/mainwindow.cpp:80-120` | `localServer_->start(serverApp, {"-a", "127.0.0.1"})`: it listens only on loopback, whatever `drone.ini` says; since OST-021 it also gets a random token in its environment (`OSTINATO_DRONE_TOKEN`, `client/mainwindow.cpp:105-116`), which the GUI keeps in memory for `127.0.0.1:7878` (`RpcTokenMemory`, `client/rpctokenstore.h`) and sends itself; off with `LocalDrone/AutomaticToken=false` | done in OST-015; automatic token: done in OST-021 |
| Packet list memory | `server/packetlistmemory.h:67` (`reserve()`), `server/pcaptxthread.cpp:134` (`appendPacketSequence()`), `server/portmanager.cpp:72` | drone builds the packet list of each port in memory from the streams of its RPC clients; a stream with a Random payload or many variable values can ask for billions of packets. Since OST-032 each port reserves at most `PacketList/MaxMemory` MiB (half of the physical memory by default; 0 for no limit): drone stops building, empties the list and answers with an error instead of exhausting the memory of the PC; a failed allocation gives the same kind of error instead of ending drone. The time is bounded too: a list that takes more than 2x10^9 steps by streams, or 10^7 frames with no data, is refused (`server/packetlistcount.h`), and the walk that counts the packets stops at the memory limit. There is no limit of streams for each port: F-24 in [FINDINGS-1.3.0.md](FINDINGS-1.3.0.md) | done in OST-032 and OST-500a |
| Native files | `common/nativefileformat.cpp`: `open()`, `fileMetaSize()` | a file of more than 1 GiB is refused before its memory is reserved; the length of the meta data is compared with the size of the file, and a short read is an error. The checksum protects from damage, not from an attacker: anybody can compute it | done in OST-500a |
| PCAP import | `common/pcapfileformat.cpp` | checks added in OST-002 (`6be5dab`); see F-01 to F-06 in [FINDINGS-1.3.0.md](FINDINGS-1.3.0.md); the Rust reader is the default path since OST-112 (next row); the importer of 1.3.0 stays behind "Use the previous importer" until OST-115 | Phase 2b |
| Capture reader (Rust) | `rust/crates/ost-capture`, `rust/crates/ost-ffi`, `common/capture/` | reads PCAP, PCAPNG and gzip in the process of `ostinato.exe` (not in `drone`: `server/CMakeLists.txt:62-70` links no Rust). `ost-capture` forbids `unsafe` (`rust/crates/ost-capture/src/lib.rs:21`); the only `unsafe` is the code CXX generates in `ost-ffi` (`rust/crates/ost-ffi/src/lib.rs:32-35`); the workspace denies `unwrap`, `expect`, indexing, unchecked arithmetic and `panic!` (`rust/Cargo.toml:20-28`). Limits: 256 KiB per packet, 16 MiB per PCAPNG block, 4 GiB decompressed (gzip), 65 536 interfaces, bounded batches (see [FFI_CONTRACT.md](FFI_CONTRACT.md), "Limits"). A panic becomes an error and poisons the reader (`rust/crates/ost-ffi/src/lib.rs:165-204`). Fuzzed: see [FUZZING_REPORT.md](FUZZING_REPORT.md). It is the default import (`common/pcapfileformat.cpp:532-536`); a file name with an unpaired UTF-16 surrogate is refused before the file is opened (`common/capture/rustcapturereader.cpp:173-178`) | Phase 2b |
| External processes | `common/pcapfileformat.cpp:441` (gzip, previous importer only), :210-249 (`runTshark()`: TShark for PDML and for the conversion) | started with `QProcess` without a shell and without a timeout; the program paths come from `common/ostprotolib.cpp`. The default import starts no gzip. It starts TShark through `runTshark()`, which can be cancelled and checks the exit code, to dissect with PDML (`openPdmlWithRust()`, `:290`) or to convert a format the Rust reader does not know (`openRust()`, `:347-391`). No other program runs: since OST-113 the DoDiff step (`diffWithOriginal()`, called at `:339` and `:612`) compares inside Ostinato, packet by packet, the bytes of the capture with the frames of the imported streams (`common/capture/framediff.cpp`), and awk and diff are gone from the code, Preferences and the settings. **drone** runs programs only with `Engines/…` set: Python with `engines/trex/ost_trex_run.py`, and MoonGen with a Lua script made from `engines/moongen/ost_moongen.lua.in` (`server/externaljob.cpp`). Both without a shell, on Unix without the open files of drone, with a time limit for their silence and for their stop, and limits on their lines and on the text of their errors; Python in isolated mode (`-I`). The streams travel in a file with no text of the user (for MoonGen it is code, and only numbers, booleans and hexadecimal go into the template), and the lines are checked before they are used | Phase 2b, OST-407a, OST-407c |
| User scripts | `common/userscript.cpp`, `cmake/OstQuickJS.cmake` | QuickJS-NG 0.18.0; each entry gets 1 s, 64 MiB and 256 KiB of stack, and a script that exhausts a limit while sending is disabled until it is edited; a frame size it gives outside 0 to 65,535 bytes counts as 0, because the place of the protocols behind it comes from there; built without `quickjs-libc`, so a script has no access to files, the network or processes; `Atomics.wait` cannot block (`can_block` is false). Drone also runs scripts that arrive in RPC streams (`common/protocolmanager.cpp:142-143`). What is left: each entry has its own 1 s, so a session with many hanging scripts takes 1 s for each one before they are disabled | S2: done (OST-202, OST-203) |
| Emulated devices parsing | `server/emulparse.h` (ARP :87, ICMP echo :118, NDP :147, VLAN tags :44), used at `server/devicemanager.cpp:263-310`, :427-446 and `server/emuldevice.cpp:206` | bounds checks added in OST-005b (`4dec910`); a port takes at most 65 536 devices, 4096 groups and 4 VLAN tags for each group, checked before a change is made, and a group repeated in a request is applied once (`server/devicemanager.cpp`, `MyService::modifyDeviceGroup()`; OST-500a) | done |
| Received packets: signature trailer parser | `common/sign.cpp:257-291`, `common/sign.cpp:297-345`; caller `server/pcaprxstats.cpp:127-147` | length checks and an initialized output added in OST-003 (`7d77fde`); no fuzzing yet | Phase 3 (proposed) |
| `drone.ini` | `server/drone_main.cpp:106-118` | whoever can write the file decides the listen address, the BPF filter (`Internal/RxStatsFilter`) and the interfaces (`PortList/Include`, `PortList/Exclude`), and since OST-407a **a program that drone runs** (`Engines/TRex/Python`, and the folder `Engines/TRex/ClientPath` whose code it loads; since OST-407c `Engines/MoonGen/Path`): with drone as root or administrator, that is code with those permissions. They have to be absolute paths, and no RPC changes them. Only the administrator of drone should be able to write this file, the scripts of `engines/` and those folders; drone does not check the file permissions (R-11 in [FINDINGS-1.3.0.md](FINDINGS-1.3.0.md)). Since OST-507a it also holds the limits of `Safety/`, and drone does not start with a file that Qt cannot read or parse: before, a broken line took a setting out in silence, the token included | Phase 4 or later |
| Captures and drone's own RPC | `server/pcapport.cpp:444-458`, `server/pcapfilters.h:86-89`, port from `server/params.h:31` | every capture of drone applies `not (tcp port <RPC port>)` before it dumps (7878 by default, `-p` changes it), so a capture, on the loopback adapter above all, no longer holds the RPC between the GUI and drone, the token in clear text included; if the filter cannot be compiled or applied, drone warns and captures everything as before; the traffic of any other program on that TCP port is left out too (A4, OST-020) | done in OST-020 |
| Windows exclusive control | `server/winpcapport.cpp:105-148` | runs `bindconfig.exe` from the drone folder | Phase 3 (proposed), [not verified] |
| Outbound connections of drone | none in `server/` (no `Updater`, no `QNetworkAccessManager`: `git grep -n Updater -- server` and `git grep -n QNetworkAccessManager -- server` find nothing) | drone makes no outbound connection of its own: the check for a new upstream version (plain HTTP, no timeout, no limit on the reply) was removed in OST-019 **[observed]**. With `Engines/TRex/…` set, the script it runs connects to `Engines/TRex/Server` (`127.0.0.1` by default) with TRex's client, without encryption (OST-407a) | done in OST-019 |

## Controls of Plan section 16.2

IDs and names are those of the Plan Maestro section 27 **[documented]**; "today" is what the code does now.

| Control | Plan ID | Today | Arrives |
|---|---|---|---|
| Permissions and roles (viewer, operator, admin) | AUT-007 RBAC/TLS | only the optional token (OST-018): a client that sends it can do everything, one that does not gets nothing past `checkVersion`; no roles **[observed]** `server/myservice.cpp:795-807`, `rpc/rpcconn.cpp:357-363` | roles: Phase 4 |
| TLS | AUT-007 RBAC/TLS | implemented in OST-303b, optional and off by default: `RpcServer/Tls` = `off`, `optional` or `required` and `RpcServer/TlsCertificate` (PKCS#12, RSA 2048 or more) in `drone.ini`, on the same port, told apart by the first byte of the connection **[observed]** `rpc/rpcconn.cpp` (`decideTls()`, `startTls()`), `server/drone.cpp` (settings); the GUI connects with `connectToHostEncrypted()` only when "Use TLS" is on for that port group, sends nothing before `encrypted()` and pins the SHA-256 fingerprint of the certificate on first use, after asking the user **[observed]** `rpc/pbrpcchannel.cpp` (`peerIsPinned()`, `on_mpSocket_encrypted()`), `client/portswindow.cpp` (`showCertificatePrompt()`); with it the token of OST-018 is encrypted, without it it is still sent in clear text; no client certificates, no CA validation, no rotation from the GUI | the rest (client certificates, CA, system key store): Phase 4; [ADR-0004](ADR-0004-rpc-v2.md), decision 7 |
| Limits of the traffic | SEC-001 Rate guard | since OST-507a `Safety/MaxRate`, `MaxPacketRate` and `MaxDuration` in `drone.ini`, off by default ([SAFETY.md](SAFETY.md)): the rate is that of the frames already built, so no field that varies and no script gets round it, and a list over the limit is never sent **[observed]** `server/safetypolicy.cpp`, `server/abstractport.cpp` (`updatePacketList()`) | done in OST-507a |
| Allowlist of destinations | SEC-002 Target allowlist | since OST-507a `Safety/AllowedTargets`, off by default: drone reads each frame before it goes in the list to send, and refuses the ones it cannot read. It looks at the outer IP header and at ARP, not inside tunnels nor at the MAC address **[observed]** `server/safetypolicy.cpp` (`checkTarget()`) | done in OST-507a |
| Rate limit of requests | -- | no limit of requests. One brake only (OST-303a): drone stops reading the requests of a connection while it holds more than 1 MiB of replies the client has not taken, and the read buffer of each connection is bounded, so a client that does not read its replies is slowed down by TCP instead of growing drone's memory **[observed]** `rpc/rpcconn.cpp` (`serveRequests()`), `rpc/rpcframe.h` (`kMaxUnsentReplyBytes`) | limits per client: Phase 4 |
| Allowlist of interfaces | no ID in the Plan list | partial: `PortList/Include` and `PortList/Exclude` **[observed]** `server/portmanager.cpp:244-262` (called at :84), `server/portlistfilter.h:36-72`; on Windows a pattern matches the name `\Device\NPF_{...}` or the description (the connection name), elsewhere the name | -- |
| Watchdog of the traffic | SEC-006 | since OST-505 a client can lease its ports ([SAFETY.md](SAFETY.md)): if it goes silent for the term of the lease, drone stops what they send. Optional, and for clients that cooperate: any client drone accepts can break a lease. The id of a lease is 16 bytes of the random generator of the system, and it is redacted in the logs of drone and of the client, as the token is **[observed]** `server/leasetable.cpp`, `rpc/rpctoken.h` (`rpcRedactedDebugString()`) | done in OST-505 |
| Audit log | SEC-005 Audit trail | none | Phase 4 |
| Parser limits | -- | yes: PCAP import (OST-002, `6be5dab`), signature parser (OST-003, `7d77fde`), RPC and device packet bounds (OST-005b, `4dec910`) | done; more in Phase 2 and S3 |
| Script sandbox | SEC-004 Script sandbox | QuickJS-NG with time, memory and stack limits (OST-202) | done |

## How drone chooses its address

`Drone::init` takes the address from `-a` if it is given, otherwise from `RpcServer/Address` (`server/drone.cpp:57-58`, key at `server/settings.h:37`); `rpcListenAddress` decides (`server/rpclisten.h:28-50`). **[observed]**

- The `-a` value wins over `drone.ini`, and an invalid `-a` does not fall back to the file (`server/rpclisten.h:31`).
- If the chosen text is empty, drone listens on `QHostAddress::Any` (all interfaces): this is what a drone started by hand does, without `-a` and without the key (`server/rpclisten.h:33-36`).
- `localhost`, in any case, is `127.0.0.1` (`QHostAddress::LocalHost`); no name is resolved (`server/rpclisten.h:38-42`).
- Anything else is parsed by `QHostAddress::setAddress`, which reads IPv4 and IPv6 literals only (`server/rpclisten.h:44-48`). **[documented]** Qt. Any other text, a host name included, is invalid.
- An invalid address makes drone write `Invalid listen address <text> given by -a` (or `RpcServer/Address`) on stderr, with `fprintf` because without `-d` Qt messages are dropped, and exit with code 1; it never listens on Any (`server/drone.cpp:65-72`). **[observed]** Tested for the parts in `tests/tst_droneparams.cpp` (`listenAddress`).
- A valid address that is not one of the machine makes `listen` fail and drone exit with 1; the reason is only logged with `-d` (`rpc/rpcserver.cpp:47-49`). **[observed]**

Command-line options are `-a <address>`, `-d`, `-h`, `-p <port-number>` and `-v` (`server/params.cpp:48-53`; usage text at `:65`). The default port is set at `server/params.cpp:33`; the client default is `client/portgroup.h:39`. **[observed]** The GUI starts its own drone with `-a 127.0.0.1` (`client/mainwindow.cpp:103`), so that drone ignores `RpcServer/Address`. **[observed]**

## Operations guide

### Listen only on the local machine

Start drone with `-a 127.0.0.1`, or edit `drone.ini` (INI format) and set:

```
[RpcServer]
Address=127.0.0.1
```

Where the file lives (`server/drone_main.cpp:106-118`): if `drone.ini` exists next to `drone.exe` (the folder `bin` of the distribution), drone uses it (portable mode); otherwise it uses `QSettings(IniFormat, UserScope, "Ostinato", "drone")`, which is not the registry. **[observed]** On Windows that is `%APPDATA%\Ostinato\drone.ini` and on Linux `~/.config/Ostinato/drone.ini`. **[documented]** Qt. With `-d`, drone prints the file in use (`server/drone_main.cpp:118`, `qDebug("Settings: ...")`).

`-a 127.0.0.1` does the same without touching `drone.ini`, and wins over it. The drone started by `Ostinato.exe` already does this: the GUI starts it with `-a 127.0.0.1` (`client/mainwindow.cpp:120`), so `RpcServer/Address` does not affect it. Since OST-021 it also starts it with a random token (environment variable `OSTINATO_DRONE_TOKEN`, not the command line), so other users of the machine cannot control it either; `LocalDrone/AutomaticToken=false` in the GUI settings turns that off. **[observed]** `localhost` works in both places and means `127.0.0.1`; another name makes drone refuse to start.

### Other keys of `drone.ini`

| Key | Use | Evidence |
|---|---|---|
| `Internal/RxStatsFilter` | BPF filter of the statistics receiver, compiled at start; it replaces the default filter, which depends on the link type of the interface (`DLT_EN10MB` keeps the filter with `vlan`; `DLT_NULL`, Npcap's loopback adapter, gets it without `vlan`) | `server/pcaprxstats.cpp:76-86`, :102; default at `server/pcapfilters.h:35-74`; key at `server/settings.h:51` |
| `RpcServer/StopTransmitOnLastDisconnect` | `true` stops the transmission of all ports when the last RPC connection closes; off by default (first piece of SEC-006) | `server/drone.cpp:99-107`, :117-128; `rpc/rpcserver.cpp:85-99`; key at `server/settings.h:38-39` |
| `Safety/MaxRate`, `MaxPacketRate`, `MaxDuration`, `AllowedTargets`, `AllowNonIp` | limits of what drone sends; without them there are none | [SAFETY.md](SAFETY.md); keys at `server/settings.h` |
| `RateAccuracy` | TX timing mode | `server/portmanager.cpp:231` |
| `Engines/TRex/Python`, `ClientPath`, `Server`, `Ports` | the ports of a TRex server; without them there are none | [ENGINE_ADAPTERS.md](ENGINE_ADAPTERS.md); keys at `server/settings.h` |
| `Engines/MoonGen/Path`, `Ports` | the ports that MoonGen drives; without them there are none | the same |
| `PortList/Include`, `PortList/Exclude` | which interfaces drone uses: shell wildcards, case sensitive, against the name or (Windows) the description of the interface | `server/portmanager.cpp:244-262`, `server/portlistfilter.h:36-72`; keys at `server/settings.h:45-46` |

### What drone tells about its computer

`ostinato-cli agents` asks drone for one JSON document (`agent_json`, OST-408): versions of drone and of the operating system, engines, driver, firmware and queues of each network card, **the interfaces that the administrator excluded** with the reason, wrong settings, and the transmissions that a dead drone left cut. Whoever can connect gets it: with a token, only who has it. It has no host name, user name or path of a program; the names of the interfaces are as the system gives them. The client takes at most 256 KiB of it, and only a JSON object.

The folder `jobs/`, next to `drone.ini`, has a record of each engine process that runs (port, path of the program, process number, time). drone creates it with the first transmission of an engine and reads at most 1000 records of 4 KiB when it starts. It deletes only what it made (`<uuid>/<number>.json` and `<uuid>/lock`; any other file or folder there stays), and never kills a process because of a record.

### Privileges

- **Linux:** drone needs `CAP_NET_RAW` to capture and send, and `CAP_NET_ADMIN` where it changes the interface state (`SIOCSIFFLAGS`, `server/linuxport.cpp:945-971`). The README says so in "Building from source". **[observed]** The capability names are **[documented]** Linux; **[not verified]** by running drone as non-root.
- **Windows:** Npcap must be installed; it can be installed so that only administrators can use it. **[documented]** Npcap; **[not verified]** here.

### Do not

- Do not expose TCP 7878 to untrusted networks or to the Internet.
- Do not open `.ossn`, `.ostm`, PCAP or script files from sources you do not trust on a machine that has a drone attached to real networks.

## What this document does not cover

Threat modelling of the target architecture (Plan section 18), signing of releases and the audit log are not part of Phase 1. **[documented]**
