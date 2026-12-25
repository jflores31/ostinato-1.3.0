# TX baseline (OST-400)

Status: done. Benchmarks of `tst_txbench` (2026-12-18, base commit `9481889`) and the live measurement of two drones on the loopback adapter (2026-12-22): `7132b35`, the `main` before Phase 1, and this build. Both were run again at the end of Phase 3 (2026-12-24, `8710677`), and `tst_txbench` at the end of delivery 4A of Phase 4: see the last two sections.

These are data of one PC, not a general result: a desktop with other programs running, so the benchmarks are the median of 7 runs of Qt Test and the live numbers the median of 3, and they still move from one session to the next: a few percent the benchmarks, up to 30 % the top speed on the loopback. What matters is the ratio between two builds measured in the same session.

## Why

OST-403 and OST-405 change the TX path. This is the measure they are compared with: the helpers of the TX loop and the build of the packet list on the one hand (no network, repeatable), and the packets a real drone sends through the loopback adapter on the other. The plan asks that the benchmarks do not get more than 10 % worse in the median without the report explaining it.

## Method

### `tst_txbench` (no network)

`tests/tst_txbench.cpp`, with `QBENCHMARK`. Every row also checks its result outside the measured loop, so with `-iterations 1` (what CTest runs, label `benchmark`) it is a plain test.

| Test | What is measured | What is checked |
|---|---|---|
| `sendTxPacket` | `sendTxPacket()` (`server/txpacket.h`) of 64 and 1518 bytes, with and without T-Tag, with a lambda instead of `pcap_sendpacket` | one send per call, packet identical afterwards |
| `sendQueueResult` | `sendQueueResult<Hdr>()` of a buffer of 13107 records of 16 + 64 bytes (1 048 560 bytes, the most that fits in 1 MiB): all sent, and cut one byte short of the end (then it walks the records) | packets, bytes, failures and overhead |
| `interleavedSchedule` | `forEachInterleavedPacket()` (`server/packetlistcount.h`), 10 and 1000 equal streams at 100 pps for 1 s | `Added` visits = streams x 100 |
| `updatePacketList` | `AbstractPort::updatePacketList()` (`server/abstractport.cpp`, the real one) on a `BenchPort` (`tests/benchport.h`: no pcap, each packet copied into one reused buffer and counted); streams Ethernet II + IPv4 + UDP + payload, frame of 64 bytes (60 without the FCS), fixed MAC addresses | packets added to the list, packet sets, bytes, no error flags |

The four rows of `updatePacketList` and the number each one must add (formula in the test, next to the value):

| Row | Packets added | Why |
|---|---|---|
| sequential, 1 stream of 1000 packets, fixed length | 1 | 1 distinct frame: x = 1, n = 1000, y = 0 |
| sequential, 1 stream of 1000, random length 64-1518 | 1000 | 1000 distinct frames: x = 1000, n = 1, y = 0 |
| sequential, 10 000 streams of 10 | 10 000 | 1 per stream |
| interleaved, 1000 streams at 10 pps | 100 000 | 1000 streams x 10 pps x the 10 s list |

`qDebug()` is dropped during the test (drone logs only with `-d`). `BenchPort` keeps the smallest packet set of `AbstractPort` (1 packet); a real port puts at least 256 packets in a set on Windows and 16 on Linux (`minPacketSetSize_`), or all those of the stream if they are fewer. `AbstractPort` is compiled from `server/`, unchanged, with `server/streamtiming.cpp`, `devicemanager.cpp`, `device.cpp`, `emuldevice.cpp`, `packetbuffer.cpp` and the host device files of the platform (each one is empty on the other platforms).

The test also checks `rpcSyncCall()` (`rpc/rpcsynccall.h`) against an `RpcServer` on 127.0.0.1 inside the test: a reply, a reply that comes after the deadline (the call is cancelled and its done runs later; ASan checks that nothing freed is written) and a channel that never connects.

### `txbenchtool` and `run-txbench.ps1` (live, loopback)

`txbenchtool` (`tests/txbenchtool.cpp`, not a CTest test) talks RPC to a drone, as the GUI does (`checkVersion` with `rpc_features = 1`, so it also speaks to the 1.3.0 drone in v1), finds the loopback port, and exits with 2 without changing anything if the port is not the loopback (`NPF_Loopback` in the name on Windows, `lo` on Linux) or if drone is not at a loopback address. Per run it deletes the streams of the port, sets the transmit mode, adds the streams (one `addStream` and one `modifyStream` each), calls `build`, `startTransmit`, polls `getStats` every 100 ms until the port stops (or 30 s: `stopTransmit`, `partial`), reads the counters (the difference with those before the run) and `getStreamStats`, and deletes the streams. drone copies the counters of the TX thread to the port once a second, so the tool takes them when two reads 1.2 s apart are the same. It prints one JSON line and appends it to the file of `--json`.

`tests/txbench/run-txbench.ps1` (Windows PowerShell 5.1) starts one drone with the `drone.ini` of its folder, after checking that `RpcServer/Address` is `127.0.0.1` and `PortList/Include` is only the loopback adapter (`tests/txbench/drone.ini` is the template), runs the tool once per scenario and run, adds the CPU seconds, the peak working set and the peak committed memory of drone to each line (the peaks count since drone started), and stops only the drone it started. It writes only in `out/txbench/results/`.

| Scenario | Mode | Streams | Rate of each | Packets of each |
|---|---|---|---|---|
| `single-topspeed` | sequential, each stream goes to the next | 1 | 1 000 000 pps | 2 000 000 |
| `single-10k` | sequential, each stream goes to the next | 1 | 10 000 pps | 100 000 |
| `interleaved-1000` | interleaved | 1000 | 10 pps | 100 (the list is 10 s) |
| `sequential-10000` | sequential, each stream goes to the next | 10 000 | 10 000 pps | 10 |

All frames are 64 bytes, with both MAC addresses at zero; the first stream ends in a signature. An interleaved list goes round until it is stopped (`setPacketListLoopMode(true)`), so for that scenario the tool stops the port when one pass (100 000 packets) has been counted.

### Two things the loopback asks for, and what it does not measure

- **A signature in the first stream.** `7132b35` sends each packet sequence of 1 s or less with `pcap_sendqueue_transmit` when no packet of the list has a T-Tag (`server/pcaptxthread.cpp:323` there). The Npcap loopback adapter rejects that queue (OST-020, B6): the call returns 0 bytes, and `7132b35` counts the packets as sent. What counts is the length of each sequence (256 packets in `single-10k`: 25 ms), not of the scenario. With a signature in the list both drones send packet by packet, and the two builds are compared on the same path.
- **Zero MAC addresses.** The link type of the adapter is DLT_NULL: the first 4 bytes of a frame are read as the address family. A destination MAC that starts with `02:00:00:00` is AF_INET, no IPv4 header follows, and every send fails with error 87. Family 0 is accepted.

**The loopback therefore does not measure `pcap_sendqueue_transmit`**: that path is left for OST-709, on an adapter that takes send queues.

### Where the numbers have a limit

- `tx_seconds` comes from the polls (100 ms), because drone only reports `tx_duration` with stream statistics on, and these add a signature to the frames; the JSON line says it in `tx_seconds_source`. On runs of 5 to 10 s that is 1 to 2 %.
- `drone.exe -d` writes `qDebug()` lines in the build of the packet list; the runs below are without it (`run-txbench.ps1 -NoDroneLogs`).
- `7132b35` counts a packet as sent without looking at the result of `pcap_sendpacket` (F-07), so its `tx_pkts` does not prove that the frames went out. The evidence is indirect: at top speed it takes 2.5 to 3.0 us per packet; this build, which counts only what was accepted, takes 2.4 to 3.9 us for accepted frames and 6.4 to 7.2 us for rejected ones. The Rx counters of the port cannot tell: drone sends with the handle of its Rx monitor, which does not see its own packets.

## Environment

- Intel Core i5-10400 (6 cores, 12 threads), 40 GiB, power plan Balanced; Windows 11 Enterprise LTSC 2024, build 26100; Npcap 1.89.
- This build: `msvc-release` of `9481889` (MSVC 14.51, Qt 6.12.1, protobuf 36.2), installed with `cmake --install`. OST-400 changes no product code.
- `7132b35`: its own `msvc-release` preset (Qt 6.8.3, protobuf 3.21.12), from a `git archive`. One change: the update check at startup (`Updater`, an HTTP request to the internet, removed from this repository by OST-019) is left out. It does not touch the TX.
- The benchmarks ran from the build tree; no other test ran during any measurement.

## `tst_txbench -median 7`

Command: `out/build/msvc-release/tst_txbench.exe -median 7` (`QT_QPA_PLATFORM=offscreen`), 17 passed, 0 failed. The last column is `linux-release` (GCC 13, Ubuntu 24.04 in WSL 2 on the same PC, 2026-12-22, 17 passed): a reference for later runs of that build, not a comparison of the two systems. Time of one call:

| Test | Row | `msvc-release` | `linux-release` |
|---|---|---|---|
| `sendTxPacket` | 64 bytes | 4.1e-06 ms | 4.8e-06 ms |
| `sendTxPacket` | 64 bytes, T-Tag | 4.3e-06 ms | 4.6e-06 ms |
| `sendTxPacket` | 1518 bytes | 3.9e-06 ms | 4.5e-06 ms |
| `sendTxPacket` | 1518 bytes, T-Tag | 4.5e-06 ms | 4.9e-06 ms |
| `sendQueueResult` | all sent | 5.1e-06 ms | 5.4e-06 ms |
| `sendQueueResult` | last one cut (walks the 13107 records) | 53e-03 ms | 58e-03 ms |
| `interleavedSchedule` | 10 streams | 12.7e-03 ms | 11e-03 ms |
| `interleavedSchedule` | 1000 streams | 1.2 ms | 1.0 ms |
| `updatePacketList` | sequential, 1 stream of 1000, fixed length | 0.23 ms | 0.16 ms |
| `updatePacketList` | sequential, 1 stream of 1000, random length 64-1518 | 240 ms | 165 ms |
| `updatePacketList` | sequential, 10 000 streams of 10 | 2246 ms | 1656 ms |
| `updatePacketList` | interleaved, 1000 streams at 10 pps | 311 ms | 220 ms |

`sendTxPacket` and `sendQueueResult` (all sent) are a few nanoseconds: they are bounded by the call, not by the packet. The rows that matter for OST-403 and OST-405 are the three big `updatePacketList` ones; they build every distinct frame with `StreamBase::frameValue()` (F-13), which is the likely cost, not yet profiled.

## Live measurement (loopback)

Command, once per drone, one after the other (`7132b35` first): `run-txbench.ps1 -DroneDir <drone> -Tool <txbenchtool.exe> -Label <text> -NoDroneLogs`. 12 of 12 runs of each drone ended without an error and none was partial. The sequential scenarios counted exactly the expected packets; `interleaved-1000` counted 102 001 to 110 001, because its list goes round until the tool stops it.

Medians of 3 runs:

| Scenario | Drone | pps | tx_seconds | build_ms | CPU s | peak working set | peak committed |
|---|---|---|---|---|---|---|---|
| `single-topspeed` | `7132b35` | 336 544 | 5.94 | 1.9 | 5.70 | 18.4 MiB | 6.1 MiB |
| | this build | 414 785 | 4.82 | 1.1 | 4.77 | 21.6 MiB | 7.1 MiB |
| `single-10k` | `7132b35` | 9 906 | 10.10 | 1.1 | 10.03 | 18.5 MiB | 6.1 MiB |
| | this build | 9 941 | 10.06 | 1.2 | 10.05 | 21.7 MiB | 7.2 MiB |
| `interleaved-1000` | `7132b35` | 10 082 | 10.23 | 304 | 10.86 | 38.1 MiB | 45.4 MiB |
| | this build | 10 076 | 10.83 | 299 | 11.58 | 41.2 MiB | 46.3 MiB |
| `sequential-10000` | `7132b35` | 9 849 | 10.15 | 2419 | 16.77 | 77.4 MiB | 10 084 MiB |
| | this build | 9 875 | 10.13 | 2340 | 16.83 | 127.0 MiB | 1 604 MiB |

What it says:

- **No regression in the rate.** The three scenarios with a fixed rate are within 0.4 % of each other and within 2 % of the target. The CPU seconds of `interleaved-1000` follow the packets each run sent: 0.105 to 0.106 ms per packet in both drones.
- **Top speed: not slower, and no more than that.** The runs were 331 to 397 kpps for `7132b35` and 374 to 423 kpps for this build, but an earlier session the same day, without the signature, gave 259 to 339 kpps for this build. The difference is inside the noise.
- **Both drones use a whole core at 10 kpps:** the wait between packets is a busy loop with the high rate accuracy, the default.
- **Memory of `sequential-10000`.** The working set grows 64 % and the committed memory drops 84 %. `7132b35` reserves 1 MiB for each packet sequence, one per stream here; this build reserves what the packets of the set can take (160 KiB for 10 packets), and its packet list has a limit. The larger working set is not profiled; the likely cause is the heap touching more pages of the smaller blocks.
- The working set of an idle drone is 3 MiB larger, not profiled either; Qt and protobuf changed between the two builds.

### Every run

| Scenario | Drone | Run | tx_pkts | tx_seconds | pps | build_ms | CPU s |
|---|---|---|---|---|---|---|---|
| `single-topspeed` | `7132b35` | 1 | 2000000 | 6.04 | 330941 | 1.9 | 5.83 |
| `single-topspeed` | `7132b35` | 2 | 2000000 | 5.04 | 396829 | 1.9 | 5.02 |
| `single-topspeed` | `7132b35` | 3 | 2000000 | 5.94 | 336544 | 1.7 | 5.70 |
| `single-topspeed` | this build | 1 | 2000000 | 5.35 | 374170 | 1.4 | 5.31 |
| `single-topspeed` | this build | 2 | 2000000 | 4.82 | 414785 | 1.1 | 4.77 |
| `single-topspeed` | this build | 3 | 2000000 | 4.72 | 423460 | 1.1 | 4.67 |
| `single-10k` | `7132b35` | 1 | 100000 | 10.16 | 9846 | 3.3 | 10.03 |
| `single-10k` | `7132b35` | 2 | 100000 | 10.09 | 9906 | 1.1 | 10.12 |
| `single-10k` | `7132b35` | 3 | 100000 | 10.05 | 9949 | 1.1 | 10.02 |
| `single-10k` | this build | 1 | 100000 | 10.05 | 9953 | 1.3 | 10.06 |
| `single-10k` | this build | 2 | 100000 | 10.06 | 9941 | 1.1 | 10.03 |
| `single-10k` | this build | 3 | 100000 | 10.07 | 9928 | 1.2 | 10.05 |
| `interleaved-1000` | `7132b35` | 1 | 108001 | 10.71 | 10082 | 303.8 | 11.39 |
| `interleaved-1000` | `7132b35` | 2 | 102001 | 10.11 | 10093 | 311.6 | 10.86 |
| `interleaved-1000` | `7132b35` | 3 | 103001 | 10.23 | 10070 | 303.5 | 10.80 |
| `interleaved-1000` | this build | 1 | 109001 | 10.83 | 10066 | 324.0 | 11.58 |
| `interleaved-1000` | this build | 2 | 102001 | 10.12 | 10080 | 297.0 | 10.72 |
| `interleaved-1000` | this build | 3 | 110001 | 10.92 | 10076 | 298.6 | 11.59 |
| `sequential-10000` | `7132b35` | 1 | 100000 | 10.18 | 9822 | 2396.7 | 16.77 |
| `sequential-10000` | `7132b35` | 2 | 100000 | 10.15 | 9857 | 2431.0 | 16.58 |
| `sequential-10000` | `7132b35` | 3 | 100000 | 10.15 | 9849 | 2418.6 | 17.11 |
| `sequential-10000` | this build | 1 | 100000 | 10.13 | 9875 | 2350.6 | 16.78 |
| `sequential-10000` | this build | 2 | 100000 | 10.15 | 9854 | 2340.0 | 17.09 |
| `sequential-10000` | this build | 3 | 100000 | 10.07 | 9933 | 2321.2 | 16.83 |

## End of Phase 3: the benchmarks again

2026-12-24, `8710677` (OST-408), same PC and same command. The plan asks that no benchmark gets more than 10 % worse in the median without an explanation here. Time of one call:

| Test | Row | `msvc-release` before | now | `linux-release` before | now |
|---|---|---|---|---|---|
| `sendTxPacket` | 64 bytes | 4.1e-06 ms | 4.3e-06 ms | 4.8e-06 ms | 4.0e-06 ms |
| `sendTxPacket` | 64 bytes, T-Tag | 4.3e-06 ms | 5.2e-06 ms | 4.6e-06 ms | 4.5e-06 ms |
| `sendTxPacket` | 1518 bytes | 3.9e-06 ms | 4.3e-06 ms | 4.5e-06 ms | 4.0e-06 ms |
| `sendTxPacket` | 1518 bytes, T-Tag | 4.5e-06 ms | 5.2e-06 ms | 4.9e-06 ms | 4.5e-06 ms |
| `sendTxPacket` | 64 bytes, sequence (new) | -- | 21e-06 ms | -- | 24e-06 ms |
| `sendTxPacket` | 1518 bytes, sequence (new) | -- | 21e-06 ms | -- | 21e-06 ms |
| `sendQueueResult` | all sent | 5.1e-06 ms | 5.0e-06 ms | 5.4e-06 ms | 4.7e-06 ms |
| `sendQueueResult` | last one cut | 53e-03 ms | 47e-03 to 53e-03 ms | 58e-03 ms | 50e-03 ms |
| `interleavedSchedule` | 10 streams | 12.7e-03 ms | 12e-03 ms | 11e-03 ms | 8.9e-03 ms |
| `interleavedSchedule` | 1000 streams | 1.2 ms | 1.1 to 1.2 ms | 1.0 ms | 0.88 ms |
| `txWindowsMark` (new) | | -- | 4.4e-06 ms | -- | 4.3e-06 ms |
| `updatePacketList` | sequential, 1 stream of 1000, fixed length | 0.23 ms | 0.24 ms | 0.16 ms | 0.14 ms |
| `updatePacketList` | sequential, 1 stream of 1000, random length 64-1518 | 240 ms | 253 ms | 165 ms | 136 ms |
| `updatePacketList` | sequential, 10 000 streams of 10 | 2246 ms | 2234 ms | 1656 ms | 1493 ms |
| `updatePacketList` | interleaved, 1000 streams at 10 pps | 311 ms | 302 ms | 220 ms | 201 ms |

How the "now" of `msvc-release` was taken: the first full run gave the rows of a few nanoseconds 50 to 80 % slower, with a large deviation, and `interleavedSchedule` 10 to 17 %. Those three tests were run four more times and gave the same values each time, the ones of the table (the mode of the four, or their range); the other rows are of the full run. `linux-release` is one full run.

- **The build of the packet list did not get slower:** at most 5.4 % in Windows, inside the noise, and faster in Linux.
- **A packet with a T-Tag takes 0.7 to 0.9 ns more in Windows** (16 to 21 %), and one of 1518 bytes without it 0.4 ns more (10 %): the only rows at 10 % or over. The likely cause is that `sendTxPacket()` now first looks whether the packet carries a sequence number and calls a second function (OST-405); it was not isolated, and Linux does not show it. It is 0.04 % of the 2.4 us or more that one send takes on the loopback, and only one packet per stream and second has a T-Tag.
- **A sequence number costs about 17 ns per packet**, only in streams that ask for it.

### Live, the drone of OST-400 and the final one

2026-12-24, one after the other in the same session (`9481889` first), same command, tool and scenarios as above: 24 of 24 runs ended without an error, none partial, and the sequential scenarios counted exactly the expected packets. Medians of 3 runs:

| Scenario | Drone | pps | tx_seconds | build_ms | CPU s | peak working set | peak committed |
|---|---|---|---|---|---|---|---|
| `single-topspeed` | `9481889` | 389 839 | 5.13 | 1.7 | 5.11 | 21.8 MiB | 7.5 MiB |
| | `8710677` | 441 880 | 4.53 | 1.1 | 4.59 | 21.8 MiB | 7.1 MiB |
| `single-10k` | `9481889` | 9 939 | 10.06 | 1.2 | 10.05 | 22.0 MiB | 7.5 MiB |
| | `8710677` | 9 941 | 10.06 | 1.1 | 10.06 | 21.9 MiB | 7.1 MiB |
| `interleaved-1000` | `9481889` | 10 086 | 10.31 | 297 | 11.08 | 41.3 MiB | 46.5 MiB |
| | `8710677` | 10 082 | 10.41 | 301 | 11.11 | 41.5 MiB | 46.4 MiB |
| `sequential-10000` | `9481889` | 9 842 | 10.16 | 2311 | 16.42 | 127.0 MiB | 1 604 MiB |
| | `8710677` | 9 849 | 10.15 | 2427 | 16.50 | 128.0 MiB | 1 605 MiB |

- **No regression in the rate:** the three scenarios with a fixed rate are within 0.1 % of each other, with the same CPU and memory.
- **Top speed: not slower, and no more than that.** 321 to 423 kpps for `9481889`, whose first run was the slowest of all, and 432 to 442 kpps for `8710677`: the spread between runs is as large as the difference.
- **`build` of 10 000 streams takes 5 % more** (2379 to 2439 ms against 2270 to 2332 ms: the ranges do not overlap). It is under the 10 % of the plan, and `updatePacketList` of the same list does not show it (2234 ms against 2246 ms). Not isolated: it may be the rest of the call or the order of the two drones.
- `run` of `ostinato-cli` on the same adapter, 5000 packets at 1000 pps: 999.45 pps achieved (-0.05 %).

## End of 4A (Phase 4): `tst_txbench`

2026-12-24, same PC, `msvc-release`. The build of the end of Phase 3 (the TX code of `f963b9a`) and the one of `7116cf6` were run in turns, one at a time: the short tests three times each with `-median 7`, `updatePacketList` twice each with `-median 3`. The third column is the same code with F-41 fixed ([FINDINGS-1.3.0.md](FINDINGS-1.3.0.md)), one run with `-median 7`. Time of one call:

| Test | Row | `f963b9a` | `7116cf6` | F-41 fixed |
|---|---|---|---|---|
| `updatePacketList` | sequential, 1 stream of 1000, fixed length | 0.22 ms | 0.21 ms | 0.022 ms |
| `updatePacketList` | sequential, 1 stream of 1000, random length 64-1518 | 218 ms | 211 ms | 16 ms |
| `updatePacketList` | sequential, 10 000 streams of 10 | 2160 ms | 2180 ms | 238 ms |
| `updatePacketList` | interleaved, 1000 streams at 10 pps | 293 ms | 293 ms | 98 ms |

- **The limits, the audit log and the leases cost nothing measurable:** every row, the ones of `sendTxPacket`, `sendQueueResult`, `interleavedSchedule` and `txWindowsMark` included, is between 5.2 % faster and 0.8 % slower than at the end of Phase 3.
- **A list of destinations** (`Safety/AllowedTargets`) adds 26 ms to the 98 ms of the interleaved list of 100 000 packets, and 0.6 ms to the 16 ms of the 1000 frames of random length.
- **Where the time of a frame went** (F-13 and F-41), 1000 frames of 64 bytes with MAC, IPv4, UDP and payload: 200 ms, of which 0.4 ms were the `QByteArray` of each protocol and their copies, and more than 180 ms the text of a log that drone drops. Without that text, 14 ms.
- Not measured: a live drone. The time that `build` takes there has to go down with that of `updatePacketList`; the rate that is sent does not depend on it.
