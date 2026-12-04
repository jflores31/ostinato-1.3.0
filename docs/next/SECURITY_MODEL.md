# Security model

Status: Phase 1 (OST-010), base commit 61c49b8, 2026-12-04.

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
| RPC listener on TCP 7878 | `server/drone.cpp:61-73`, `rpc/rpcserver.cpp:45` | no authentication, no TLS; address from `RpcServer/Address`, default all interfaces | Phase 4 (AUT-007, SEC-001 to SEC-006) |
| RPC message size | `rpc/rpcmsglimit.h:31-46`, `rpc/rpcconn.cpp:289-303` | server limit 64 MiB, 64 KiB before `checkVersion`; only `checkVersion` is accepted before the version check (`rpc/rpcconn.cpp:328-335`) | done in OST-005b (`4dec910`) |
| RPC client reading | `rpc/pbrpcchannel.cpp:193-195` | the client does not limit the length it reads from the server | Phase 4 (proposed) |
| Local drone started by the GUI | `client/mainwindow.cpp:78-102` | `localServer_->start(serverApp, QStringList())`: no arguments, so it also listens on all interfaces | Phase 4 (proposed) |
| Native files | `common/nativefileformat.cpp:94` | `buf.resize(file.size())` without a cap | Phase 2 (proposed) |
| PCAP import | `common/pcapfileformat.cpp` | checks added in OST-002 (`6be5dab`); see F-01 to F-06 in [FINDINGS-1.3.0.md](FINDINGS-1.3.0.md) | Phase 2 |
| External processes | `common/pcapfileformat.cpp:120-153` (gzip), :194-212 (TShark), :355 and :416 (awk), :451 (diff) | started with `QProcess` without a shell and without a timeout; the program paths come from `common/ostprotolib.cpp` | Phase 2 |
| User scripts | `common/userscript.cpp:37` | `QJSEngine` with no time or memory limit; drone also runs scripts that arrive in RPC streams (`common/protocolmanager.cpp:142-143`) | S2 (SEC-004) |
| Emulated devices parsing | `server/emulparse.h` (ARP :87, ICMP echo :118, NDP :147, VLAN tags :44), used at `server/devicemanager.cpp:236-275`, :366-381 and `server/emuldevice.cpp:206` | bounds checks added in OST-005b (`4dec910`) | done |
| Received packets: signature trailer parser | `common/sign.cpp:257-291`, `common/sign.cpp:297-345`; caller `server/pcaprxstats.cpp:146-164` | length checks and an initialized output added in OST-003 (`7d77fde`); no fuzzing yet | Phase 3 (proposed) |
| `drone.ini` | `server/drone_main.cpp:106-118` | whoever can write the file decides the listen address, the BPF filter (`Internal/RxStatsFilter`) and the interfaces (`PortList/Include`, `PortList/Exclude`); drone does not check the file permissions (R-11 in [FINDINGS-1.3.0.md](FINDINGS-1.3.0.md)) | Phase 4 or later |
| Windows exclusive control | `server/winpcapport.cpp:105-148` | runs `bindconfig.exe` from the drone folder | Phase 3 (proposed), [not verified] |

## Controls of Plan section 16.2

IDs and names are those of the Plan Maestro section 27 **[documented]**; "today" is what the code does now.

| Control | Plan ID | Today | Arrives |
|---|---|---|---|
| Permissions and roles (viewer, operator, admin) | AUT-007 RBAC/TLS | none: any client that connects can do everything **[observed]** `server/myservice.cpp` has no check | Phase 4 |
| TLS | AUT-007 RBAC/TLS | none: the RPC is plain TCP **[observed]** `rpc/pbrpcchannel.cpp:77` | Phase 4 |
| Rate limit | SEC-001 Rate guard | none | Phase 4 |
| Allowlist of interfaces | no ID in the Plan list (SEC-002 is a target allowlist) | partial: `PortList/Include` and `PortList/Exclude` **[observed]** `server/portmanager.cpp:249-251`; no allowlist of destinations | Phase 4 |
| Audit log | SEC-005 Audit trail | none | Phase 4 |
| Parser limits | -- | yes: PCAP import (OST-002, `6be5dab`), signature parser (OST-003, `7d77fde`), RPC and device packet bounds (OST-005b, `4dec910`) | done; more in Phase 2 and S3 |
| Script sandbox | SEC-004 Script sandbox | none: `QJSEngine` without limits (F-15) | S2 |

## How drone chooses its address

`Drone::init` reads `RpcServer/Address` (`server/drone.cpp:61-63`, key at `server/settings.h:37`). If it is empty, drone listens on `QHostAddress::Any`. If the text is not a valid address, drone logs "Invalid RpcServer Address" with `qWarning` and also falls back to Any (`server/drone.cpp:69-73`). **[observed]** A host name such as `localhost` is not parsed by `QHostAddress`, so it falls back to Any too. **[documented]** Qt: `QHostAddress` parses IP literals only; **[not verified]** by running drone.

Command-line options are only `-d`, `-h`, `-p` and `-v` (`server/params.cpp:48-52`): there is no option for the address. The default port is set at `server/params.cpp:33`; the client default is `client/portgroup.h:38`. **[observed]**

## Operations guide

### Listen only on the local machine

Edit `drone.ini` (INI format) and set:

```
[RpcServer]
Address=127.0.0.1
```

Where the file lives (`server/drone_main.cpp:106-118`): if `drone.ini` exists next to `drone.exe` (the folder `bin` of the distribution), drone uses it (portable mode); otherwise it uses `QSettings(IniFormat, UserScope, "Ostinato", "drone")`, which is not the registry. **[observed]** On Windows that is `%APPDATA%\Ostinato\drone.ini` and on Linux `~/.config/Ostinato/drone.ini`. **[documented]** Qt. With `-d`, drone prints the file in use (`server/drone_main.cpp:118`, `qDebug("Settings: ...")`).

Remember that the drone started by `Ostinato.exe` reads the same file, because the GUI starts it with no arguments (`client/mainwindow.cpp:78-102`). **[observed]**

### Other keys of `drone.ini`

| Key | Use | Evidence |
|---|---|---|
| `Internal/RxStatsFilter` | BPF filter of the statistics receiver, compiled at start | `server/pcaprxstats.cpp:85-87`, :121; key at `server/settings.h:48` |
| `RateAccuracy` | TX timing mode | `server/portmanager.cpp:234` |
| `PortList/Include`, `PortList/Exclude` | which interfaces drone uses | `server/portmanager.cpp:249-251` |

### Privileges

- **Linux:** drone needs `CAP_NET_RAW` to capture and send, and `CAP_NET_ADMIN` where it changes the interface state (`SIOCSIFFLAGS`, `server/linuxport.cpp:945-971`). The README says so in "Building from source". **[observed]** The capability names are **[documented]** Linux; **[not verified]** by running drone as non-root.
- **Windows:** Npcap must be installed; it can be installed so that only administrators can use it. **[documented]** Npcap; **[not verified]** here.

### Do not

- Do not expose TCP 7878 to untrusted networks or to the Internet.
- Do not open `.ossn`, `.ostm`, PCAP or script files from sources you do not trust on a machine that has a drone attached to real networks.

## What this document does not cover

Threat modelling of the target architecture (Plan section 18), signing of releases and the audit log are not part of Phase 1. **[documented]**
