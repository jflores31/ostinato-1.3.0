# ADR-0002: technology stack

Status: Phase 1 (OST-010), base commit 61c49b8, 2026-12-04.

- **State:** Accepted.
- **Date:** 2026-12-02.
- **Decided by:** the project owner, as recorded in the OST-010 brief. **[documented]** the date is the one the owner gave.

Evidence tags: **[observed]** checked in this repository; **[documented]** from the Plan Maestro (sections 9, 17.2 and 24.3, cited by number); **[not verified]**.

## Context

The Plan Maestro sets a target stack for new code (section 9, matrix of section 17.2, policy of section 24.3). Some of its choices are not taken as written here: the Plan names CMake 4.5.1, Protobuf 36.2, Catch2, spdlog and nlohmann/json, and this ADR explains why each one is, or is not, adopted. The Plan's own rule is that every replacement needs a parallel stage, an equivalence report, tests on Linux and Windows, and a rollback plan (section 17.2, closing paragraph).

## Decision

Each row says whether the decision is in force now ("now") or the phase in which it enters.

| Decision | Status | Reason | Evidence |
|---|---|---|---|
| Qt 6.12.1 LTS | now | The Plan's target (sections 9 and 24.3); the Windows build here uses no Qt 5 compatibility module (`README.md:42`). | **[observed]** `CMakeLists.txt:10`, `CMakePresets.json:17`; commit `5ba6842` |
| C++20 | now | The Plan's target for new code (sections 9 and 24.3). The legacy code compiles as C++20 with one source change, in `client/streamstatswindow.cpp`. | **[observed]** `CMakeLists.txt:7-8`; commit `d57e307` |
| CMake 3.25 or newer, with presets; the exact 4.5.1 of the Plan is not pinned | now | Presets and the toolchains on the CI images need 3.25; pinning the newest release would make every contributor and runner install it by hand. The Plan asks only for "the technical minimum after auditing the commands used" (section 9). | **[observed]** `CMakeLists.txt:1`, `CMakePresets.json:3`; qmake removed in `8c924fe` |
| protobuf 36.2, adopted in OST-304 (it was 3.21.12 until S3) | now | The Plan's Protobuf 36.2 (sections 9 and 17.2) is in use on Windows and Linux, from vcpkg (port 7.36.2#1, with Abseil and utf8-range). It still has `cc_generic_services` and `NewCallback`, which the RPC layer uses (`common/protocol.proto:21`), so the RPC layer was not rewritten for it; the sessions, streams files and RPC frames of 1.3.0 are checked byte for byte by `tst_compatfixtures` (F-17 in [FINDINGS-1.3.0.md](FINDINGS-1.3.0.md)). | **[observed]** `vcpkg.json`, `CMakeLists.txt`, `common/protocol.proto:21`, `tests/tst_compatfixtures.cpp`; **[documented]** `CLAUDE.md` "Gotchas". |
| QuickJS-NG 0.18.0 with a sandbox | since S2 (OST-202 `39442df`, OST-203) | QtScript no longer exists in Qt 6. User scripts ran on `QJSEngine` (`907649e`), which cannot be stopped (F-15); S2 moved them to QuickJS-NG 0.18.0 (the Plan's target, sections 9, 17.2 and 24.3) with a time, memory and stack limit, and Qt Qml is no longer linked. | **[observed]** `cmake/OstQuickJS.cmake`, `common/userscript.cpp` |
| Qt Test plus CTest, not Catch2 | now | 18 Qt Test executables already run in CTest and in CI; Catch2 (Plan sections 9 and 17.2) would add a dependency and a second style. Re-evaluate if Rust or FFI tests need it. | **[observed]** `tests/CMakeLists.txt:4-12`, 18 `ost_add_test` lines |
| `qDebug` and `QLoggingCategory`, not spdlog | now | The code base has hundreds of `qDebug`/`qWarning` calls and drone's release build routes them with a message handler; spdlog (Plan sections 9 and 17.2) would add a second logging path for no gain until there is a structured log requirement (audit log, SEC-xxx). | **[observed]** `server/drone_main.cpp:70-76` (`NoMsgHandler`); `grep qDebug(` finds 668 calls in `client/`, `common/`, `server/` and `rpc/` |
| `QJsonDocument`, not nlohmann/json | now | Qt already provides JSON; nlohmann/json is optional in the Plan (sections 9 and 24.3) and no JSON need exists yet. | **[documented]** Plan section 9; **[observed]** the library is not used in the tree |
| libpcap from the distro on Linux; Npcap SDK 1.17 on Windows | now | The Plan names libpcap 1.10.7 and Npcap 1.90 with SDK 1.17 (sections 9 and 24.3). Linux takes the distribution package (found by pkg-config), Windows the SDK, delay-loaded from `System32\Npcap`. The exact libpcap 1.10.7 is not pinned. | **[observed]** `server/CMakeLists.txt:3-26`, `.github/scripts/install-npcap-sdk.ps1:13-14` |
| Rust capture core | Phase 2 | The Plan's design for the offline PCAP/PCAPNG reader (section 10, with pcap-parser, flate2 and CXX); it replaces the gzip and TShark paths of F-01, F-02 and F-04. | **[documented]** Plan sections 10 and 17.2 |
| Versions `1.3.0-custom.N` | now | The binaries still report 1.3.0; each release is upstream 1.3.0 plus the N-th build of this repository, tagged `v1.3.0-custom.N`. | **[observed]** `README.md:20`, `CLAUDE.md` "Release" |

## Consequences

- Several rows differ from the Plan's table (CMake not at 4.5.1, no Catch2, spdlog or nlohmann/json; QJSEngine instead of QuickJS-NG until S2). Each is a deliberate, temporary or final deviation recorded here; it is not an omission.
- Raising protobuf again (37.0), replacing `QJSEngine` and adding Rust each need their own task, an equivalence report and a rollback plan (Plan section 17.2). The SBOM and [DEPENDENCIES.md](DEPENDENCIES.md) are updated in the same change (G7 of the Plan's section 32.4).
- New modules should be written in C++20 on Qt 6; they must not use Qt 5, QtScript, qmake or WinPcap (Plan section 24.3, last row).

## Alternatives

| Alternative | Why it was rejected or postponed |
|---|---|
| Follow the Plan's table to the letter (CMake 4.5.1, Protobuf 36.2, Catch2, spdlog, nlohmann/json now) | Each one needs work that is not Phase 1 (an RPC rewrite for protobuf, a second test and logging stack), and the Plan itself forbids replacing everything at once (sections 9 and 24.3). |
| Stay on Qt 6.8 | Qt 6.12 LTS is the Plan's target and was adopted in `5ba6842`. |
| QuickJS-NG immediately | `QJSEngine` already works (`tests/tst_userscript.cpp`) and the sandbox design belongs to S2. |
