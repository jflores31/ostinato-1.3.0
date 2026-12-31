# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this repo is

Local customization of **Ostinato 1.3.0** — a Qt network packet crafter/traffic generator: GUI client `ostinato` plus agent `drone` — ported to **Qt 6.12 + MSVC + CMake** and built natively on **Windows x64**. Git repository (`jflores31/ostinato-1.3.0` on GitHub, public since 2026-11-28: never commit secrets, tokens or personal data); the first commit is the upstream 1.3.0 tree plus earlier local changes (see `docs/next/SOURCE_PROVENANCE.md`). Builds are published as GitHub Releases and as the NuGet package `Ostinato` on GitHub Packages (see Release below); `README.md` is the user-facing description, with download, use, build and release steps.

The migration followed `docs/superpowers/plans/2026-11-20-ostinato-qt6-msvc.md`. The project skill **`ostinato-build-windows`** (`.claude/skills/`) has the step-by-step build, test, packaging, publishing and verification procedure.

## Build, test, package

From a VS Build Tools x64 developer shell (the message `"vswhere.exe" no se reconoce...` it prints is harmless):

```powershell
& 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\Tools\Launch-VsDevShell.ps1' -Arch amd64 -HostArch amd64 -SkipAutomaticLocation
cmake --preset msvc-release              # configure; vcpkg builds protobuf 36.2 and Abseil
cmake --build --preset msvc-release
ctest --preset msvc-release              # Qt Test unit tests (tests/)
cmake --install out/build/msvc-release   # distribution -> out/ostinato-windows
```

`msvc-debug` is the Debug equivalent. Everything generated goes to `out/` (gitignored).

**Rust** (`rust/`, put `%USERPROFILE%\.cargo\bin` in `PATH`). CMake builds the bridge crate through Corrosion; the checks run cargo directly:

```powershell
$env:CARGO_TARGET_DIR = 'out/cargo/windows'      # in WSL/Linux: out/cargo/linux, never the same folder for both
cargo fmt --manifest-path rust/Cargo.toml --all -- --check
cargo clippy --manifest-path rust/Cargo.toml --workspace --all-targets --locked -- -D warnings
cargo test --manifest-path rust/Cargo.toml --workspace --locked
cargo deny --manifest-path rust/Cargo.toml check     # needs cargo-deny
```

`CARGO_TARGET_DIR` per platform: the Windows and WSL builds share the worktree through `/mnt/d`, and one target folder used by both would mix their artifacts and force rebuilds. The fuzz harness (`rust/fuzz`, nightly, Linux only) is in `docs/next/FUZZING_REPORT.md`.

**CI:** `.github/workflows/windows.yml` runs configure, build and `ctest` on `windows-2022` with the `ci-windows` preset (Release; Qt and the Npcap SDK come from `QT_ROOT_DIR` and `NPCAP_SDK_DIR`). The scripts in `.github/scripts/` download Qt 6.12.1 and the Npcap SDK with pinned SHA-256 hashes; Qt and the vcpkg binaries are cached. vcpkg is the one bundled with Visual Studio, as locally (`Enter-VsDevShell` sets `VCPKG_ROOT`), so its build logs land in `vcpkg_installed/vcpkg/blds`. The Linux CI uses the vcpkg of the runner image (`VCPKG_ROOT` from `$VCPKG_INSTALLATION_ROOT`) and caches its binaries the same way.

**Linux** (Ubuntu 24.04, also in WSL): presets `linux-release` (GCC 13), `linux-clang-release` (Clang 18) and `linux-asan` (GCC Debug with `-fsanitize=address,undefined`), each with its build and test preset (`cmake --preset linux-release`, `cmake --build --preset linux-release`, `ctest --preset linux-release`). Qt 6.12.1 comes from `bash .github/scripts/install-qt-linux.sh "$HOME/Qt"` (pinned SHA-256 hashes; installs in `~/Qt/6.12.1/gcc_64`, which the presets use). Packages: `sudo apt-get install build-essential cmake ninja-build pkg-config clang zip unzip libpcap-dev libnl-3-dev libnl-route-3-dev libgl1-mesa-dev libegl-dev libxkbcommon-dev libfontconfig1 libfreetype6 libdbus-1-3 libglib2.0-0t64 p7zip-full`. Protobuf 36.2 and Abseil come from vcpkg, as on Windows (triplet `x64-linux`, and `x64-linux-asan` from `cmake/triplets` for `linux-asan`, built with the same sanitizers because Abseil and protobuf change their layout under ASan; `vcpkg_installed` inside each build folder; `VCPKG_ROOT` must point to a vcpkg clone, `zip` and `unzip` are needed by it), found with `find_package(protobuf CONFIG)`; libpcap and libnl-3 come through pkg-config. The Linux CI is `.github/workflows/linux.yml`, with the three configurations on `ubuntu-24.04`; `linux-release` also installs tshark (Ubuntu's 4.2.2), so the test rows that run it are not skipped there.

**Running from the build tree:** `out/build/msvc-release/` holds `ostinato.exe`, `drone.exe`, `themes/`, `fonts/` and the test executables; put `C:\Qt\6.12.1\msvc2022_64\bin` in `PATH`. Release builds log only with `-d`; to read the log set `QT_FORCE_STDERR_LOGGING=1` and redirect stderr (written in the ANSI code page). **Portable mode:** an `ostinato.ini` next to `ostinato.exe` holds the settings instead of the registry (`HKCU\Software\Ostinato`) — handy for testing with a clean layout or a given theme.

## Release

- Versions are `1.3.0-custom.N` (tag `v1.3.0-custom.N`, annotated, on a pushed commit): the binaries still report version 1.3.0, revision `custom@`. First release: `v1.3.0-custom.1` on `5a8f4e7`.
- Install the clean distribution with `cmake --install out/build/msvc-release --prefix out/release-dist/<version>` (a new folder). `packaging/make_release.py <dist> <version> <commit> out/release --qt-prefix C:/Qt/6.12.1/msvc2022_64 --vcpkg-installed vcpkg_installed/x64-windows-static-md` packs a clean `cmake --install` into `ostinato-<version>-windows-x64.zip`, `Ostinato.<version>.nupkg` (distribution under `tools/ostinato-windows`, `<repository>` linking it to the repo), the SPDX 2.3 SBOM `ostinato-<version>-windows-x64.spdx.json` (written through `packaging/make_sbom.py`, which matches the Qt files against the SBOMs in `<qt-prefix>/sbom` and fails if one does not match) and `SHA256SUMS` of the three. It leaves out `bin/streams/`, `*.ini`, `*.log`: the user keeps own files in `out/ostinato-windows` (e.g. `bin/streams/*.ostm`), so never delete that folder before asking.
- `gh release create <tag> <zip> <spdx.json> out/release/SHA256SUMS --verify-tag --notes-file ...`; notes in English, like the commits.
- NuGet push: there is no .NET SDK here (the script builds the `.nupkg`), and the `gh` token needs `write:packages` - an OAuth scope the user grants (`gh auth refresh -h github.com -s write:packages`; run without a TTY it only prints the device code, so relay it). Push with curl, the token through stdin: `printf 'user = "jflores31:%s"\n' "$(gh auth token)" | curl -sS -K - -X PUT -F "package=@<nupkg>" https://nuget.pkg.github.com/jflores31`. Check afterwards by downloading both files and comparing SHA-256.
- Visibility: a release follows the repository (public). The NuGet package has its own: it stays private until the owner changes it in the package settings on github.com (no API for it), and a public package cannot be made private again. Downloading from the NuGet registry needs a token with `read:packages` even for a public package.

## AI workflow

- **Roles:** the main session (Opus) orchestrates and reviews. `ostinato-scout` (Haiku, `.claude/agents/`) only reads: it maps code, tests and build rules with `path:line` evidence. `ostinato-implementer` (Sonnet) implements exactly one approved brief.
- **Cycle per task:**
  1. Preparation and risk level (low, medium, high, critical).
  2. Scout reconnaissance.
  3. Brief in `docs/ai/implementation-briefs/OST-NNN-<topic>.md`, from `docs/ai/TASK_BRIEF_TEMPLATE.md`.
  4. User approval when it applies (see the rules).
  5. Implementer runs the brief.
  6. Opus reviews the diff and the real command outputs independently, with `docs/ai/REVIEW_CHECKLIST.md`.
  7. Verdict PASS, FAIL or BLOCKED; on PASS Opus commits and adds an entry to `.claude/orchestrator-log.md` (append-only).
- **Rules:**
  - One implementer at a time.
  - A test that never ran does not count as passed.
  - The user approves high or critical risk, dependencies, downloads, `sudo`, real network traffic, push and release.
- **No hook:** the kit's PreToolUse guard is not installed: Claude Code 2.1.185 has no `onFailure`, so it would fail open. These rules are instructions, not a technical barrier.
- **The kit and the Master Plan v1.8** live outside the repo, in `D:\Proyectos\ostinato-next-orchestrator-kit\`.

## Toolchain

| Tool | Location |
|---|---|
| VS Build Tools 2026 (MSVC 14.51, CMake, Ninja, vcpkg) | `C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools` |
| Qt 6.12.1 `msvc2022_64` (kit of the base package `qt.qt6.6121.win64_msvc2022_64`, extracted by hand: see the note below the table; 6.8.3 stays installed beside it) | `C:\Qt\6.12.1\msvc2022_64` (`CMAKE_PREFIX_PATH` in `CMakePresets.json`) |
| protobuf **36.2** (vcpkg port 7.36.2#1) + Abseil + utf8-range | vcpkg manifest (`vcpkg.json` override; registry baseline in `vcpkg-configuration.json`), triplets `x64-windows-static-md` (also the host triplet, so `protoc` comes from it) and `x64-linux`; `vcpkg_installed/` |
| Rust 1.100.1 (rustup, `rust-toolchain.toml`) + Corrosion 0.6.1 (fetched by CMake) + cxx 1.0.206 | `%USERPROFILE%\.cargo\bin` in `PATH`; the workspace is `rust/`; cargo-deny and cargo-about only for the checks of `rust.yml` |
| QuickJS-NG 0.18.0 | downloaded by CMake (`cmake/OstQuickJS.cmake`, SHA-256 pinned), static in `ostproto` |
| Npcap SDK 1.17 | `D:\SDK\npcap-sdk` (`NPCAP_SDK_DIR`) |
| Npcap runtime | installed on the PC, not redistributable |

On another machine, override the paths in a `CMakeUserPresets.json` (gitignored).

**Qt 6.12.1 was installed by hand**: aqtinstall 3.3.0 (the latest) cannot read the Qt repository format from 6.11 on (`Failed to download checksum for the file 'Updates.xml'`). The 7 archives of the base package `qt.qt6.6121.win64_msvc2022_64` (qtbase, qtsvg, qtdeclarative, qttools, qttranslations, qtdoc, opengl32sw) were downloaded from download.qt.io, their SHA-1 checked against the `.sha1` files served next to them, and extracted as the `Extract` operations of `Updates.xml` say, with `bin/qt.conf` (`Prefix=..`) as in 6.8.3. Qt HTTP Server and Qt WebSockets (for the Controller) were added the same way on 2026-12-25, from the packages `qt.qt6.6121.addons.qthttpserver.*` and `qt.qt6.6121.addons.qtwebsockets.*`, on Windows and in WSL; `.github/scripts/install-qt*` download them for the CI. Qt 6.8.3 stays installed beside it as the previous version.

## Project structure

```
CMakeLists.txt, CMakePresets.json, vcpkg.json   build; install rules at the end of CMakeLists.txt
client/            Qt GUI (ostinato.exe)
  icons/           PNG icons embedded through ostinato.qrc (AUTORCC: no manual rcc)
  icons/svg/       SVG masters - edit here, then re-render the PNG (no SVG renderer on
                   this PC; rsvg-convert comes with MSYS2 librsvg)
  themes/          upstream themes (.qss + prebuilt .rcc) and their CMakeLists.txt
  themes/fluent/   fluent-dark/-light: style sheet template, colour tokens, SVG icon templates
  fonts/           Inter 4.1 (Regular/Medium/SemiBold/Bold TTF) + OFL.txt
  ostinato.rc      Windows metadata + icon
common/            protocols, protobuf messages, protocol config widgets (*.ui)
  capture/         C++ side of the Rust capture reader: adapter (rustcapturereader), importer (captureimport), timing rules, stream list comparison
  scenario.h       versioned JSON scenarios of ostinato-cli (validate, run --scenario): checks, rate units, duration (docs/next/SCENARIO_FORMAT.md)
  macedit.h        MAC address editor (mac.ui, stp.ui, client/devicegroupdialog.ui)
rpc/               protobuf RPC layer
server/            drone (drone.exe), drone.rc
  engines/         external engines: TRex (its Python script) and MoonGen (Lua template), installed in bin/engines/
controller/        ostinato-controller: optional REST API (keys with roles, the drones it knows, jobs, SQLite, audit log), as the library ostcontroller plus main.cpp; docs/next/CONTROLLER.md
sdk/python/        ostinato_next: Python client of that API (standard library only), its examples and its tests; not in the distribution
runner/            ostrunner: checks and runs scenarios against drone (ScenarioRunner, DroneClient) and says what a drone is (droneinfo.h), for ostinato-cli and the Controller; no Widgets, no command line
cli/               ostinato-cli (ostinato-cli.exe): import, export, validate, ports, agents and run without the GUI, one JSON document each
launcher/          Ostinato.exe / Drone.exe launchers of the distribution
rust/              cargo workspace: crates/ost-capture (PCAP/PCAPNG/gzip reader), crates/ost-ffi (CXX bridge), fuzz/ (cargo-fuzz, outside the workspace)
cmake/OstRust.cmake  Corrosion + the ostcapture_ffi bridge target
tools/capture-corpus/  make_corpus.py: generates tests/corpus and big benchmark captures (--large)
tests/corpus/      44 synthetic captures, their .expect files and the references of both importers
packaging/         make_release.py: release zip, NuGet package, SHA256SUMS; make_sbom.py: SBOM
.github/workflows/, .github/scripts/  Windows and Linux CI (GitHub Actions) and its download scripts
.github/pull_request_template.md      PR checklist (gates G1-G8)
docs/next/         Phase 1 documents: provenance, repository diff, ADRs, findings, architecture, security model (index in docs/next/README.md)
tests/             Qt Test unit tests, one executable each, run by CTest
extra/             qhexedit2, modeltest (Debug only)
```

**Distribution** (`cmake --install` → `out/ostinato-windows/`):

```
Ostinato.exe        launcher: runs bin\ostinato.exe (GUI, returns at once)
Drone.exe           launcher: runs bin\drone.exe in the same console, waits, returns its exit code
COPYING
bin/                ostinato.exe, drone.exe, ostinato-cli.exe, ostinato-controller.exe, Qt DLLs, MSVC runtime DLLs,
                    platforms/ styles/ imageformats/ iconengines/ tls/ networkinformation/ sqldrivers/ (qsqlite only)
  themes/           6 x (.qss + .rcc)
  fonts/            Inter + OFL.txt
```

Plugins sit next to the executables (no `qt.conf`). Npcap must be installed on the target PC.

## Theme system

- `ThemeManager` (`client/thememanager.cpp`) loads `themes/<name>.qss` and `themes/<name>.rcc` from next to `ostinato.exe`; Preferences lists every `*.qss` there. The build copies/generates them (`client/themes/CMakeLists.txt`).
- **With a theme on, the base style is Fusion** (the Qt 6.8 `windows11` style paints white item edges and focus frames under a style sheet); "default" restores the native style. Test: `tests/tst_thememanager.cpp`.
- **Font sizes:** a theme never fixes one: it writes `font-size: system-font-size`, which `setTheme()` replaces with the application font's point size (the system size, which on Windows includes the text size of the accessibility settings). `setTheme()` does nothing when that theme, its style sheet and the font size are already on: Preferences OK applies the theme again, and repolishing every widget took 0.2–0.45 s.
- **Link colour:** style sheets cannot set it, so each theme declares `ostinato-link-color: <colour>` in a comment (last one wins) and ThemeManager sets the palette's Link/LinkVisited. The application palette is touched only for that.
- **Upstream themes** (`material-*` from qt-material, `qds-*` from QDarkStyle) are generated files: **only append rules at the end**, in the "Ostinato overrides" block — later rules win.
- **Fluent themes** are generated by CMake from `client/themes/fluent/fluent.qss.in` with the tokens of `fluent-<theme>.cmake` and the icons of `fluent/icons/*.svg.in`: edit the template or the tokens, never the generated `.qss`.
- Overrides in all six themes: `QMainWindow::separator` (5 px, semi-transparent, accent on hover), vertical header sections and the column titles of `streamStats` without `text-transform` (material upper-cases them, and upper case is painted wider than the size hint: titles were cut; those of `streamStats` also get a height in `em`, because the 28px of material cut their second line), `QTableView#streamStats { qproperty-alternatingRowColors: true }` (StreamStatsModel colours rows only without a style sheet), the link colour. Material also: Inter at the system size instead of Roboto 11px, button hover/focus/default feedback; material-light: text and focused selection colours with AA contrast. qds: default button with an accent border, header sections at the system size (upstream 13px), and the controls on QToolBox pages (the protocol pages of the stream dialog) get their own border/padding/background back: upstream's `QToolBox QScrollArea QWidget QWidget` rule, meant for the page, applies to every widget on it. Test `toolBoxPagesLookAsElsewhere`. qds inputs (line edits, spin boxes, combo boxes, text areas): border at ≥ 3:1 (qds-light `#788D9C`, qds-dark `#60798B`; upstream 1.5:1 and 2:1), qds-light focus in the accent, disabled ones keep the light border, and combo/spin box arrows as when enabled (upstream showed the disabled arrows unless hovered). Fluent text areas: the strong bottom stroke of the line edits, under `:enabled` because `QFrame[frameShape]` outweighs a type rule.
- Contrast target: WCAG 2.2 AA — text and links ≥ 4.5:1, accents and input strokes ≥ 3:1 (fluent tokens are commented). `inputBoundariesContrast` (`tst_thememanager`) checks the inputs of the six themes: the border, underline or fill at ≥ 3:1 with the background, and the arrows of a combo box and a spin box at ≥ 3:1 with their fill.
- Accent colours: fluent-dark `#0078d4`, fluent-light `#0067b8`, material-dark `#ffd740`, material-light `#2979ff`, qds-dark/light `#1A72BB`.

## Icon design conventions

- Status icon colors: green `#3eb56b`, red `#d05050`, orange `#e67e22`, blue `#0078d4`, gray `#909090`
- Network/port icons: RJ45 frontal view (NOT WiFi arcs, NOT chain links); a down link differs by shape (crossed out), not only colour
- `stroke-width="3"` minimum for icons rendered at 16–24px
- All `frag_*.png` icons (port status composite) must be the same size — currently 24×24

## Key architecture notes

**Main window layout** (`mainwindow.cpp`): `portsWindow` is the `centralWidget` (NOT a dock). `statsDock` (objectName `"statsDock"`) sits in `BottomDockWidgetArea`, tabified with `logsDock_`. The default layout (`applyDefaultDockLayout()`, also View → Restore Defaults) is applied once the window is shown: port stats on top, `kDefaultStatsDockHeight` = 300 px. It goes through `arrangeBottomTabbedDocks()` (`client/docklayout.cpp`), which docks again only what is out of place: with Qt 6.8, adding a dock that is already tabified leaves an empty dock tab bar visible over the real one, which the material/qds themes paint opaque, so the dock tabs looked blank (`tst_docklayout`).

**Rust capture reader**: `PcapFileFormat::open()` goes through the Rust reader by default (`openRust()` in `common/pcapfileformat.cpp`): `openPdmlWithRust()` with `ViaPdml` (tshark dissects, Rust gives the bytes) or `openWithRust()` without it; the importer of 1.3.0 is behind `UseLegacyImporter` ("Use the previous importer") and goes in OST-115. A capture Rust does not read (`ErrorCode::NotACapture`) is converted to a temporary PCAP by tshark (`convertToStandardPcap()` through `runTshark()`, `-w -`). With a declared FCS of 4 the direct path leaves it out of the content (`importedContentLen()`, `capturetiming.h`), so `frame_len` counts it once. The contract of the bridge (versions, ownership, one thread, errors as values, limits, UTF-8 paths) is `docs/next/FFI_CONTRACT.md`: change the bridge only with a version bump on both sides. The Rust code is in `ostinato.exe` and `ostinato-cli.exe`, not in `drone`. Saving goes through the Rust writer too (`RustCaptureWriter`, `common/capture/rustcapturewriter.*`, `PcapFileFormat::save()`): PCAP or PCAPNG by the extension, snaplen 65535 or 262144 when a frame is longer, nothing cut, errors reported (bridge version 2). `captureimporttool` (`tests/`) compares the two importers and measures them; its results are in `docs/next/IMPORT_COMPATIBILITY_REPORT.md`.

**Stream generation** (`common/streamrandom.h`): with `core.random_seed` every random value is `streamRandom(seed, salt, frame index)`, the same on every platform; a stream with a feature its engine does not announce (`refusedStreams()`: seed, length list, `kList`, `repeat`) is never sent (GUI Apply, `ostinato-cli`, drone's `prepare()`), and the stream dialog does not open one with a list or a repetition, which it would lose (`client/streamchecks.h`). An interleaved port repeats one turn (`interleavedPlan()`, `server/packetlistcount.h`), which leaves streams of very different rates far from theirs: `Port.exact_interleaved_rates` (off by default, feature `exact_interleaved_rates`) takes a longer turn, every stream within 1 %. No client sends that field to a port that does not announce it.

**Sequence numbers** (`server/txpacket.h`, `SequenceCounters`): a stream with `sequence_numbers` in its signature is built with a `0x86` placeholder; drone writes job and sequence number (one counter per GUID) and corrects the L4 checksum at each send, then puts the list's bytes back; such a list goes packet by packet on Windows too. The port that receives counts them per TX port and GUID (`server/seqtracker.h`, under the lock of `PcapRxStats`); a reset of stream stats calls `updateStreamStats()` first, and "Pkt Loss" uses `rx_unique` when there is one (`docs/next/ARCHITECTURE.md`).

**User scripts**: QuickJS-NG in `common/userscript.cpp`; one runtime and one context per thread; each entry gets 1 s, 64 MiB and 256 KiB of stack, and a nested entry shares the deadline of the outer one; a stop by a limit while sending disables the script until its program changes; no `quickjs-libc` (no file, network or process access).

**Critical invariant**: `statsDock` with objectName `"statsDock"` MUST remain a QDockWidget in BottomDockWidgetArea — `portstatswindow.cpp` calls `mainWindow->findChild<QDockWidget*>("statsDock")` and `tabifyDockWidget(statsDock, dock)` to attach per-stream-stats docks.

**Layout versioning**: `kMainWindowLayoutVersion = 4` (Qt 6 port), key `kLayoutVersionKey` (`"mainWindow/layoutVersion"`, `settings.h`). If the saved version differs or `restoreState()` fails, the default layout is used. Increment it whenever docks are added or removed, or the saved state format changes.

**Startup** (`main.cpp`): parses `QCoreApplication::arguments()`, not `argv` (ANSI code page on Windows: a session path with other characters would arrive as `?`); loads Inter from `<appdir>/fonts/` and sets it as the application family, keeping the system point size (system font if the files are missing); applies the saved theme; after `splash.finish()` queues `MainWindow::openCommandLineSession()`, so dialogs (e.g. "File not found") are never covered by the splash. Drone start errors are delivered through a queued pointer-to-member connection (a queued `SIGNAL()`/`SLOT()` connection cannot carry `QProcess::ProcessError`) and reported once: `finished()` only for a normal non-zero exit, `errorOccurred(Crashed)` for a crash (on Windows exit codes 0x80000000–0xCFFFFFFF). The Npcap hint covers `STATUS_DLL_NOT_FOUND` and 0xC06D007E (drone delay-loads `wpcap.dll`: without Npcap it fails at the first pcap call).

**RPC v2** (ADR-0004; `rpc/rpcframe.h`, `rpc/pbrpcchannel.*`, `rpc/rpcconn.*`): the GUI offers `rpc_features` bit 0 (and bit 1, see Engine capabilities) in `checkVersion`, drone answers the bits it supports, and from the next frame both sides speak the 12-byte header with a call id (a 1.3.0 peer or python-ostinato stays in v1, byte for byte). The channel keeps `checkVersion` alone on the wire, switches the frame while it parses that reply (not in `done`), and goes back to v1 on disconnection. Every call's `done` runs exactly once and **deferred** (one queued invocation each, never inside `readyRead`; the only exception is the destruction of the channel, which runs the pending ones at once), and a call that did not get a reply fails with `PbRpcController::ConnectionLost()`: **every `PortGroup::process*` callback starts with `if (droppedWithConnection(controller)) return;`** (it deletes the controller of a `ConnectionLost()` call) because its ports may be gone; `processModifyPortBuildAck` restores the UI first and `processPortStatsList` checks the member `statsController`. `StartCancel()` cancels a call (queued: leaves the queue; in flight: its `done` runs, the call stays in flight until its reply, which is dropped). Deadlines are absolute: only the first call in flight has one (`max(CallTimeout, bytes at 256 KiB/s)`, starting when the call before it ends), and bytes no longer extend it. drone reads exactly `len` bytes per request, serves every complete request in the buffer, and stops while it holds more than 1 MiB of unsent replies. `~PortGroup()` deletes the channel before the stub. **Optional TLS** (ADR-0004 decision 7, `rpc/rpctls.*`): drone peeks at the first byte of a connection when `RpcServer/Tls` is not `off` (`0x16` starts the handshake with `startServerEncryption()`, anything else is clear text, refused with a v1 ERROR `kRpcTlsRequiredError` under `required`; a handshake that stalls closes after `kRpcTlsHandshakeTimeoutMs`, on drone and on the client). The channel with TLS (`setTls()`) emits `connected()` only after `encrypted()` (so `checkVersion` and the token never leave in clear text), compares the SHA-256 fingerprint of the certificate with the pinned one in `sslErrors()` and again in `encrypted()`, and reports a first use or a different one with `tlsCertificateUnknown` / `tlsCertificateMismatch`, deferred and once per `establish()`; it never reconnects in clear text. Until `connected()` it fails every call as not connected (the TCP connection is up during the handshake), and while the connection drops `certificateRefused()` tells `PortGroup` that the certificate was the cause: no reconnection and no "is TLS on" hint, which it gives only for a failed handshake or a closed connection. The pin and "Use TLS" are per `host:port` in the GUI settings (`client/rpctlsstore.h`, groups `RpcCertificates` and `RpcTls`, never in the `.ossn`); `PortsWindow` asks to trust a certificate in `CertTrustDialog`, through the same `TokenPromptQueue` as the token (one dialog at a time; Cancel is the default button and gets the focus in `showEvent()`: a hidden widget takes no focus, and on Windows QDialog would give it to "Trust and Connect").

**Engine capabilities** (ADR-0005; `common/enginecapabilities.*`, `server/trafficbackend.h`): `rpc_features` bit 1 (`kRpcFeatureCapabilities`, independent of the v2 frame) announces `getCapabilities()`, one JSON manifest per port; the client calls it only if drone granted the bit. The GUI (`Port::capabilities()`) and `ostinato-cli ports` read it with `portCapabilities()`: without the bit, or with a manifest that is missing, over 64 KiB or unreadable, the port has `legacyCapabilities()`, 1.3.0 written out by hand (it never grows with the enums). The manifest comes from the network: a new feature is a new `true` member of `features`, and a change that breaks readers takes a new bit. Frame limits include the FCS.

**Traffic engine of drone** (`server/trafficbackend.h`, `server/pcapbackend.*`): `PortManager` has one `PcapBackend` per port, destroyed before the ports; `MyService` starts, stops and asks for the manifest through it, under `portLock` (write lock for `prepare()`, `start()` and `stop()`; `state()` and `snapshot()` are const and change nothing). Never call `startTransmit()`/`stopTransmit()` of a port directly: the job of its backend would not know. `BackendResult::error` stops the start, `warning` (an unresolved MAC) does not, and both reach the client as `kRpcError` with the texts of 1.3.0. A packet list that fails for lack of memory leaves the port dirty, so the next start fails again. `PortStats.tx_attempts`/`tx_failures` come from the TX thread on every platform and are final when the port stops transmitting (`PcapTxStats::sample()`); `tx_pkts` is the counter of the interface on Linux and BSD, so there it is not attempts minus failures. A 1.3.0 drone sends neither: `--` in the GUI, `null` in the CLI.

**External engines** (`server/engines/`, `server/externaljob.*`, `server/jobstore.*`; `docs/next/ENGINE_ADAPTERS.md`): with `Engines/TRex/...` or `Engines/MoonGen/...` in `drone.ini`, and only there (no RPC changes a path), drone adds `EnginePort`s with a `ScriptBackend`, which writes a script and a JSON file and runs them through `ExternalJob` (one thread and one process per transmit, never a shell). No real TRex or MoonGen has run them: the tests use fakes (`tests/data/trex/fake`, `tests/data/moongen/fake`). If drone dies, the system kills MoonGen, and the TRex script outlives it up to 8 s to stop the server: do not "fix" that. `JobStore` keeps `jobs/<uuid>/<n>.json` next to `drone.ini` while a process runs and touches nothing else in that folder; with no engines the folder is not created. The agent document (`agent_json`, `agentJson()` in `server/myservice.cpp`, `ostinato-cli agents`) never holds the host name, a user name or the path of a program.

**TCP connections with TRex** (OST-504b; `common/astfprofile.*`, `server/engines/{trexastf,trexstl}.*`, `docs/next/ENGINE_ADAPTERS.md`): `startAstf` is a transmit of the port it names and takes its whole server: the other ports show it as theirs while its **process** lives (`TrafficBackend::astfPort()`), which is longer than the transmit. It is the only call that holds the locks of several ports, in ascending order; no other one may, and none may be waited for with `stopLock_`, the lease table or the mutex of `TrexServer` held. A new way to start a port has to ask `astfPort()`, and one that stops a port through another one has to check, with its lock, that it is still the same start (`startNo_`). A scenario starts them with `astf` in place of `streams`: what reads a `ScenarioPort` or a `Target` asks for `astf` before it looks at the streams, and no counter of a port that this run did not start is reported (drone keeps those of the last start).

**Port leases** (ADR-0006, OST-505; `server/leasetable.*`, `docs/next/SAFETY.md`): a client reserves ports for a term; drone refuses the writes of any other one and stops the ports when the owner goes silent. **Every call that writes a port asks `leaseRefusal()` (or `refusedByLease()`) under the write lock of the port, before it changes anything**: a new one has to do it too. Locks: the port first, the table after. Read the connection of a controller before `done->Run()`, which deletes it. Never stop a port that is another client's by then. `acquireLease` confirms a lease only once it is granted for good (`LeaseTable::confirm()`): until then what the connection had lost stays lost. In the GUI, every callback of an Apply calls `noteLeaseRefusal()`, so that a refused Apply stays pending. `rpc_features` bit 2; a 1.3.0 client or drone sees the frames of before.

**Limits of the traffic** (OST-507a; `server/safetypolicy.*`, `docs/next/SAFETY.md`): `Safety/` in `drone.ini`, off by default. They are applied inside `AbstractPort::updatePacketList()`, on the frames already built and with the times the TX thread is given: **whoever changes how `PcapTxThread` waits, or adds another way to send, has to change that count too**, or the limit stops limiting. There are two: the average (`rateProblem()`) and what goes out together, one second at the limit at most; for the external engines both are in `safetyRefusal()` (`server/engines/scriptbackend.cpp`). A new key of `Safety/` goes in `SafetyPolicy::fromSettings()`: an unknown one stops the start of drone, and so does a `drone.ini` that Qt cannot parse (`allKeys()` before `status()`, or a broken section goes unnoticed). Whoever makes drone rewrite another byte of a frame as it sends it has to update `firstByteRewritten()` (`server/txpacket.h`), or the frame can leave for an address that `checkTarget()` did not see. `everySecond()` runs in the main thread: it asks a port to stop without its lock (`askToStop()`, under the leaf `stopLock_`) and waits for the lock 20 ms at most, only to note the cut. So `TrafficBackend::requestStop()` and `isStarting()` must neither wait nor need that lock, whoever calls `backend->start()` sets `starting_` around it as `startTransmit()` does, and a long call that is allowed on a port that transmits looks at `AbstractPort::stopWanted()`.

**Audit log** (OST-507b; `common/auditlog.*`, `docs/next/SAFETY.md`): `Audit/Folder` in `drone.ini`, off by default. **With it on, a start that cannot be written is not sent, and every `start` has one `stop`:** a new way to start a port calls `logStart()` before `backend->start()`, and a new way to stop one calls `logStopCause()` before it asks and `logStop()` after, all under the write lock of the port. An event that a client can repeat without sending goes through `appendLimited()`, with the client's address, unless who has no token can cause it (`auth_failed`): then with none, and all share one count. Never write a token, a `lease_id` or bytes of a frame, and no path in a reason that reaches a client. The chain finds damage and loose edits: no text may call it tamper-proof.

**Who gets in** (OST-507c; `rpc/authpause.h`, `docs/next/SAFETY.md`): an address that sends a wrong token waits 1, 2, 4... 60 s, and until then **every token from it is refused without comparing it, the right one too**; a missing token never counts. Asking the pause, comparing and writing the result down go under one mutex (`MyService::checkVersion()`), never held with the lock of a port. `RpcServer` keeps 64 connections, 32 per `peerKey()`; when full, a new one takes the place of the oldest that has not passed `checkVersion` (of its own address at the 32), asked to leave by its number, never through a pointer: a connection deletes itself in its thread. One that is refused must not emit `connectionClosed()` nor `lastClientDisconnected()`, which stop traffic. A new client has to send `checkVersion` within 10 s. `RpcServer/PreviousToken` is a second token, for a change.

**Controller** (OST-502b, OST-503; `controller/httpapi.*`, `controller/agentregistry.*`, `docs/next/CONTROLLER.md`): every route is a row of `apiRoutes()` (method, path, least role, `maxBody`, function) and `answer()` alone decides who gets in; `openapi.json` has to say the same (`routesMatchOpenApi`). Qt HTTP Server receives the whole body before it asks, and holds about three times its size, so give a route no more `maxBody` than it needs. **Its limits of connections stay off:** 6.12.1 never takes one that asked for a WebSocket off its count, so 64 requests with no key took every place until a restart; `watch()` counts them (`upgradeLeavesItsPlace`). `watch()` looks at the head of each request before Qt does (inside the transaction Qt opens on the socket) to refuse `Transfer-Encoding` and loose line feeds, **and makes room for a body of more than 8 KiB only with a valid key** (`holdBody()`): check it again when Qt is raised. **What takes long in the main thread makes a `stop` wait:** a route that reads or checks a scenario sets `checks`, which spends the credit of the key; `stop` never does. No answer may be larger than `kMaxUnsentBytes` (1 MiB): the connection would be cut while it is read; over 768 KiB it is a 500. **A route never waits for a drone:** each agent has its thread, which leaves a copy of what it learned under a mutex and never touches the database. What a drone says goes through `keep()`, which cuts it to fit, and an answer over 1 MiB is not read (`kMaxAnswerOfDrone`; whoever makes drone answer more about 256 ports has to look at it); the token of an agent goes only where `tokenMayGoTo()` says, and a refused one is not sent again until it is changed. What changes the database is written in the audit log first (`logAndRun()`). No test may start the program with an address that can listen outside this computer (`0.0.0.0`, `::`): check those through `readSettings()`.

**Jobs of the Controller** (OST-504a; `controller/jobmanager.*`, `docs/next/CONTROLLER.md`): a job is a scenario that a thread of its own runs with `ScenarioRunner`; **that thread touches neither the database, the audit log nor the registry**, and the main thread writes its end in `ended()`. **Nothing is sent without a lease, nor before `job_started` is in the log, and every `job_started` has its `job_ended`**: whatever fails in between has to write it (the next start writes another, with the code `found_at_start`, if the database could not be written: the first is right). Stopping is never refused, not even when the log or the database cannot be written. What a job sends is checked twice by the same `checkFit()`: with the copy of the registry when it is made, and by the runner, with drone in front, before it changes anything. The id in a URL is looked up in the table and never makes a path; `DELETE` removes files by name, never a folder with something else in it. A text of drone goes through `cutText()`, and a fingerprint or a `lease_id` never leaves. In `ScenarioRunner`, a new call to drone while it sends has to look at the cancellation before it and use `callTimeoutMs`, or `stop` takes longer than the 10 s promised. `Limits/MaxRate` counts the lengths as `StreamBase::frameLen()` gives them, and as the lists of drone start them over: whoever changes either has to change `meanWireBytes()` (`runner/scenariorunner.cpp`), or the limit counts less than what is sent. The turn of an interleaved port it takes from `interleavedPlan()`, the function of drone.

**Live events of the Controller** (OST-505b; `controller/jobevents.*`, `HttpApi::upgrade()`, `docs/next/CONTROLLER.md`): a route with `live` is a WebSocket, and `answer()` decides who gets in there too; `deny()` of Qt takes only a code of ours, because it writes it in the first line as it is. Never delete the deadline of a connection to stop it: `watch()` counts the places with it. **Whoever adds a change of state of a job calls `tellState()`**, and the thread of a job only queues it. What sends to a listener may take it out of `listeners_` (advance the iterator first). Nothing there may wait for a client or read from it without a limit: it is the thread that serves a `stop` (`stopIsFastWithNoisyListeners`). The `peek()` with TLS is needed (`listenerIsHeardAfterALot`).

**Python SDK** (OST-506; `sdk/python/`, its `README.md`): Python 3.10 and the standard library only, in the tests too. **Whoever changes a route, a parameter, a field or a state of the API changes it there too**: `OpenApiTest` compares them with `openapi.json`. When no answer comes only what can be repeated is sent again, and `start` cannot. The key goes only in `Authorization`: no redirect, no proxy of the system, and `http://` only to this computer. Python does not call `__exit__` when `__enter__` fails: `reserve()` lets go of the lease there itself. `tst_sdk_python` runs with `-W error` against `ostinato-controller` and `fakedronetool`; without Python 3.10 the configure warns and does not register it.

**Port leases of the Controller** (OST-504c; `controller/leasemanager.*`, `docs/next/CONTROLLER.md`): the table is in the main thread and only in memory; each request to a drone is a short thread that gets a copy and leaves its result (`take()`), 16 at once and 4 per drone. **The Controller never believes in a lease for longer than drone:** the term counts from before drone is asked. A new lease is asked for 30 s and then renewed, because nobody can release one whose answer was lost: do not join the two calls. Each `lease_requested` has one `lease_ended`. A job takes the leases of the key that starts it (`borrow()`, `lend()`) and `ended()` gives each one back or loses it: whoever adds an end of a job has to say what it did with them (`JobEnd::asked`, `returned`). `main()` closes the jobs before the leases, in the same 10 s.

**Stats proxies**: `PortStatsProxyModel` (column filter on the port's user, row `e_INFO_USER`) and `StreamStatsFilterModel` (on the column title) derive from `ColumnFilterProxyModel` (`client/columnfilterproxymodel.h`): the column pattern is kept apart from `filterRegularExpression()` (in Qt 6 that re-filters rows only), and columns are re-filtered on the source's horizontal `headerDataChanged()`, which is how `PortStatsModel` signals a port config change (its user included).

**Helpers**: `macToString()` (`common/macstring.h`) formats MAC addresses: no `QRegularExpression` built in `data()`/`fieldData()`, it is compiled on every construction (QRegExp had a cache). `statusColor()` (`common/statuscolor.h`) gives the colour of success/error text in rich-text labels, the light or dark variant after the label's text colour, with AA contrast on every theme: use it instead of fixed `green`/`red`. The Apply hint (`portswindow.cpp`) keeps its text with `{transmit}`/`{error}` placeholders, rendered again on theme and device pixel ratio changes, with the transmit icon at the font height. `richTextIcon()` (`client/richtexticon.h`) writes that `<img>`: QLabel scales an image without smoothing, so the `src` names the image and its size in device pixels, and `richTextIconProvider()` serves it smoothly scaled. The label needs `QLabel::setResourceProvider(richTextIconProvider())`, because QLabel does not use the default resource provider.

**Port status icon** (`portmodel.cpp:statusIcon()`, `portstatsmodel.cpp:statusIcons()`): composite of the `frag_link_*` + `frag_exclusive/transmit/capture` icons; the size is read from `frag_link_up.png` — if you resize one, resize all six. `IconOnlyDelegate` draws the status row of the port stats table: icon scaled to fit and centered, no text, and `sizeHint()` ignores the text.

**Port stats table** (`portstatsmodel.cpp`): vertical header row 0 (`e_COMBO_STATE`) uses a 9pt font through `Qt::FontRole`.

**Stream stats widget name**: the `QTableView` in `streamstatswindow.ui` is `streamStats` (NOT `tvStreamStats`): QSS rules target `QTableView#streamStats`.

**MAC address input** (`common/macedit.h`): accepts `:`, `-`, `.`, space or no separator; short groups padded on the left; 3 groups are the Cisco format only with dots; the validator rejects input that would exceed 12 hex digits once padded (nothing is ever truncated); normalizes to `AA:BB:CC:DD:EE:FF` on focus out.

**Empty ports view** (`portswindow.cpp/.ui`): no fixed colours; the logo is inverted on a dark background (theme or system palette) and follows style/palette changes.

## Gotchas

- **TLS of the RPC:** Qt's schannel backend (Windows) loads PKCS#12 with an RSA key only, no PEM key and no EC key, so `RpcServer/TlsCertificate` is a PKCS#12 with RSA 2048 or more (`loadRpcTlsCertificate()` checks it). With TLS the write brake of drone (`kMaxUnsentReplyBytes`) must count `encryptedBytesToWrite()` too: `bytesToWrite()` of a `QSslSocket` only counts what is not encrypted yet (`RpcConnection::unsentBytes()`). The test certificates of `tests/tls` have a public private key: tests only.
- **No `qDebug()` in code that runs for each frame** (`protocolFrameValue()`, `protocolFrameSize()`, `fieldData()` and what they call): without `-d` drone drops the message, but only once it is formatted, and that took nine tenths of the time of a build (F-41). Test `frameIsBuiltWithoutLogging` (`tst_streamcount`).
- **protobuf is pinned to 36.2** (`vcpkg.json` override and `CMakeLists.txt`, which stops the configure if `protobuf_VERSION` is not 36.2; the CMake configuration calls it `36.2.0`). It still has `cc_generic_services` and `NewCallback`, which the RPC layer uses; raising it (37.0) is its own task. Descriptor getters (`name()`, `full_name()`) return `std::string_view`: wrap them in `std::string(...)` for `.c_str()`, use `QString::fromUtf8(...)` for a `QString`. The sessions, streams files and RPC frames of 1.3.0 are checked byte for byte by `tst_compatfixtures`.
- **Header dependencies on Windows need English compiler messages.** Ninja records a source's headers from the `/showIncludes` lines that begin with the prefix CMake detected at configure, compared byte for byte; a localized cl writes it in the console code page of the build (the Spanish "Nota: inclusión del archivo:" has an `ó`), so from another console nothing is recorded and a changed header leaves stale objects behind (an ODR crash in OST-303a). `msvc-base` sets `VSLANG=1033` (needs the English language pack of Build Tools), so build through the presets (`cmake --build --preset ...`): a plain `cmake --build out/build/<preset>` runs cl in the system language. The configure warns when the prefix is not ASCII; after adding the language pack configure again with `--fresh`. Check with `ninja -C out/build/<preset> -t deps`: only sources without headers of their own may show `#deps 0`.
- `version`/`revision` are `extern const char *` (`common/version.h`): with MSVC the type is part of the decorated name, a `char *` declaration fails to link.
- drone delay-loads `wpcap.dll`/`Packet.dll` from `System32\Npcap` (`SetDllDirectoryW`): `System32` may hold an old WinPcap.
- Deployment uses `qt6_generate_deploy_script`, not the versionless macro (a macro expands `${QT_DEPLOY_BIN_DIR}` at configure time), and windeployqt without the OpenGL fallback or the shader compilers (ostinato is a Qt Widgets application, with no Qt Quick).
- The launchers build to `out/build/<preset>/launcher/`: Windows file names ignore case, `Ostinato.exe` would overwrite `ostinato.exe`.
- `.github/CONTRIBUTING.md`, `CODE_OF_CONDUCT.md` and `FUNDING.yml` are upstream's, about upstream; `.github/workflows/` and `.github/scripts/` are this repo's. `README.md` keeps the upstream author's note.

## Windows build metadata

`client/ostinato.rc`, `server/drone.rc` and `launcher/*.rc` carry `VERSIONINFO` blocks with:
- CompanyName: CBT
- FileDescription: JESHU Custom Build (drone: "JESHU Custom Build - Drone"; launchers: "... launcher")
- Copyright: Copyright (C) 2010-2024 Srivats P.
