# Findings of the 1.3.0 code: status now

Status: Phase 1 (OST-010), base commit 61c49b8, 2026-12-04.

The 17 findings of the Plan Maestro section 28 (F-01 to F-17) and the 12 upstream corrections of section 25.5 (R-01 to R-12, in the order of that table), each checked against the code of this repository now. Evidence tags: **[observed]** checked here with a `path:line`; **[documented]** from the Plan; **[not verified]**. Every `path:line` in the "Evidence now" columns is **[observed]** unless it is tagged otherwise. A phase marked "proposed" is a proposal of OST-010, not of the Plan. Status values: fixed, partial, open, n/a.

Phase 1 commits cited below: OST-002 PCAP import `6be5dab`; OST-003 signature parser `7d77fde`; OST-004 64-bit time `474157d`; OST-005 TX errors and T-Tag `7ffd90f`; OST-005b network input limits `4dec910`; OST-006 C++20 `d57e307`; OST-007 Qt 6.12.1 `5ba6842`; OST-008 Windows CI `33a34e5`; OST-009 Linux CI `6dfbddb`; OST-011 qmake removed `8c924fe`; QJSEngine port `907649e` and its fixes `9e43b7c`.

## Findings F-01 to F-17 (Plan section 28)

| ID | Finding | Status | Evidence now | Where fixed | What is left, phase |
|---|---|---|---|---|---|
| F-01 | PCAP import reads only classic PCAP v2.4 with Ethernet; other formats go through TShark | partial | magic and link type checks `common/pcapfileformat.cpp:236-243`; TShark conversion `common/pcapfileformat.cpp:194-212`, `common/pcapfileformat.cpp:612-638`; error message `common/pcapfileformat.cpp:554-557` | OST-002 (`6be5dab`) | native PCAPNG and other link types: Phase 2 |
| F-02 | gzip through an external process and a temporary file | open | `common/pcapfileformat.cpp:120-153`, `waitForFinished(-1)` at :147 | -- | streaming decompression with limits: Phase 2 |
| F-03 | `Q_ASSERT(inclLen <= snapLen)` is not a Release validation | fixed | `common/pcapfileformat.cpp:500-501`, `common/pcapfileformat.cpp:660-666`, `kMaxImportSnapLen` 262144 at `common/pcapfileformat.h:63`; tests `tests/tst_pcapimport.cpp:215`, :227, :240 | OST-002 | -- |
| F-04 | packet reading assumes sizes | partial | native path checks `common/pcapfileformat.cpp:495-496`, `common/pcapfileformat.cpp:645-685`; the PDML path ignores the result of `readPacket` (`common/pdmlreader.cpp:237`) | OST-002 | PDML result check: Phase 2 (proposed) |
| F-05 | unsigned timestamp delta underflows | fixed | `common/pcapfileformat.cpp:522-530`; test `tests/tst_pcapimport.cpp:255` | OST-002 | -- |
| F-06 | frame length `inclLen + 4` (FCS) is hard-coded | open | `common/pcapfileformat.cpp:515`; FIXME `common/pcapfileformat.cpp:736-737` | -- | explicit FCS policy: Phase 2 |
| F-07 | `pcap_sendpacket` result not checked before counting | fixed | `server/pcaptxthread.cpp:573-596`, `server/txpacket.h:46-48`; test `tests/tst_txpacket.cpp:89` | OST-005 (`7ffd90f`) | -- |
| F-08 | TX timing is software-scheduled, no achieved-rate report | partial | `server/pcaptxthread.cpp:71-88`; QPC on Windows `server/pcaptxthread.cpp:737-748`; `gettimeofday` elsewhere `server/pcaptxthread.cpp:762-766`; `CLOCK_MONOTONIC` only on Linux builds with `USE_NSEC_TIMESTAMP` (`server/timestamp.h:28-35`) | OST-004 (`474157d`): 64-bit differences | monotonic clock, achieved-rate report: Phase 3 |
| F-09 | T-Tag edits the frame buffer, which must be restored | partial | RAII restore `server/txpacket.h:57-71`, used at `server/pcaptxthread.cpp:573-575`; tests `tests/tst_txpacket.cpp:89-132`; the L4 checksum code is under `#if 0` at `server/pcaptxthread.cpp:508-510`, :521-545, :601-607 | OST-005 | decision and test for the L4 checksum: Phase 3 (proposed) |
| F-10 | signature parser reads past the start, GUID left uninitialized | fixed | `common/sign.cpp:257-291`, `common/sign.cpp:297-345`, outputs initialized at `common/sign.cpp:301-302`; caller `server/pcaprxstats.cpp:146-164`; test `tests/tst_sign.cpp:100` | OST-003 (`7d77fde`) | fuzzing: Phase 3 (proposed) |
| F-11 | mean latency and mean absolute delta are not IPDV (RFC 3393) or percentiles | open | `server/streamtiming.cpp:83-85`, jitter `server/streamtiming.cpp:135-142` | -- | histograms, percentiles, IPDV: Phase 3 |
| F-12 | timers and stale cleanup need a job-scoped lifecycle | partial | `server/streamtiming.cpp:41-63`, 30 s cleanup `server/streamtiming.cpp:164-199`, singleton `server/streamtiming.cpp:206-217`; no test | -- | job-scoped timing context and a start/stop stress test: Phase 3 |
| F-13 | `frameValue` builds one `QByteArray` per protocol and copies it | open | `common/streambase.cpp:586-590`, copy at :594-596 | -- | profile first: Phase 3 or 4 |
| F-14 | `findReplace` cannot locate a field inside a combo protocol | open | FIXME `common/streambase.cpp:621-622` | -- | path-aware field id: Phase 3 or 4 |
| F-15 | QtScript / QScriptEngine is legacy | partial | user scripts run on `QJSEngine` (`common/userscript.cpp:37`), with no interrupt, timeout or memory limit; drone also runs them (`common/CMakeLists.txt:85`, `common/CMakeLists.txt:117`, `common/protocolmanager.cpp:142-143`) | `907649e`, `9e43b7c` | QuickJS-NG with a sandbox: S2 |
| F-16 | little automated test coverage | partial | 18 Qt Test executables (`tests/CMakeLists.txt:14` onward); none for `.ossn`/`.ostm`; RPC covered only by the length limit (`tests/tst_netinput.cpp:209-242`) | OST-002 to OST-005b, OST-008, OST-009 | session, stream and RPC fixtures, fuzzing: S3 |
| F-17 | protobuf and session schemas are a compatibility contract | open | `common/protocol.proto:21`, `common/protocol.proto:24-34`; version gate `server/myservice.cpp:801-802`, `rpc/rpcconn.cpp:328-335`; `common/fileformat.proto:31-37`; `common/nativefileformat.cpp:157-162`; no fixtures | -- | old-session and RPC fixtures, migration path: Phase 2 |

## Upstream corrections R-01 to R-12 (Plan section 25.5)

| ID | Correction | Status | Evidence now | Where fixed | What is left, phase |
|---|---|---|---|---|---|
| R-01 | Promiscuous mode on Linux | partial | `server/linuxport.cpp:442-445`, `server/linuxport.cpp:181-182`; the capture fallback is only logged with `qDebug` (`server/pcapport.cpp:409-431`) | -- | test per interface and a visible message: Phase 3 (proposed) |
| R-02 | Exclusive control on Windows (crash) | open | `server/winpcapport.cpp:105-148` runs `bindconfig.exe`, which is not in the distribution or the SBOM; the crash is **[not verified]** | -- | reproduce, then decide: Phase 3 (proposed) |
| R-03 | Apply on a Turbo port without streams | n/a | Turbo is a stub here (`server/turbo.cpp:27-34`); an empty stream list goes through `server/abstractport.cpp:226-234` | -- | test of an empty apply: Phase 3 (proposed) |
| R-04 | Operating system proxy bypass | n/a | the client uses a plain `QTcpSocket` (`rpc/pbrpcchannel.cpp:77`) and the tree never sets a `QNetworkProxy` | -- | none |
| R-05 | IPv6 default prefix of RFC 5180 (2001:2::/48) | open | `client/devicegroupdialog.cpp:277-286` builds `2001:200:<id>::`; the Plan expects 2001:2::/48 **[documented]** | -- | change and test: Phase 3 (proposed) |
| R-06 | MAC resolution of the IPv4 broadcast | open | only multicast is mapped (`server/device.cpp:304-307`); the broadcast goes to ARP (`server/device.cpp:309-310`) | -- | map the broadcast to ff:ff:ff:ff:ff:ff, with a test: Phase 3 (proposed) |
| R-07 | TX duration above 35 minutes | partial | 64-bit differences (`server/timestamp.h`, `server/packetsequence.h:88`, `tests/tst_timestamp.cpp:55-92`); `usecDelay_` is still `long` (`server/packetsequence.h:91`, assigned at `server/pcaptxthread.cpp:120`); `loopDelay_` is 64-bit (`server/pcaptxthread.h:84`); not reproduced | OST-004 | 64-bit `usecDelay_` and a 36-60 minute run: Phase 3 (proposed) |
| R-08 | Capture on several ports | open | capture needs exactly one port (`client/portgroup.cpp:1735-1736`) | -- | later phase **[not verified]** |
| R-09 | Cancel of the PCAP import | partial | `cancel()` is connected at `client/port.cpp:627` and `client/mainwindow.cpp:602` (slot at `common/streamfileformat.h:69-70`); the flag is checked at `common/pcapfileformat.cpp:540`, :294 and `common/pdmlreader.cpp:282`, but not during the `waitForFinished(-1)` waits (`common/pcapfileformat.cpp:147`, :280, :364, :631) | -- | cancel at every stage: Phase 2 |
| R-10 | Units of the MLD Max Response Delay | partial | `common/mld.cpp:119-140`; `common/mldconfig.cpp:61-74`; `common/gmp.cpp:595`; no test | -- | round-trip tests of value and wire encoding: Phase 3 (proposed) |
| R-11 | `drone.ini` permissions and Linux themes | open | `server/drone_main.cpp:106-118`; there is no Linux package | -- | Linux packaging: Phase 4 or later **[not verified]** |
| R-12 | License wizard sync | n/a | there is no license feature in the tree | -- | none |

## Counts

17 findings: fixed 4 (F-03, F-05, F-07, F-10), partial 7 (F-01, F-04, F-08, F-09, F-12, F-15, F-16), open 6 (F-02, F-06, F-11, F-13, F-14, F-17). 12 corrections: partial 4 (R-01, R-07, R-09, R-10), open 5 (R-02, R-05, R-06, R-08, R-11), n/a 3 (R-03, R-04, R-12).
