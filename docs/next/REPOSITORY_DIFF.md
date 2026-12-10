# Repository diff: upstream after 1.3.0 and hhubb22

Status: Phase 1 (OST-010), base commit 61c49b8, 2026-12-04.

Common ancestor, unique commits and diff summary of the two repositories that could contribute code (Plan Maestro section 16.2, "REPOSITORY_DIFF.md"), with every commit classified. Evidence tags: **[observed]** checked in the audit clone `out/audit/ostinato-upstream.git` (read only) or in this repository, with a `path:line` or the git command; **[documented]** from the Plan Maestro; **[not verified]**. Commands are run as `git --git-dir=out/audit/ostinato-upstream.git <command>`; see [SOURCE_PROVENANCE.md](SOURCE_PROVENANCE.md) for how the clone is laid out. **No commit is brought in by this document.**

## General data

| Item | Value | Evidence |
|---|---|---|
| Tag `v1.3.0` | commit `eb9d5eaf1ac00b446ec13fdcf605959c5d78194b` | **[observed]** `git rev-parse v1.3.0^{commit}` |
| Common ancestor of the tag and hhubb22 | `eb9d5eaf1ac00b446ec13fdcf605959c5d78194b` (the tag) | **[observed]** `git merge-base v1.3.0 hhubb22/master` |
| Common ancestor of upstream `master` and hhubb22 | `318fe124bfac98091f67e4adb9037c208e87d89c` "Suggest disabling intelligent import if pcap diff" (2024-02-02) | **[observed]** `git merge-base master hhubb22/master` |
| Upstream `master` | `9460b067efa7f423fd07b314f9138b79cab39d77` (2024-04-14); `git log hhubb22/master..master` lists only `9460b06` and `e5c8018`, the two commits that delete the code | **[observed]** |
| hhubb22 `master` | `e9ef0e88ada49cc3b296634353a6d6130e7e237a` (2026-07-19); no tags | **[observed]** `git for-each-ref refs/remotes/hhubb22`, `git tag --points-at hhubb22/master` |
| Upstream commits after `v1.3.0`, without the two deletions | 15 (`git log v1.3.0..318fe12`); all of them are also in hhubb22 | **[observed]** |
| hhubb22 commits after the common ancestor with upstream | 45 (`git log 318fe12..hhubb22/master`; also `git log master..hhubb22/master`) | **[observed]** |
| hhubb22 against `v1.3.0` | `git diff --shortstat v1.3.0...hhubb22/master`: 178 files changed, 18616 insertions, 807 deletions | **[observed]** |
| Added, deleted, renamed | `git diff --find-renames --name-status v1.3.0...hhubb22/master`: 114 added, 64 modified, 0 deleted, 0 renamed | **[observed]** |
| Where the 114 added files are | `common` 39 (33 of them are the Qt-free shims in `common/qtfree/`), `desktop` 38, `test` 11, `rpc` 9, `client` 5, repository root 4, `controller` 3, `.github` 2, `.agents` 1, `server` 1, `extra` 1 | **[observed]** same command, counted by first path component |
| License | `COPYING` of hhubb22 `master` is the GNU GPL version 3 text | **[observed]** `git show hhubb22/master:COPYING` |
| Not a GitHub fork | stated in the audit brief; **[not verified]** here (the clone has no GitHub metadata) | **[documented]** OST-010 brief |
| What hhubb22 itself says | `BUILDING.md` (lines 3-11) says CMake is the supported build, qmake unsupported, Qt 5.7 or newer, QuickJS-NG 0.15.1; lines 156-157 say Windows builds have not been validated | **[observed]** `git show hhubb22/master:BUILDING.md`; same as the Plan section 17 and R60 |

## Classes

- `port-candidate`: fixes something that also fails here. Checked in this repository's code with a `path:line`, and a phase or task is proposed (proposals are **[not verified]** against the Plan: the Plan does not list these commits).
- `phase-reference`: not for copying now; useful as reference for a planned phase.
- `equivalent`: already done here in another way; our commit or file is cited.
- `not-applicable`: specific to Qt 5, qmake, Electron/Svelte, Docker, agent setup files, version bumps or deletions.

## Counts

| Class | Upstream (15) | hhubb22 (45) | Total (60) |
|---|---|---|---|
| `port-candidate` | 4 | 1 | 5 |
| `phase-reference` | 5 | 24 | 29 |
| `equivalent` | 1 | 6 | 7 |
| `not-applicable` | 5 | 14 | 19 |
| Total | 15 | 45 | 60 |

The two upstream commits that delete the code (`e5c8018`, `9460b06`) are outside the 15 and are `not-applicable`.

## Method

For every commit: `git show --stat` (here read as `git log --shortstat` plus `git show --name-status` for the file list), and the full diff for the ones that touch behavior: the six upstream code commits, `ee71a62`, `1056c17`, `581f703`, `aa07395`, `8322968`, `c2903df` and the RPC part of `bfdf402`. The rest were classified from the subject and the files touched, which is a weaker check. For `port-candidate`, our code was opened and the line that shows the bug or the gap is cited. For `equivalent`, our commit or file is cited. "Files" is the number of files the commit touches. Authors are the names in the public history. The Date column is the author date. Nine upstream commits have an author date in 2022 and a commit date of 2023-11-16 (`git --git-dir=out/audit/ostinato-upstream.git log --format='%h %ad %cd' --date=short v1.3.0..318fe12`).

## Upstream, 15 commits after `v1.3.0`

| SHA | Date | Author | Subject | Files | Class | Reason |
|---|---|---|---|---|---|---|
| `d067019` | 2023-11-08 | Srivats P | Bump to next dev version 1.4.0-dev | 1 | `not-applicable` | Changes `version.pri` (qmake), which this repository removed in `8c924fe`; the version lives in `CMakeLists.txt:3` and is 1.3.0 by design (`1.3.0-custom.N`). |
| `483f7fb` | 2023-11-08 | Srivats P | Fix empty port stats when viewing rsvd ports only | 2 | `equivalent` | The fix makes the proxy read the user row `e_INFO_USER` instead of row 0. Here `client/portstatsproxymodel.h:44` reads `e_INFO_USER` (`client/portstatsmodel.h:71`; the baseline read row 0, `git show 0b45670:client/portstatsproxymodel.h`), done by `489d5af`. |
| `f535066` | 2022-11-14 | Srivats P | Prepare to extract libostfile from libostprotogui | 1 | `not-applicable` | Adds a qmake `.pro` (`common/ostfile.pro`); this build is CMake. |
| `c285e91` | 2022-11-14 | Srivats P | Extract libostfile from libprotogui | 5 | `not-applicable` | Only qmake project files (`ost.pro`, `client/ostinato.pro`, `common/ostprotogui.pro`, `test/test.pro`). |
| `8c58d86` | 2022-11-15 | Srivats P | Prep to move PcapOptions UI into separate files | 2 | `phase-reference` | Adds `common/pcapfileformatoptions.*`. Importer and options dialog are still one unit here (`common/streamfileformat.cpp:38` `openOptionsDialog()`): a reference for separating the file formats from the GUI before a new importer (Phase 2). |
| `f779b01` | 2022-11-15 | Srivats P | Extract pcapfileformatoptions into separate files | 5 | `phase-reference` | Moves the PCAP options dialog out of `common/pcapfileformat.cpp`; same reason as `8c58d86`. |
| `7143586` | 2022-11-16 | Srivats P | Rename pcapfileformatoptions to pcapoptionsdialog | 4 | `phase-reference` | Rename of the same files; same reason. |
| `8f89c57` | 2022-11-16 | Srivats P | Extract file format UI code into separate files | 12 | `phase-reference` | Adds `common/fileformatoptions.*` and edits `client/mainwindow.cpp` and `client/port.cpp`; the clearest model of the split. |
| `f3dccb9` | 2022-11-16 | Srivats P | Move spinBoxDelegate back to ostprotogui | 2 | `not-applicable` | Only qmake `.pro` files. |
| `23ee0e6` | 2022-11-17 | Srivats P | Extract libostfilegui out of libostfile | 7 | `phase-reference` | Completes the split of file formats and their GUI into two libraries (`common/ostfilegui.pro`); the module boundary is the reference, the `.pro` files are not. |
| `469e0b0` | 2022-11-18 | Srivats P | Simplify .pro file by removing some duplication | 3 | `not-applicable` | qmake only. |
| `cf84060` | 2023-11-23 | Srivats P | Start/stop the txStats thread along with txThread | 1 | `port-candidate` | Here the TX stats thread is started in the `PcapTransmitter` constructor and stopped in its destructor, with the same TODOs the commit removes (`server/pcaptransmitter.cpp:30`, `server/pcaptransmitter.cpp:38`), while `start()` and `stop()` only touch the TX thread (`server/pcaptransmitter.cpp:127-135`). Proposed: a server hardening task in Phase 3, with F-08 (`FINDINGS-1.3.0.md`). |
| `f185ceb` | 2023-11-24 | Srivats P | Stop thread if still running in destructor | 2 | `port-candidate` | `PortCapturer::~PortCapturer` closes the capture file without stopping the thread (`server/pcapport.cpp:402-405`); `EmulationTransceiver::~EmulationTransceiver` calls `stop()` without checking (`server/pcapport.cpp:550-553`) and logs "Receive stop requested but is not running!" for it (`server/pcapport.cpp:741`); `~PcapTransmitter` stops the stats thread but never the TX thread (`server/pcaptransmitter.cpp:36-39`). Proposed: same Phase 3 task as `cf84060`. |
| `b3ac5f8` | 2024-01-19 | Srivats P | Add support for RARP | 3 | `port-candidate` | A feature gap: ARP opcodes 3 and 4 and the RARP name and EtherType 0x8035 are missing (`common/arp.cpp:64`, `common/arp.cpp:69`, `common/arp.cpp:98`, `common/arpconfig.cpp:31-32`). Low priority; proposed: a protocol task after Phase 3, with a test of the wire bytes. |
| `318fe12` | 2024-02-02 | Srivats P | Suggest disabling intelligent import if pcap diff | 1 | `port-candidate` | A hint is missing in the message of the PDML diff (`common/pcapfileformat.cpp:477`). Proposed: with the importer work of Phase 2 (F-01, F-02, F-04). |

## hhubb22, 45 commits after `318fe12`

Authors "Amp" and "KakenHe" and "Doby Asa" are the names in the public history; "google-labs-jules[bot]" is a bot account name.

| SHA | Date | Author | Subject | Files | Class | Reason |
|---|---|---|---|---|---|---|
| `2045f0e` | 2025-04-08 | Doby Asa | ci: add Linux C++ CI build workflow | 1 | `equivalent` | `.github/workflows/linux.yml` (`6dfbddb`): GCC, Clang and ASan/UBSan on Ubuntu 24.04, with CMake. |
| `48f9be1` | 2025-04-08 | Doby Asa | ci: add Windows C++ CI build workflow | 1 | `equivalent` | `.github/workflows/windows.yml` (`33a34e5`). |
| `d795526` | 2025-04-08 | Doby Asa | ci: remove Windows C++ CI Build workflow | 1 | `not-applicable` | Removes the file the previous row added. |
| `fed62fa` | 2025-05-21 | google-labs-jules[bot] | I've added a `BUILDING.md` file with compilation instructions for Linux and Windows. | 1 | `not-applicable` | Instructions for Qt 5 and qmake/CMake mixed (Plan section 24.3); the Qt 6 steps are in `README.md` and `CLAUDE.md`. |
| `b384b1a` | 2026-07-18 | KakenHe | build: add CMake build alongside qmake | 9 | `equivalent` | Our CMake build (`291b3a6`, `74d3ed3`, root `CMakeLists.txt`). Its one source change, the include guard of `common/ipv6addressdelegate.h`, is done here (`common/ipv6addressdelegate.h:19-20`, `6866a8e`). |
| `bfdf402` | 2026-07-18 | KakenHe | test: add CTest compatibility baselines | 8 | `phase-reference` | Tests of compatibility, and RPC header helpers (`rpc/pbrpccommon.h`: `pbRpcDecodeHeader`, payload length check) for F-16 and F-17. The length limits already exist here in another form (`rpc/rpcmsglimit.h:31-46`, `4dec910`). |
| `15dc89e` | 2026-07-18 | KakenHe | test: lock IPv6 and user script compatibility | 1 | `phase-reference` | Test cases for IPv6 and user scripts: input for F-16 and for the QuickJS stage (S2). |
| `5871c6e` | 2026-07-18 | KakenHe | build: replace QtScript with QuickJS | 15 | `phase-reference` | The QuickJS-NG 0.15.1 adapter of `common/userscript.*` (Plan section 24.3). Here user scripts already run on `QJSEngine` (`common/userscript.cpp:37`, `907649e`); reference for S2 (F-15). |
| `7995d0f` | 2026-07-19 | KakenHe | fix: preserve user script callback semantics | 2 | `phase-reference` | Fixes the QuickJS adapter, not `QJSEngine`; reference for the semantics tests of S2. |
| `f579fc7` | 2026-07-19 | KakenHe | build: keep embedded QuickJS static | 2 | `phase-reference` | Build of the embedded QuickJS; reference for S2. |
| `4a93cdd` | 2026-07-19 | KakenHe | fix: preserve deferred numeric script exceptions | 2 | `phase-reference` | Script semantics in the QuickJS adapter; reference for S2. |
| `42b5e9c` | 2026-07-19 | Doby Asa | build: add Docker build environment | 4 | `not-applicable` | Dockerfile for the Qt 5 build; the CI here installs packages directly. |
| `88e1373` | 2026-07-18 | Amp | ci: migrate Linux build to CMake | 1 | `equivalent` | `.github/workflows/linux.yml` with CMake presets (`6dfbddb`, `CMakePresets.json:45-80`). |
| `b1f1762` | 2026-07-18 | Amp | ci: run Linux matrix in build image | 1 | `not-applicable` | Runs the jobs inside hhubb22's Docker image. |
| `581f703` | 2026-07-18 | Amp | test: add RPC and script runtime smoke coverage | 6 | `phase-reference` | Extracts the version check into `rpc/versioncompatibility.*`; here it is inline (`server/myservice.cpp:777-820`). Reference for F-16 and F-17. |
| `89c76e0` | 2026-07-18 | Amp | test: initialize saved stream fixture | 1 | `phase-reference` | Fixture for F-16 (no session or stream fixtures here yet). |
| `58c004f` | 2026-07-18 | Amp | test: preserve saved script callback semantics | 1 | `phase-reference` | Script behavior test for S2. |
| `aa07395` | 2026-07-18 | Amp | test: verify RPC version gate over TCP | 2 | `phase-reference` | Test of "no RPC before checkVersion" (here `rpc/rpcconn.cpp:328-335`) for F-16 and F-17; its only source change, initializing `methodDesc`, is done here (`rpc/rpcconn.cpp:265`). |
| `c7e216a` | 2026-07-19 | Amp | ci: add platform runtime and memory smoke tests | 3 | `equivalent` | The memory part is the `linux-asan` job (`CMakePresets.json:74`, `.github/workflows/linux.yml:33`, `6dfbddb`); hhubb22's smoke tests are not (see F-16). |
| `1056c17` | 2026-07-19 | Amp | ci: fix Windows static linkage and ASan setup | 8 | `equivalent` | The `extern const char *version` fix is `common/version.h:27-28` (`68a9d19`); the rest is hhubb22's CI. |
| `7da0760` | 2026-07-19 | Amp | chore: configure GitHub credentials in Orb | 1 | `not-applicable` | `.agents/setup`, the setup script of an agent environment. |
| `6458966` | 2026-07-19 | Amp | build: install Orb build dependencies | 1 | `not-applicable` | Same file. |
| `3957a47` | 2026-07-19 | Amp | build: isolate Qt target configuration | 7 | `not-applicable` | Restructures hhubb22's Qt 5 `CMakeLists.txt` files. |
| `0e0b19d` | 2026-07-19 | Amp | core: add Qt-free packet and RPC framing | 31 | `phase-reference` | `common/qtfree/` shims and `rpc/pbrpc_core.*`: a model for a Qt-free core and for the planned capture core (Phase 2, ADR-0002); not for copying. |
| `1eaa12d` | 2026-07-19 | Amp | rpc: add Qt-free TCP server transport | 6 | `phase-reference` | Same series. |
| `c2903df` | 2026-07-19 | Amp | server: run drone without Qt on Linux | 33 | `phase-reference` | Same series; it also guards `StreamTiming::start`/`stop` with a mutex (hhubb22 `server/streamtiming.cpp`), a point to check with F-12. |
| `baa7669` | 2026-07-19 | Amp | test: verify Qt client against Qt-free drone | 3 | `phase-reference` | Same series. |
| `ee71a62` | 2026-07-19 | Amp | server: make worker shutdown race-free | 11 | `port-candidate` | Linux only: the break-signal bookkeeping is a static `QHash` shared by all capture threads and written without a lock (`server/pcapsession.cpp:91`, `server/pcapsession.cpp:103`, `server/pcapsession.cpp:128`), and the signal handler writes into it and calls `qDebug` (`server/pcapsession.cpp:144-148`). `PcapTxThread::stop()` waits for its state flag, not for the thread (`server/pcaptxthread.cpp:468-480`). Proposed: reproduce with TSan or ASan on the `linux-asan` preset, then fix, in Phase 3. |
| `9d699c5` | 2026-07-19 | Amp | test: cover capture blob interoperability | 1 | `phase-reference` | Test for F-16. |
| `8322968` | 2026-07-19 | Amp | rpc: serialize connection close and stream blobs | 7 | `phase-reference` | Qt-free RPC server: keeps the port lock until the capture blob is sent; here the lock is released right after the blob is set and before it is sent (`server/myservice.cpp:600-604`). Reference for F-17. |
| `1cb15b2` | 2026-07-19 | Amp | build: scope Qt-free packet core targets | 4 | `not-applicable` | CMake wiring of hhubb22's own Qt-free targets. |
| `6e373cc` | 2026-07-19 | Amp | rpc: add Qt-free client transport | 6 | `phase-reference` | Same Qt-free series. |
| `f4f205c` | 2026-07-19 | Amp | client: add Qt-free headless application core | 7 | `phase-reference` | Same series. |
| `83c6cda` | 2026-07-19 | Amp | client: delegate Qt apply state to shared domain | 6 | `phase-reference` | Same series. |
| `c65c392` | 2026-07-19 | Amp | test: exercise headless client against drone | 2 | `phase-reference` | Same series. |
| `db6d0cf` | 2026-07-19 | Amp | rpc: harden client invocation lifetime | 5 | `phase-reference` | Client-side RPC robustness ideas for F-17; the client here does not limit the message length (`rpc/pbrpcchannel.cpp:195`). |
| `a115eaf` | 2026-07-19 | Amp | client: preserve apply and lifecycle state | 9 | `phase-reference` | Same series. |
| `4ea9267` | 2026-07-19 | Amp | rpc: preserve pre-connect cancellation reason | 3 | `phase-reference` | Same series. |
| `47116b0` | 2026-07-19 | Amp | rpc: preserve canceled connect during shutdown | 2 | `phase-reference` | Same series. |
| `0bea6b5` | 2026-07-19 | Amp | controller: add framed Qt-free sidecar | 6 | `not-applicable` | The stdio sidecar that serves the Electron app. |
| `047f464` | 2026-07-19 | Amp | desktop: add secure Electron Svelte slice | 33 | `not-applicable` | Electron/Svelte desktop. |
| `698479d` | 2026-07-19 | Amp | desktop: document and measure Linux validation | 7 | `not-applicable` | Electron/Svelte desktop. |
| `c6e5d70` | 2026-07-19 | Amp | desktop: bound sidecar request lifecycle | 7 | `not-applicable` | Electron/Svelte desktop. |
| `bc160dc` | 2026-07-19 | Amp | controller: fail closed on output errors | 3 | `not-applicable` | The sidecar of the Electron app. |
| `e9ef0e8` | 2026-07-19 | Amp | desktop: verify packaged sidecar closure | 7 | `not-applicable` | Electron/Svelte desktop. |

## Notes

- Not-applicable here does not mean worthless: the Electron/Svelte slice and the sidecar may matter if the Plan adopts a different desktop shell; that decision is **[not verified]** and is not made by this document.
- The `phase-reference` rows are references only. Anything taken from hhubb22 follows the attribution rule of [ADR-0001](ADR-0001-base.md).
- The `port-candidate` rows are proposals. Each needs its own brief, a reproduction of the problem and a test before any change (the review cycle of `CLAUDE.md`, "AI workflow").
