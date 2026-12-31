# Architecture of the current code

Status: Phase 1 (OST-010), base commit 61c49b8, 2026-12-04; "Build targets", "File formats", "Build and CI", "Tasks already applied" and "Target architecture" updated in OST-107 (Phase 2); the RPC, engine, statistics and agent sections and "Tasks already applied", in Phase 3 (OST-401 to OST-408).

Evidence tags: **[observed]** checked in this repository with a `path:line`; **[documented]** from the Plan Maestro (section 16.2) or `CLAUDE.md`; **[not verified]**.

## Build targets

| Target | Kind | Defined at | Notes |
|---|---|---|---|
| `pbrpc` | library | `rpc/CMakeLists.txt:2` | RPC channel; links protobuf and Qt6::Network (`rpc/CMakeLists.txt:18`) |
| `ostversion` | library | `common/CMakeLists.txt:3` | version strings |
| `ostproto` | library | `common/CMakeLists.txt:47` | protocols, messages, file formats; link list at `common/CMakeLists.txt:125-131` |
| `ostprotogui` | library | `common/CMakeLists.txt:133` | protocol widgets; link list at `common/CMakeLists.txt:265-271`; links `ostcapture_ffi` PRIVATE (`common/CMakeLists.txt:278-281`) |
| `ostcapture_ffi` | static library | `cmake/OstRust.cmake:39` | the CXX bridge to the Rust crate `ost-ffi` (`rust/`), built by Corrosion; it reaches `ostinato.exe` through `ostprotogui` and is **not** in `drone` (`server/CMakeLists.txt:62-70`); see [FFI_CONTRACT.md](FFI_CONTRACT.md) |
| `qhexedit2` | library | `extra/qhexedit2/CMakeLists.txt:3` | bundled hex editor |
| `modeltest` | library | `extra/modeltest/CMakeLists.txt:2` | Debug builds only (`CMakeLists.txt:35-37`) |
| `ostinato` | GUI executable | `client/CMakeLists.txt:6` | link list at `client/CMakeLists.txt:76-87` |
| `ostpcap` | INTERFACE library | `server/CMakeLists.txt:3` | libpcap or Npcap SDK |
| `drone` | agent executable | `server/CMakeLists.txt:31` | link list at `server/CMakeLists.txt:62-70`; libnl on Linux at `server/CMakeLists.txt:80-83` |
| `ostinato-cli` | console executable | `cli/CMakeLists.txt` | import, export, ports and run without the GUI (OST-401); links `ostrunner`, `ostprotogui` (and with it the Rust reader), `pbrpc`, `ostproto` |
| `ostrunner` | static library | `runner/CMakeLists.txt` | checks and runs scenarios against drone, without the command line and without Widgets (OST-502a): `ScenarioRunner`, `runStreams()` and `DroneClient`, and what `ostinato-cli` and the Controller say of a drone and to whom a token may go (`droneinfo.h`, OST-503); every call runs nested event loops in the thread that makes it |
| `ostcontroller`, `ostinato-controller` | static library and console executable | `controller/CMakeLists.txt` | the REST API (OST-502b, [CONTROLLER.md](CONTROLLER.md)); links `ostproto` for the audit log, `pbrpc` for the certificate, `ostrunner` to talk to drones, Qt6::HttpServer and Qt6::Sql, and no Widgets. The library is what the tests link. The API and SQLite are in the main thread, and each agent has a thread of its own (`AgentRegistry`, OST-503), which connects, asks and leaves every 10 s: a route never waits for a drone, it reads the copy that the thread left under a mutex. Its channel takes messages of 1 MiB at most (`setMaxMessageLength()`). `QThread::quit()` ends the event loops of the call in flight too, so a change, a removal and the exit do not wait for a deadline. Each job that runs has a thread too (`JobManager`, next section) |
| launchers | executables | `launcher/CMakeLists.txt:5-6` | Windows only |
| tests | one executable each | `tests/CMakeLists.txt:4-12` (`ost_add_test`) | run by CTest |
| `captureimporttool` | executable | `tests/CMakeLists.txt` (last block) | compares the two PCAP importers and measures them; not a test, build tree only (OST-107) |
| `ostinato_next` | Python package, standard library only | `sdk/python/` | client of the REST API (OST-506, AUT-002); `tst_sdk_python` runs it against `ostinato-controller` and `fakedronetool` (`FakeDrone` as a process) |

The root `CMakeLists.txt:34-44,53` adds the subdirectories.

## Process view

```mermaid
flowchart LR
  subgraph GUI["ostinato (Qt GUI)"]
    PG[PortGroup]
    CH[PbRpcChannel]
  end
  subgraph DRONE["drone (agent)"]
    RS[RpcServer / RpcConnection]
    SVC[MyService]
    PM[PortManager]
    TX[PcapTxThread]
    RX[PcapRxStats / PortCapturer]
  end
  NIC[(Network interface)]
  PG --> CH
  CH -- "TCP 7878, protobuf" --> RS
  RS --> SVC --> PM
  PM --> TX --> NIC
  NIC --> RX
```

## Data flow

1. **Client.** A `PortGroup` creates a `PbRpcChannel` and an `OstService::Stub` (`client/portgroup.cpp:69-71`).
2. **Transport.** The channel connects with `connectToHost` (`rpc/pbrpcchannel.cpp:77`); the server listens at `rpc/rpcserver.cpp:45` and handles each connection in `rpc/rpcconn.cpp`.
2b. **Frame (RPC v2, OST-303a).** A frame is a header and a body. v1 (1.3.0 and python-ostinato) has 8 bytes: type u16, method u16, length u32. v2 adds a call id u32 (12 bytes, `rpc/rpcframe.h`). The client offers `rpc_features` in `checkVersion`; drone answers the bits it supports; both switch to v2 right after that reply (`checkVersion` always travels alone, in v1) and go back to v1 on disconnection. In v2 the channel keeps up to 8 calls in flight and matches each reply by its id; in v1, one. The `done` of every call runs exactly once and deferred (a queued invocation), a call without a reply fails with `PbRpcController::ConnectionLost()`, and the deadline is absolute: only the first call in flight has one, from the moment it becomes first. drone reads exact bodies, serves every complete request in its buffer and stops reading while it holds more than 1 MiB of unsent replies (decisions in [ADR-0004](ADR-0004-rpc-v2.md)). **[observed]** `rpc/pbrpcchannel.cpp`, `rpc/rpcconn.cpp`.
3. **Service.** `server/myservice.cpp` implements the calls: `startTransmit` (:419), `startCapture` (:516), `stopCapture` (:552), `getCaptureBuffer` (:587), `getStreamStats` (:706), `checkVersion` (:777). Port locks are taken at `server/myservice.cpp:56-66`.
3b. **Capabilities (OST-402).** If drone granted `rpc_features` bit 1 in `checkVersion`, the client calls `getCapabilities`, which answers one JSON manifest per port (`common/enginecapabilities.*`); without it, or with a manifest it cannot read, a port has the manifest of 1.3.0. `server/trafficbackend.h` holds the contract of a traffic engine and the life cycle of its jobs ([ADR-0005](ADR-0005-traffic-backend.md)). **[observed]** `server/myservice.cpp`, `client/portgroup.cpp`, `cli/clicommands.cpp`.
3c. **Engine (OST-403).** `server/pcapbackend.*` (`PcapBackend`) is the libpcap/Npcap engine of one port. `PortManager` creates one per port and destroys them before the ports, which stops a transmit in progress; `MyService` starts, stops and asks for the manifest through it, under the lock of the port. A packet list that fails for lack of memory ends the job in `Failed`, does not start the port and leaves it dirty; a start on a port that transmits does nothing.
3d. **External engines (OST-407a, OST-407c).** With `Engines/TRex/…` or `Engines/MoonGen/…` in `drone.ini`, `createTrexPorts()` (`server/engines/trexstl.*`) and `createMoonGenPorts()` (`server/engines/moongen.*`) add one `EnginePort` per port of the engine after the pcap ones, each with a `ScriptBackend` (`server/engines/scriptbackend.*`). A transmission is a Python script (TRex) or a MoonGen process that `ExternalJob` (`server/externaljob.*`) runs without a shell and supervises **in a thread of its own**: its lines arrive in that thread, and the backend keeps what they say under its own mutex. What the process starts ends with it (a job object on Windows, a session on Linux), and `JobStore` (`server/jobstore.*`) keeps a file about it while it runs, so that the next drone can tell what a dead one left (OST-408). See [ENGINE_ADAPTERS.md](ENGINE_ADAPTERS.md).
3d2. **TCP connections (OST-504b).** `startAstf` runs a TRex ASTF profile (`common/astfprofile.*`) as the transmission of the port it names: `TrexStlBackend::prepareAstf()` makes the job and `ScriptBackend::start()` runs it, so stopping, the leases, the time limit, the audit log and `JobStore` work as for the streams. The backends of the ports of one server share a `TrexServer`, which knows whose connections take it (`astfPort()`: while their process lives). **It is the only call that holds the locks of several ports**, those of the server, in ascending order, until the process is launched: nobody can lease or start another one in between. `stopTransmit` on another port of the server looks for the one that has the connections, and stops that one only if it has not started again since.
3e. **The agent (OST-408).** `getCapabilities` with no ports answers `agent_json`, one JSON document about drone and its computer: versions, engines and their ports, the network cards (`server/nicinventory.*`: sysfs and ethtool on Linux, the registry on Windows; read only), the interfaces left out, wrong settings and the transmissions cut by the death of a drone. `ostinato-cli agents` shows it.
4. **Ports.** `server/portmanager.cpp:49-103` creates the ports; `server/abstractport.cpp` builds the packet list (`updatePacketList` :226, sequential :243, interleaved :480, `loopNextPacketSet` :344 and :367, `appendToPacketList` :375).
5. **Transmit.** `server/pcaptransmitter.cpp` starts `PcapTxThread` (`server/pcaptxthread.cpp`: `run`, `sendQueueTransmit`, `stop`; its destructor stops and waits for the thread). The thread counts the packets sent, attempted and failed in `StatsTuple`; `PcapTxStats::sample()` copies them to the port once a second and when a transmit ends. `PortStats.tx_attempts` and `tx_failures` come from them on every platform, while `tx_pkts` is the counter of the interface on Linux and BSD.
6. **Receive and statistics.** `server/pcaprxstats.cpp:50-143` opens the interface (`pcap_open_live`) and reads with `pcap_next_ex`; latency and IPDV are in `server/streamtiming.cpp` and `server/latencystats.h` (see [Latency and IPDV](#latency-and-ipdv)); T-Tag stats in `server/pcaptxttagstats.h`.

The port classes are declared in `server/pcapport.h` (`PortMonitor` :100, `PortCapturer` :122, `EmulationTransceiver` :148) and created at `server/pcapport.cpp:32-38`. All the lines above are **[observed]**.

## Threads

All are `QThread` subclasses **[observed]**:

| Class | Declared at |
|---|---|
| `PcapSession` (base of `PortCapturer`, `EmulationTransceiver`, `PcapRxStats`, `PcapTxTtagStats`) | `server/pcapsession.h` |
| `PcapTxThread` | `server/pcaptxthread.h:31` |
| `PcapTxStats` | `server/pcaptxstats.h:29` |
| `StatsMonitor` | `server/linuxport.h:45`, `server/bsdport.h:44` |
| `PortMonitor` | `server/pcapport.h:100` |
| `SessionFileFormat` | `common/sessionfileformat.h:31` |
| `StreamFileFormat` | `common/streamfileformat.h:30` |

## File formats

| Format | Code | Notes |
|---|---|---|
| `.ossn` session, `.ostm` streams (native, protobuf) | `common/ossnfileformat.cpp`, `common/ostmfileformat.cpp`, `common/nativefileformat.cpp` | magic at `common/nativefileformat.cpp:30`; metadata message in `common/fileformat.proto` |
| PCAP import and export | `common/pcapfileformat.cpp` | default (OST-112): PCAP, PCAPNG and gzip through the Rust reader (`openRust()`, `common/pcapfileformat.cpp:485-529`, `common/capture/captureimport.cpp`); TShark dissects with "Intelligent Import" or converts a format the Rust reader does not know. The importer of 1.3.0 (classic PCAP, others through TShark: F-01 in [FINDINGS-1.3.0.md](FINDINGS-1.3.0.md)) is behind "Use the previous importer"; formats in [CAPTURE_FORMAT_SUPPORT.md](CAPTURE_FORMAT_SUPPORT.md) |
| PDML | `common/pdmlfileformat.cpp`, `common/pdmlreader.cpp` | produced by TShark |
| Python export | `common/pythonfileformat.cpp` | |

External processes used by the import are listed in [SECURITY_MODEL.md](SECURITY_MODEL.md).

## Packet signature

A stream with the Sign protocol ends each frame with a trailer of TLVs before the FCS, read from the end (`common/sign.h`): value first, then one byte with its length (3 bits) and type (5 bits). A reader skips the types it does not know, 1.3.0 included.

```
End (1) | [job, sequence (4) | 0x85 (1)] | Tx port (2) | GUID (4) | T-Tag (2) | magic (4)
```

13 bytes, 18 with `sequence_numbers` (OST-405). The T-Tag and the sequence are written by drone as it sends (`server/txpacket.h`), and the bytes of the packet list are put back afterwards. `StreamBase` builds the sequence TLV as a placeholder, `0x86` with 4 zero bytes; drone turns it into `0x85` with the job (8 bits, another one for each transmit) and the sequence number (24 bits, one counter per GUID, advanced only when the send is done), and corrects the L4 checksum (RFC 1624). A list with numbered packets is sent packet by packet, also on Windows.

## Loss, duplicates and reordering

The drone that receives counts the numbered packets of a stream (OST-406a, `server/seqtracker.h`, fed by `server/pcaprxstats.cpp`); `getStreamStats` gives them in `rx_unique` to `rx_gap_histogram` of `StreamStats`, only for a GUID that has them. The GUI shows duplicates, reordered and late packets, and `ostinato-cli` all of them in `sequence`.

- **One sequence per TX port and GUID:** the same GUID sent by two ports is two sequences, added up when they are read (the largest of the two for `rx_max_reorder_depth`).
- **A window of 4096 packets** up to the highest number seen, compared with 24-bit serial arithmetic (RFC 1982), so that the wrap to 0 is not reordering. `rx_unique` arrived once, `rx_duplicates` again, `rx_reordered` after a higher number (the depth is the distance to the highest), and `rx_late` behind the window, where it can't be told whether it is new. `rx_gap_histogram` counts the runs of missing numbers of 1, 2-3, 4-7, 8-15 and 16 or more; a gap that fills up later no longer counts.
- **The job:** another one starts the sequence from zero; a packet of the one before is `rx_stale` and changes nothing else. A job starts at 0, so losing the first packets is a gap; if the first number seen is 4096 or more, reception started late and it counts from there.
- **Loss** is `Σ tx_pkts − Σ rx_unique`, with `rx_pkts` for a port that reports no sequence, so a duplicate does not make up for a lost packet. The receive thread updates these counters and those of 1.3.0 under one lock; where pcap gives no direction (Windows), packets with its own TX port are left out of the sequences.

Limits:

- A late packet counts as lost.
- A port that only receives goes on adding up `rx_pkts` from one transmit to the next, while its sequence counters start from zero with each job.
- On Windows, two drones with the same port number: the one that receives takes the packets of the other for its own and counts them without sequence.
- The loss of a GUID is too high if only some of its packets have numbers: a numbered and an unnumbered stream sharing it, or TX ports past the cap.
- Clearing the statistics while packets arrive, with numbers below 4096, shows those before as one gap.
- The signature has no authentication: anyone on the network can forge packets and spoil the counters.
- At most 16384 GUID and TX port pairs per RX port (about 12 MiB of memory); the rest are counted as in 1.3.0, and drone warns once in its log until all statistics are cleared.
- The job is 8 bits and starts at random: 1 time in 128, the first transmit of a restarted drone takes one of the last two jobs that the receiver saw, and is counted wrong until the statistics are cleared.
- ICMP does not pass the receive filter of drone, so ICMP streams are not counted.

## Latency and IPDV

drone marks one packet of each stream every second of its schedule (every 5 s in 1.3.0) with a T-Tag id, and measures the marked packets that it sends on one port and receives on another (OST-406b). `getStreamStats` gives the results in `latency` (4), `jitter` (5) and `latency_samples` to `timestamp_source` (22 to 33) of `StreamStats`, on the port that receives, all in nanoseconds. The GUI shows the mean, the jitter, the 99th percentile and the largest IPDV; `ostinato-cli` all of them, in `latency_stats`.

- **The time** of a packet is the one pcap gives it (`timestamp_source` is `software-pcap`): the clock of the computer, with a resolution of 1 µs. It includes the time in the stack of the system. A step of that clock between the two moments is part of the latency.
- **Latency** is the time received minus the time sent. `latency_min` and `latency_max` keep the sign; a negative one counts as 0 in the percentiles, and `latency` is 0 if the mean is negative.
- **Percentiles** are the sample number `ceil(p * n)` of the sorted ones, from a histogram, within 0.8 %. One is given only with enough samples: 2 for p50, 20 for p95, 100 for p99 and 1000 for p99.9, that is 100 s and 17 minutes for the last two.
- **IPDV** (RFC 3393) is the latency of a sample minus that of the one before in order of measurement, of the same TX port and GUID; with a sample a second, it is the change from one second to the next. `ipdv_min` and `ipdv_max` are signed; `ipdv_p99_abs` is the 99th percentile of the absolute value, and `jitter` its mean, as in 1.3.0.
- **Pairing** (`server/streamtiming.cpp`). The key is the TX port, the GUID and the T-Tag id, all in the signature. Whichever record comes second makes the sample: a received one waits 2 s for its other half, a sent one 30 s, by a monotonic clock. Only the first copy of a packet counts.
- **The id** has 8 bits and is one series per GUID (`TtagIds`, `server/txpacket.h`), with 125 ms or more between two marks, so that none repeats in 32 s. The series goes on from one transmit to the next: if it went back to 0, a packet still in flight would be paired with one of the new transmit.
- **One transmit.** A start drops the pending records and the samples of what that TX port sent, on every port of the drone.

Limits:

- Both ports have to be of the same drone. Two drones have no common clock, and nothing is paired; if the TX port number, the GUID and the id are by chance the same, a packet of the other drone can be taken for one of this one.
- A port that only receives goes on adding up `rx_pkts` from one transmit to the next, while its latency starts again with each one.
- A packet received on two ports gives one sample, on the first that sees it.
- Streams that share a GUID share its marks: about 8 samples a second for all of them. More than 8 streams have fewer than one each.
- At most 1 048 576 marks in a turn of a sequential list, 12 days of schedule; the rest has none, with a warning in the log of drone.
- At most 524 288 sent and 131 072 received packets waiting (36 MiB), and 16384 GUID and TX port pairs per RX port; the rest is not measured, and drone warns once in its log. Those 16384, with latencies spread between 1 and 10 ms, take 167 MiB per RX port after 1000 samples each and 296 MiB after 10000.
- The signature has no authentication: anyone on the network can send back a copy of a marked packet and give a false sample.
- ICMP does not pass the receive filter of drone, so ICMP streams are not measured.

## Achieved rate

`getStats` gives the duration of the last transmit of a port (`tx_duration`, only once it has stopped) and its rate by windows (`tx_windows`, `tx_window_pps_min`, `tx_window_pps_max`); `clearStats` keeps them. `ostinato-cli` compares them with the rate asked, in `rate` (OST-406c, [SCENARIO_FORMAT.md](SCENARIO_FORMAT.md)).

- **Achieved packets per second** are `(tx_attempts − tx_failures) / tx_duration` of the transmit: what the send call took, not what left on the wire.
- **Windows** (`TxWindows`, `server/txpacket.h`) are measured by the TX thread, each 1 s or a little more. One ends only just before a send, with the time of that send: on Windows a batch lasts up to 1 s and is counted whole when it ends, so a window cut anywhere else would take in or leave out a whole batch. The window left open at the end does not count. On Linux the clock is `CLOCK_MONOTONIC`: a step of the system clock does not change the duration or the gaps.
- **Layers** (`common/ratelayers.h`): drone counts bytes without the FCS. L2 adds 4 per packet, the FCS; L1 adds another 20, the preamble, the start of frame delimiter and the inter-frame gap; L3 takes away the Ethernet II header with its VLAN tags, and is given only if every enabled stream has the same one.

Limits:

- On Linux `tx_pkts` and `tx_bytes`, and with them the rates in bits, are the counters of the interface: they include any other traffic that leaves through it.
- Bursts over 1 s apart, or streams at different rates, pull the minimum and the maximum apart even when drone keeps to the schedule.
- The interleaved schedule does not give every stream the rate asked (see [SCENARIO_FORMAT.md](SCENARIO_FORMAT.md#schedule)): the deviation shows it, and `Port.exact_interleaved_rates` (off by default) corrects it with a longer turn (`interleavedPlan()`, `server/packetlistcount.h`).

## Port leases

A lease (OST-505, [ADR-0006](ADR-0006-controller.md), decision 2) reserves ports for one client and stops them when it goes silent; what a user sees is in [SAFETY.md](SAFETY.md). `rpc_features` bit 2 (`kRpcFeatureLeases`) announces `acquireLease()` and `releaseLease()`.

- **Who calls.** `RpcServer` numbers the connections from 1 and `RpcConnection` puts the number in the controller of each call (`RpcPeer`, `rpc/pbrpccontroller.h`). 0 is "not known", and never owns a lease.
- **The table** (`server/leasetable.*`) is pure: ports, connections and a clock that the tests give. It has its own mutex and touches no port.
- **The question** (`MyService::leaseRefusal()`) is asked by the 13 calls that write, under the write lock of the port and before anything changes. The answer is always an `Ack` with `kRpcError`, `notes` and `error_code`, never `SetFailed()`.
- **Order of the locks:** the port first, the table after, never the other way round.
- **A call in progress keeps its lease.** `MyService::CallMethod()` tells the table when each call starts and ends. It reads the number of the connection first: `done->Run()` deletes the controller.
- **The end of a lease** (`MyService::stopBroken()`), by the 1 s timer of `Drone` in the main thread or by a `take_away` in the thread of who asks: the table marks the ports as being stopped, which belong to nobody; the service asks all of them to stop, waits for each one, and tells the table, also if a stop fails. So a stop never reaches the traffic of the next owner. For the same reason a start that waits for its engine leaves alone a port that is another one's by then (`waitForEngines()`).

## Limits of the traffic

`Safety/` in `drone.ini` (OST-507a, [ADR-0006](ADR-0006-controller.md), decision 8) limits the rate, the duration and the destinations; what a user sees is in [SAFETY.md](SAFETY.md).

- **The policy** (`SafetyPolicy`, `server/safetypolicy.*`) is pure: it reads the settings, judges a rate and reads a frame. `Drone::init()` reads it before anything else and stops the start if the file or a key is not understood. `MyService` gives it to each port by value before drone listens, so it needs no lock.
- **Where it is applied:** inside `AbstractPort::updatePacketList()`, the only place that both `build` and `PcapBackend::prepare()` go through. A check in `prepare()` would not see a list that `build` made.
- **The rate** is worked out from what the TX thread is given (packets, bytes, times cut to microseconds, gap after each set), not from what the streams ask for: by stream in sequential mode, of the whole port in interleaved mode. So a change in how `PcapTxThread` waits has to be made in that count too (`listUsecs()`, `packetSetSeconds()`).
- **The destinations** are read frame by frame just before `appendToPacketList()`, from the bytes that go out. As it sends, drone rewrites the trailer of anything that looks like a signature, and the L4 checksum (`server/txpacket.h`). In a short frame that trailer can lie over the IP header, so `checkTarget()` also gets the first byte that may change (`firstByteRewritten()`) and refuses the frame if it is inside what it has read.
- **A list that is refused** is emptied and leaves the port dirty (`RateLimitError` and `TargetError`, in `kPacketListErrors`), so every start builds it again and fails again. The port keeps the reason (`safetyProblem()`), which is read under its lock.
- **External engines** do not build a list: `ScriptBackend::prepare()` checks the rates of the streams and refuses any list of destinations, so there the refusal comes with the start and not with `build`.
- **The duration** is a deadline for each port in `MyService`, set only where `start()` has just worked and looked at once a second by `everySecond()`, which stops the ports with the same steps as a lease that ends. It runs in the main thread, so a stop cannot wait for a gap of the TX thread: every wait of that thread goes through `udelayChunked()`, which looks at the stop each 100 ms, and with no wait it is looked at after each set, which may hold no packet and be repeated for ever.
- **A cut does not need the lock of the port.** Any client can hold it for long (a build, a read of many streams), so `MyService::askToStop()` calls `TrafficBackend::requestStop()` without it, for the limit and for a lease that ends. That method and `isStarting()` are the only two of a backend that can be called so, and never while its `start()` runs. `stopLock_`, a leaf mutex, makes looking at the deadline, asking and keeping why (`stopAsked_`) one step, and `starting_` keeps it out of a `start()`.
- **The lock is only for what is written down:** `stopPorts()` waits 20 ms at most for each port, and the one that does not give its lock is tried again a second later. Until then `getStats()` and the audit log already read the reason in `stopAsked_`, and a `startTransmit()` that comes first notes the cut and takes back the old deadline before it starts, so that they do not stop the new transmit. A long call that is allowed while a port sends still has to give way for the rest: `AbstractPort::resolveDeviceNeighbors()` looks at `stopWanted()` first and before each frame.

## Audit log

`Audit/Folder` in `drone.ini` (OST-507b, [ADR-0006](ADR-0006-controller.md), decision 9) turns on a log of what drone sends; what is in it and what it is good for is in [SAFETY.md](SAFETY.md).

- **The file** (`AuditLog`, `common/auditlog.*`) knows nothing of ports: numbered lines of JSON, each with the SHA-256 of the one before it. It has its own mutex and calls nobody, so it goes last in the order of the locks: port, leases, log. It is in `common/` because `ostinato-cli audit verify` reads it with the same class.
- **Each entry opens the file**, which has to exist and to be as long as drone left it. With the file always open, Linux would go on writing in one that somebody deleted, and drone would send with no record.
- **`append()` or `appendLimited()`:** `opened`, `start`, `stop` and `closed` are always written. What a client can repeat without sending goes through the second one, 60 a minute of each event for each client: `MyService::logEvent()` gives its `peerKey()` as `from`, and a port leased by another has a count of its own. 32 counts of an event at most, and one more for the rest and for `auth_failed`, which anybody without the token can cause from many addresses.
- **A `start` is written before `backend->start()`,** under the write lock of the port (`MyService::logStart()`); if it cannot be, the port does not start. From then on the port has an open entry, and only `logStop()` closes it, once `state()` says that the transmit is over. Everything that stops a port calls `logStopCause()` first: it closes what had already ended by itself, so that this is not put down to who came late, and the first cause wins. `everySecond()` closes what ended by itself.
- **Whoever adds another way to start or to stop a port has to call them too,** or a `start` is left without its `stop`.
- **The destinations** (`TargetSummary`, `server/abstractport.h`) are gathered while the list is built, only with a log, with the reader of `checkTarget()` (`frameTarget()`): a start can use the list that an earlier `build` made.
- **The reason a client gets has no path in it;** the path goes to the standard error of drone.

## Jobs of the Controller

`JobManager` (`controller/jobmanager.*`, OST-504a, [ADR-0006](ADR-0006-controller.md)); what a client sees is in [CONTROLLER.md](CONTROLLER.md#jobs).

- **Threads.** A job that runs is a `QThread` with a `ScenarioRunner`. It touches neither the database, the audit log nor the registry: it leaves its phase and its counters under a mutex, and at the end its report, already written as JSON and with its SHA-256. Everything else is in the main thread, which learns of the end by a queued `finished()` (`JobManager::ended()`). `close()` does not depend on that signal: at the end of `main()` no event loop is left.
- **The order of a start:** the SHA-256 of the file, the checks, `job_started` in the log, `running` in the database, the thread. Whatever fails after `job_started` writes `job_ended`. The database has only `draft`, `running` and the ends; a `running` with no thread is `lost`, and `load()` marks it, with its `job_ended`, when the Controller starts.
- **One rule for the checks:** `checkFit()` (`runner/scenariorunner.h`) takes the speed and the manifest of a port and asks no drone. The runner calls it with what drone says at that moment, and the Controller with the copy of the registry (`AgentRegistry::portCopy()`). `isWantedPort()` is the one rule for which port a scenario means.
- **What a job asks of the runner that the CLI does not:** a lease or no run (`requireLease`), 5 s for each call (`callTimeoutMs`), the rate limit (`maxBitsPerSec`), and the counters of its own streams only, 1000 at a time (`ownStreamsOnly`), because no answer of drone may be over 1 MiB.
- **How the runner stops** (`stopPorts()`): one call for each drone with all its ports; those of the external engines last, with 20 s, because they are slow and not mute. A drone that has not answered once is not waited for again: its lease ends by itself. One without leases, which nothing else would stop, is asked once more, the last.
- **A port with TCP connections** (`astf`, OST-504b) is leased, waited for and stopped as the others, but the runner asks nothing about its streams and changes nothing of it: it starts it with `startAstf`. drone keeps the counters of the connections until the port starts again, so those of a port that this run did not start are not reported.

## Live events of the Controller

`GET /api/v1/jobs/{id}/events` (OST-505b, AUT-006, [CONTROLLER.md](CONTROLLER.md#live-events)) is the only route with a `live` function. `controller/jobevents.*` has who listens; `JobManager` says what happened.

- **One place lets in.** The verifier of Qt (`HttpApi::upgrade()`) asks `answer()`, as any request, and takes a 200 as a yes. It leaves the route, the id and the id of the key in the deadline of that connection; `takeUpgraded()`, a turn of the loop later, finds them by address and port, stops the deadline **without deleting it** (`watch()` counts the places with it) and calls `live`. `JobManager::listen()` asks `canListen()` again: several can be let in before the first one listens.
- **Who watches leaves half of the places:** `EventLimits::listeners` is half of all the connections, and `HttpApi::leavesPlaces()` looks at those of one address, also those let in that do not listen yet.
- **What Qt 6.12.1 does [observed]:** `passToNext()` loses the answer more than half of the times; `deny()` writes its text in the first line as it is, and leaves the connection open, so `upgrade()` closes it as `refuse()` does; making the WebSocket takes from the socket every signal that `watch()` had. With TLS and a limit to the room to read, what does not fit is not decrypted until more is asked for, which `QWebSocket` never does: `JobEvents` asks with `peek()`.
- **The thread of a job never touches a socket:** it leaves its phase and its counters under the mutex, as before, and queues a note for the main thread.
- **Nothing waits for who reads slowly.** The counters skip a listener with anything unsent; the states go to everybody, and there are few in a job.
- **The times are turns of the timer, not of a clock:** if the main thread is busy for a while, nobody is cut for not having answered meanwhile.

## Port leases of the Controller

`LeaseManager` (`controller/leasemanager.*`, OST-504c, [ADR-0006](ADR-0006-controller.md)); what a client sees is in [CONTROLLER.md](CONTROLLER.md#port-leases).

- **Threads.** The table is in the main thread and only in memory. Each request to a drone is a short `QThread` with a `DroneClient` of its own, which gets a copy of what it needs and leaves its result; the main thread reads it once the thread has ended (`LeaseManager::take()`). A lease has one request at a time, and `next` says what comes after it. A release waits for its turn and goes before the renewals (`pump()`).
- **The Controller never believes in a lease for longer than drone:** the term counts from before drone is asked, and a renewal without an answer leaves the end that comes first.
- **A new lease is asked for 30 s, and then renewed with the term that was asked for,** in the same connection: only drone knows the `lease_id` of an answer that is lost, so nobody could release it.
- **A job borrows the leases of the key that starts it.** `borrow()` says no or gives them, the one that ends first, first; `lend()` marks them once the job is in the table of those that run, and from then on nothing in the manager touches them. `JobManager::ended()` gives each one back: with the term that the runner says (`RunResult::returned`), as it was if the job did not get to ask for it (`borrowedAsked`), or lost. A job that was cut or threw says nothing, so all of its leases are lost. The Controller closes the jobs before the leases.
- **16 requests at once, and 4 for each drone:** a mute one keeps its turns for some 9 s, and with only the first limit it left the leases of the others without renewal.
- **The `lease_id` leaves the Controller for drone only.** `rpcRedactedDebugString()` hides it in the log of the RPC.

## Who gets in

OST-507c; what it does for whoever runs drone is in [SAFETY.md](SAFETY.md#who-gets-in).

- **The pause after a wrong token** is `AuthPause` (`rpc/authpause.h`), a table of 1024 addresses at most with no lock and no clock of its own. `checkClientVersion()` (`server/versioncheck.h`) asks it, compares the token and writes the result down; `MyService::checkVersion()` calls it under one mutex, so that 32 connections at once do not try 32 tokens. That mutex is never taken with the lock of a port, and it is free again before the audit log is written.
- **`peerKey()`** says who a peer is, for the pause and for the limit of connections: an IPv4 address (also when it comes mapped in IPv6), or the /64 of an IPv6 one.
- **`VersionCompatibility.retry_after_sec`** is only in a refusal by the pause. Without it the reply is the one of before, byte for byte. In the GUI it goes to `reconnectAfter`, between 1 and 60 s whatever drone says, and no dialog opens. Any other refusal stops the reconnection: `disconnected()` comes before the reply is handled, so the timer is already running and `reconnect = false` is not enough. While a reconnection waits (`PortGroup::isReconnectPending()`) both Connect and Disconnect are on, and `portGroupDataChanged` comes after the timer starts or stops, because the menu asks it.
- **The limit of connections** is in `RpcServer::incomingConnection()`, before the thread is made. A connection that is refused was never one: it does not count and emits neither `connectionClosed()` nor `lastClientDisconnected()`, which could stop transmits.
- **When it is full**, the oldest connection that has not passed `checkVersion` leaves its place to the new one: of the same `peerKey()` at the 32, of any at the 64. `RpcServer` knows a connection by its number (`Open` in `open_`) and never by a pointer, because it deletes itself in its own thread: it emits `placeNeeded(number)`, and the connection, in its thread, closes if it has not passed the check, as with the 10 s. If it had just passed, it stays, and `versionChecked()` says so to the server. One that is leaving does not count for the 64 and the 32, only for a maximum of 72 and 40, over which the new one is refused: without it, connections that pass the check just as they are asked to leave would add up.
- **The 10 s to pass the version check** are a timer of `RpcConnection`, started when the connection is, not with its first byte.

## Invariants of the GUI (from CLAUDE.md)

- `statsDock` is created at `client/mainwindow.cpp:129-135` and found again by `client/portstatswindow.cpp:349-358` (`findChild` and `tabifyDockWidget`). **[observed]**
- `kMainWindowLayoutVersion = 4` at `client/mainwindow.cpp:65`, used at :167 and :224; the key `kLayoutVersionKey` is at `client/settings.h:88`. **[observed]**
- `applyDefaultDockLayout` is at `client/mainwindow.cpp:385` and `arrangeBottomTabbedDocks` at `client/docklayout.cpp:28`. **[observed]**

## Build and CI

Linux presets `linux-release`, `linux-clang-release` and `linux-asan` are in `CMakePresets.json:45-80` (`linux-asan` at :74), and the CI matrix is at `.github/workflows/linux.yml:33`; the Windows job is `.github/workflows/windows.yml`. Since Phase 2 there are two more workflows: `.github/workflows/rust.yml` (rustfmt, clippy, tests and cargo-deny of `rust/`, on `ubuntu-24.04`) and `.github/workflows/fuzz.yml` (a daily cargo-fuzz run, 10 minutes per target, cron at `.github/workflows/fuzz.yml:9`). **[observed]**

## Decisions

- [ADR-0001-base.md](ADR-0001-base.md): this repository is the base of the product.
- [ADR-0002-stack.md](ADR-0002-stack.md): the technology stack.
- [ADR-0005-traffic-backend.md](ADR-0005-traffic-backend.md): the traffic backend contract and the engine capability manifest.
- [ADR-0006-controller.md](ADR-0006-controller.md): the controller, its storage, the port leases and the API keys.

## Tasks already applied

OST-002 `6be5dab`, OST-003 `7d77fde`, OST-004 `474157d`, OST-005 `7ffd90f`, OST-005b `4dec910`, OST-006 `d57e307`, OST-007 `5ba6842`, OST-008 `33a34e5`, OST-009 `6dfbddb`, OST-011 `8c924fe`, QJSEngine port `907649e`; Phase 2: OST-102 `159674b` (capture corpus), OST-101 `7317a68` (Rust toolchain, workspace, CXX smoke test), OST-103 `7a3a83b` (`ost-capture` reader), OST-104 `383af61` (fuzz harness), OST-105 `a212c69` (CXX bridge, C++ adapter), OST-106 `9c6ab43` (Preview import with comparison); Phase 3: OST-400 `c490abd` (TX baseline), OST-401 `125ed99` (`ostinato-cli`), OST-402 `f4846a2` (engine contract and capability manifest), OST-403 `1cba5c2` (PCAP engine), OST-404a `936c502` (scenarios), OST-404b `fdebbbb` (seeded generation), OST-404c `81c337b` (interleaved schedule report), OST-405 `c19c240` (sequence numbers), OST-406a `07624b5` (loss, duplicates, reordering), OST-406b `2e6ee27` (latency percentiles, IPDV), OST-406c `510d0ab` (achieved rate), OST-407a `117e632` (TRex STL), OST-407b `10aca07` (TRex ASTF), OST-407c `09e1a9b` (MoonGen), OST-408 `8710677` (agent, network cards, supervised jobs). See [FINDINGS-1.3.0.md](FINDINGS-1.3.0.md) for what each one fixed. **[observed]** in the git history.

## Target architecture

The Plan Maestro describes a target with a Rust capture core, a C++ engine and sandboxed scripts (sections 10, 16.2 and 17.2). **[documented]**

Of that target, the **Rust capture core exists and is the default import since OST-112**: `rust/crates/ost-capture` reads PCAP, PCAPNG and gzip in bounded batches, `rust/crates/ost-ffi` is its CXX bridge (contract v1, [FFI_CONTRACT.md](FFI_CONTRACT.md)), and `common/capture/` is the C++ adapter and the importer that turns packets into streams. The GUI uses it by default; the importer of 1.3.0 stays behind "Use the previous importer" until OST-115 ([IMPORT_COMPATIBILITY_REPORT.md](IMPORT_COMPATIBILITY_REPORT.md)). **[observed]** `common/pcapfileformat.cpp:532-536`.

Still only a target: the C++ engine and the sandboxed scripts, and a Rust reader inside `drone`. Everything else in this document describes the code as it is.
