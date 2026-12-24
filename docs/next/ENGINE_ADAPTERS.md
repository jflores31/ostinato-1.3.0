# External traffic engines of drone

Status: Phase 3 (OST-407a), base commit `510d0ab`, 2026-12-23. Contract: [ADR-0005-traffic-backend.md](ADR-0005-traffic-backend.md).

drone can offer the ports of a TRex server as ports of its own: a client applies streams, starts, stops and reads counters as on any other port. Without the settings below, drone has no such port and nothing changes.

**No real TRex has run this.** The adapter follows TRex's public documentation and source, read on 2026-12-23, and is tested with a fake TRex client (`tests/data/trex/fake`). The section "To check in the laboratory" is what that cannot tell.

Evidence tags: **[observed]** checked in this repository; **[documented]** from TRex's documentation or source; **[not verified]**.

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
- A wrong value gives a warning in the log of drone and no TRex port.
- On Windows write the paths with `/`: `\` is an escape character in an INI file.
- Install Python and TRex's client yourself: drone does not bring, copy or download them. The client's documentation asks for Python 3.4 to 3.12. **[documented]**

### Who can write these files

**These settings choose a program that drone runs.** Whoever can write `drone.ini`, the installed script (`engines/trex/ost_trex_run.py`), the Python installation or the `ClientPath` folder runs code with the permissions of drone, which is often root or an administrator. drone does not check the permissions of the files. Let only the administrator of drone write there.

The script opens a connection to the TRex server, which has no authentication or encryption of its own: keep it on the same computer or on an isolated network. **[not verified]** with a real server.

### How it runs

1. `prepare()` turns the streams into a job, a JSON file with numbers, fixed names and frames in hexadecimal. Nothing the user typed, such as the name of a stream, is in it, and it is never code.
2. `start()` runs `python -I -B ost_trex_run.py --client-path=… --server=… --port=N --job=<file>` without a shell (`server/externaljob.*`). Start waits until the traffic runs or fails.
3. The script takes the port without force, so a port that somebody else owns is an error. It removes the streams of the port, adds its own, starts, and writes one JSON line per second with the counters.
4. Stop closes the standard input of the script, which stops the traffic, reads the last counters and gives the port back. **If drone dies, that input closes too.**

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
| next stream, "goto first" | `next` |
| interleaved mode | one `STLTXCont` per stream, all at once |
| rate 0 (top speed) | 100 % |
| increment, decrement, random and list modifiers, with their mask | `STLVmFlowVar` and `STLVmWrMaskFlowVar` |
| checksums of a frame with modifiers | `STLVmFixIpv4`, or `STLVmFixChecksumHw` with TCP or UDP |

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

Sent and received packets and bytes, send errors and receive errors come from TRex (`opackets`, `obytes`, `ipackets`, `ibytes`, `oerrors`, `ierrors`) and add up between transmissions until they are cleared. `tx_attempts` is `opackets` + `oerrors`. The rates per second are 0: `ostinato-cli` works out the achieved rate from the packets and the duration.

A transmission that breaks half way gives `PortStats.tx_error`: `ostinato-cli run` ends with `engine_failed` (exit code 4). **The GUI does not show it yet**; it is in the log of drone.

### To check in the laboratory

- Whether `ibg` counts from the first or from the last packet of a burst, and what `ibg` 0 does.
- Whether `obytes` includes the FCS.
- Whether the traffic goes on when the client dies suddenly, that is, when the script is killed.
- The order of the values of a modifier with several cores, how it goes back to the first value with a step over 1, and whether it starts again when "goto first" repeats a stream.
- The checksums that the card computes, also with an IP or UDP length set by hand.
- Several interleaved streams at top speed: together they ask for more than 100 %.
- Whether a job of thousands of streams starts in 10 s.

## A new engine

It needs a `TrafficBackend` with its manifest, an `EnginePort` and a function like `createTrexPorts()` (`server/engines/trexstl.*`). `MyService`, the RPC and the clients do not change.
