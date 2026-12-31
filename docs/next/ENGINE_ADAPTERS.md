# External traffic engines of drone

Status: Phase 3 (OST-407a, TRex stateless; OST-407b, TRex stateful; OST-407c, MoonGen; OST-408, processes), base commit `510d0ab`, 2026-12-23, and Phase 4 (OST-504b, TRex stateful in drone), 2026-12-31. Contract: [ADR-0005-traffic-backend.md](ADR-0005-traffic-backend.md).

drone can offer the ports of a TRex server, or the network cards that MoonGen drives, as ports of its own: a client applies streams, starts, stops and reads counters as on any other port. Without the settings below, drone has no such port and nothing changes.

**No real TRex or MoonGen has run this.** The adapters follow the public documentation and source of both, read on 2026-12-23, and are tested with a fake TRex client (`tests/data/trex/fake`) and a fake libmoon (`tests/data/moongen/fake`). The sections "To check in the laboratory" are what that cannot tell.

Evidence tags: **[observed]** checked in this repository; **[documented]** from the documentation or source of the engine; **[not verified]**.

## TRex, stateless (STL)

### Settings

In `drone.ini`, read when drone starts. No RPC changes them.

```ini
[Engines]
TRex\Python=/usr/bin/python3
TRex\ClientPath=/opt/trex/automation/trex_control_plane/interactive
TRex\Server=127.0.0.1
TRex\Ports=0,1
```

| Key | Value |
|---|---|
| `Engines/TRex/Python` | absolute path of the Python 3 that runs the script. drone does not look in `PATH` |
| `Engines/TRex/ClientPath` | absolute path of the folder that holds TRex's `trex` package |
| `Engines/TRex/Server` | host name or address of the TRex server; `127.0.0.1` by default |
| `Engines/TRex/Ports` | the ports of that server, different numbers from 0 to 255 |

- They become the ports `trex:0`, `trex:1`…, after the interfaces of the computer, whose numbers do not change.
- A wrong value gives no TRex port, and drone says why on stderr (`No TRex ports: …`). What happens during a transmission is only in the log of `drone -d`: without `-d` a Release drone discards it.
- On Windows write the paths with `/`: `\` is an escape character in an INI file.
- Install Python and TRex's client yourself: drone does not bring, copy or download them. The client's documentation asks for Python 3.4 to 3.12. **[documented]**

### Who can write these files

**These settings choose a program that drone runs.** Whoever can write `drone.ini`, the installed script (`engines/trex/ost_trex_run.py`), the Python installation or the `ClientPath` folder runs code with the permissions of drone, which is often root or an administrator. drone does not check the permissions of the files. Let only the administrator of drone write there.

The script opens a connection to the TRex server, which has no authentication or encryption of its own: keep it on the same computer or on an isolated network. **[not verified]** with a real server.

### How it runs

1. `prepare()` turns the streams into a job, a JSON file with numbers, fixed names and frames in hexadecimal. Nothing the user typed, such as the name of a stream, is in it, and it is never code.
2. `start()` runs `python -I -B ost_trex_run.py --client-path=… --server=… --port=N --job=<file>` without a shell (`server/externaljob.*`). Start waits until the traffic runs or fails.
3. The script takes the port without force, so a port that somebody else owns is an error. It removes the streams of the port, adds its own, starts, and writes one JSON line per second with the counters.
4. Stop closes the standard input of the script, which stops the traffic, reads the last counters and gives the port back. **If drone dies, that input closes too:** the server is what sends, so the script is not killed with drone but left to stop it. It ends by itself 8 s later, even if TRex does not answer; the traffic may then go on.

| Limit | Value |
|---|---|
| all the ports of one Start | 10 s to run; those that do not are stopped, which can take the 5 s of Stop, and give an error |
| silence of the script | 10 s, then it is killed |
| Stop | 5 s, then it is killed |
| a line of the script | 64 KiB |

A port that has to be killed says that **the TRex server may still be transmitting**: check it there.

While a port stops, up to those 5 s, drone answers nothing else about that port. With `RpcServer/StopTransmitOnLastDisconnect`, drone can take those seconds to accept a new connection.

### What it sends

| Ostinato | TRex |
|---|---|
| packets, stop or next | `STLTXSingleBurst` |
| packets, only stream, "goto first" | `STLTXCont` |
| bursts | `STLTXMultiBurst` at 100 % inside the burst, `ibg` = 1 / bursts per second |
| next stream, "goto first" | `next`, with `isg` = the gap of the stream before |
| interleaved mode | one `STLTXCont` per stream, all at once |
| rate 0 (top speed) | 100 % |
| increment, decrement, random and list modifiers, with their mask | `STLVmFlowVar` and `STLVmWrMaskFlowVar` |
| checksums of a frame with modifiers | `STLVmFixIpv4`, or `STLVmFixChecksumHw` with TCP or UDP |

TRex leaves no gap of its own between the last packet of a stream and the first one of the next, so drone gives it as `isg`. With "goto first", the first stream waits the gap of the last one at the start too: with a burst every 10 s, the first one leaves after 10 s.

Before it starts, drone compares the first 64 frames of each stream with what TRex would make of the job, except the random bits and the checksums that TRex computes. If they differ, the port does not start.

### What it refuses

Each with an error that says so; nothing is approximated.

- frames under 64 or over 9216 bytes (FCS included), and more than 10,000 streams;
- variable frame length, IMIX and length lists;
- a random seed and modifiers with `repeat`;
- sequence numbers;
- bursts in interleaved mode;
- what varies without being a field modifier: incrementing MAC, IP or ARP addresses, random payload, user scripts. Use a modifier;
- a checksum set by hand, or a modifier on a checksum, in a stream with modifiers;
- modifiers that change a TCP or UDP segment inside more than one IP header;
- a modifier whose range (`count` × `step`) does not fit in its field, and lists of more than 65,535 values.

Capture, device emulation and stream statistics do not exist on these ports.

### Counters

Sent and received packets and bytes, send errors and receive errors come from TRex (`opackets`, `obytes`, `ipackets`, `ibytes`, `oerrors`, `ierrors`) and add up between transmissions until they are cleared. `tx_attempts` is `opackets` + `oerrors`. Packets and bytes per second are those between the last two readings of the script (one per second; the first one against 0 at second 0), and 0 while the port does not transmit. `ostinato-cli` still works out the achieved rate from the packets and the duration.

**A port counts what it receives only while it transmits itself.** What arrives at `trex:1` while only `trex:0` sends is not counted, so these counters do not give the loss between two TRex ports.

A transmission that breaks half way gives `PortStats.tx_error`: `ostinato-cli run` ends with `engine_failed` (exit code 4). **The GUI does not show it yet**; it is in the log of `drone -d`.

### To check in the laboratory

- That `ibg` counts from the last packet of a burst, and that `isg` is added each time a stream starts, as the source of TRex says (`trex_stl_stream_node.h`, read on 2026-12-31), and what `ibg` 0 does.
- Whether `obytes` includes the FCS.
- Whether the traffic goes on when the client dies suddenly, that is, when the script is killed.
- That the traffic stops when drone is killed in the middle of it: on Windows the GUI does that to its own drone when it closes.
- The order of the values of a modifier with several cores, how it goes back to the first value with a step over 1, and whether it starts again when "goto first" repeats a stream.
- The checksums that the card computes, also with an IP or UDP length set by hand.
- Several interleaved streams at top speed: together they ask for more than 100 %.
- Whether a job of thousands of streams starts in 10 s.

## TRex, stateful (ASTF)

TCP connections between a client network and a server network, with TRex's advanced stateful mode (`server/engines/trexastf.*`, OST-407b and OST-504b). They are what a port transmits in place of its streams: the client starts them with `startAstf`, and stops and watches them as any other transmission. The ports of TRex say that they can with `stateful_tcp` in their manifest. **No real TRex server has run it**: the tests use the fake client.

### How it is started

- **With a scenario** ([SCENARIO_FORMAT.md](SCENARIO_FORMAT.md#tcp-connections)), from `ostinato-cli run` or from a job of `ostinato-controller`. The GUI shows the port transmitting and can stop it; it cannot start the connections or show them.
- **It needs a lease of the port** (`lease_required` without one), so the connections stop if their client goes silent.
- **It takes the whole server.** The other ports of that server must have no lease, not even one of the same client (`port_leased`: release it first), and none can be transmitting. While the process of the connections lives, all the ports of the server show a transmission, none can be leased or started, and **a stop on any of them stops the connections**.
- **drone does not see this traffic**, so it does not start with `Safety/AllowedTargets`, `Safety/MaxRate` or `Safety/MaxPacketRate`, nor for longer than `Safety/MaxDuration`. The cut of `MaxDuration` also counts the seconds that the connections take to close.
- The changes of the streams that are not applied stay so: the connections do not use the streams.
- The TRex server has to run in ASTF mode. drone does not know in which one it runs until it connects: if it is the other one, the error is that of TRex.

### What it does

Each connection sends a request, the server answers it, and both sides close. The script takes the server with `ASTFClient`, without force, loads one TCP client and server template, sends for the duration and waits until the connections close. Those still open 10 s after the end are cut, and the run says so. Closing the standard input of the script stops the traffic, as in STL.

**The server has to have exactly 2 ports.** ASTF takes all of them, and with more than one pair TRex adds 1.0.0.0 to the addresses on each one: traffic would leave the networks that were asked for. Any other number is an error.

The settings are those of STL (`Python`, `ClientPath`, `Server`), and so are the job file (data, never code; the addresses are written from the validated numbers) and the limits of silence and Stop.

### What it accepts

| Member of the profile | Rule (`out_of_range` if not met) |
|---|---|
| `client_net`, `server_net` | IPv4 in CIDR, from /8 to /32, without host bits or leading zeros; first octet from 1 to 223 and not 127; the two networks do not overlap |
| `connections_per_sec` | finite, from 0.5 (the minimum that TRex documents) to 10,000,000 |
| `duration_sec` | finite, over 0 and up to 86,400 |
| `request_bytes`, `response_bytes` | from 1 byte to 1 GiB |
| `server_port` | from 1 to 65,535 |

Every problem is reported, one per member. UDP, IPv6, TLS, HTTP, several profiles, latency and several pairs of ports do not exist.

### Counters

`getStats` gives them in `PortStats.astf` until the next transmission of the port. They are not packets: the packet and byte counters of the port do not move with TCP connections.

| Counter | From TRex |
|---|---|
| `attempted` | `tcps_connattempt` of the client |
| `established` | `tcps_connects` of the client |
| `closed` | `tcps_closed` of the client, the cut ones included |
| `errors` | the sum of the counters that `is_traffic_stats_error()` calls errors, of both sides |

Connections that fail are not a failure of the engine: the run is `Completed`, and `notes` says how many were not established and which error counters TRex names (`5 of 100 connections were not established (client tcps_conndrops 5)`; only the counters if every connection was established). In a test of a firewall that can be what was expected. Of a run that was stopped, connections not established yet are not reported unless TRex counted errors.

### To check in the laboratory

- What `connect()` says against a TRex server that runs in STL mode.
- The minimum number of client addresses that TRex needs.
- The largest request and response that the server takes.
- Whether the statistics are ready in the first second.

## MoonGen

[MoonGen](https://github.com/emmericp/MoonGen) sends with DPDK from a Lua script (`server/engines/moongen.*`). It runs on Linux only, on the computer of drone.

### Settings

```ini
[Engines]
MoonGen\Path=/opt/MoonGen/build/MoonGen
MoonGen\Ports=0,1
```

| Key | Value |
|---|---|
| `Engines/MoonGen/Path` | absolute path of the `MoonGen` program |
| `Engines/MoonGen/Ports` | port numbers of DPDK, different numbers from 0 to 255 |

- They become the ports `moongen:0`, `moongen:1`…, after those of TRex. A wrong value gives no MoonGen port, and drone says why on stderr (`No MoonGen ports: …`).
- MoonGen, DPDK, the hugepages and the driver of the cards are yours to install and set up. The cards and cores that DPDK takes are in the `dpdk-conf.lua` next to MoonGen or in `/etc/libmoon`.
- With most drivers, a card that DPDK drives is not an interface of the system any more, so drone does not show it among the pcap ports.
- drone reads its script from `engines/moongen/` next to its own program. The build puts it there; `cmake --install` makes the Windows distribution only, so on Linux run drone from the build folder or copy `engines/` with it.

### Who can write these files

As with TRex, **`Path` chooses a program that drone runs**, here almost always as root, because DPDK needs it. Whoever can write `drone.ini`, the MoonGen folder, `/etc/libmoon` or the installed template (`engines/moongen/ost_moongen.lua.in`) runs code with those permissions. Let only the administrator of drone write there.

### How it runs

1. `prepare()` writes a Lua script from the installed template. Into it go only numbers, `true` or `false`, and frames in hexadecimal: no text of the user, such as the name of a stream, is ever in it.
2. `start()` runs `MoonGen <script>` without a shell, in a temporary folder of its own.
3. The script waits up to 5 s for the link and sends from one worker, or from one per stream in interleaved mode. Each worker takes a CPU core, and the script itself another one.
4. Stop closes the standard input of the script, which stops the workers and gives the last counters. **If drone dies, the system kills MoonGen**, which is what sends.

The limits of time are those of TRex STL. The start of DPDK and the link count in the 10 s of Start.

**Only one MoonGen port transmits at a time**, because a DPDK process takes all the cards of the computer. A second Start is an error (`MoonGen: another port is transmitting, and only one can`).

### What it sends

Packets and bursts at a rate, one stream after another, "goto first", and interleaved streams. Rate 0 is top speed. The rate is kept by software, not by the card, so it works on any card and is less exact: after a delay, the packets that are due leave together.

### What it refuses

Each with an error that says so:

- frames under 64 or over 1518 bytes (FCS included), more than 1000 streams, and more than 64 in interleaved mode;
- **any stream whose frames are not all the same**: modifiers, incrementing addresses, variable length, IMIX, length lists, random payload and user scripts that vary;
- a random seed and sequence numbers;
- bursts in interleaved mode.

### Counters

Sent packets and bytes (without the FCS) and send errors, from the counters of the card. **It does not count what it receives**: the port says that it cannot receive, and those counters stay at 0.

### To check in the laboratory

- That LuaJIT compiles the script (`luajit -bl`), and that reading the standard input through FFI works inside MoonGen.
- Whether the start of DPDK and the link fit in the 10 s of Start.
- That `task:wait()` gives back the two values that a worker returns: the script tells with them why a worker failed.
- The memory of the workers: each one has its own pool, about 4 MB of hugepages, so some 256 MB with 64 streams.
- How exact the rate is, and how many packets leave together after a delay.
- What each driver counts as sent bytes, and whether the card pads short frames.
- What MoonGen says without root, without hugepages or with another DPDK process running.

## When an engine or drone ends

What a process of an engine starts ends with it: at a stop, when it is killed and when it ends by itself. On Windows each one runs in a job object; on Linux, in a session of its own.

| | Windows | Linux |
|---|---|---|
| drone dies, TRex | the script stops the traffic and ends in 8 s at most | the same |
| drone dies, MoonGen | killed, with what it started | killed; what it started is not |

Limits on Linux: a process that opens a session of its own (`setsid()`) escapes the kill. The death of drone does not kill a program with `setuid` or file capabilities (`setcap`), which only sees its standard input close.

**Records.** While a process of an engine runs, drone keeps a small file about it in `jobs/`, next to its `drone.ini`: port, program, process number and start time. If drone dies, the next one that starts reads and deletes them, and says on stderr which transmissions were cut (`trex:0: drone ended while /usr/bin/python3 was transmitting (…)`); `ostinato-cli agents` shows them too. It kills nothing: that process number may be of another program by then. If the folder cannot be written, drone says so on stderr and transmits all the same, without records. The records of a dead drone wait if its process number is that of another drone that runs now (usual in a container), or if a power cut damaged its `lock` file. The temporary folder of the job stays on the disk after such a death.

## A new engine

One that runs a script or a program derives from `ScriptBackend` (`server/engines/scriptbackend.*`): it gives its manifest, turns the streams into a job, and says which program to run and whether the system kills it when drone dies (`killWithDrone`: only if that process is what sends). Any other needs a `TrafficBackend`. Both need an `EnginePort` and a function like `createTrexPorts()` (`server/engines/trexstl.*`). `MyService`, the RPC and the clients do not change. An engine with TCP connections also gives `prepareAstf()`, `astfPorts()`, `astfPort()` and `astfStats()` (`server/trafficbackend.h`), and `stateful_tcp` in its manifest.
