# Ostinato 1.3.0 for Windows - Qt 6 build

[![Windows](https://github.com/jflores31/ostinato-1.3.0/actions/workflows/windows.yml/badge.svg?branch=main)](https://github.com/jflores31/ostinato-1.3.0/actions/workflows/windows.yml)
[![Linux](https://github.com/jflores31/ostinato-1.3.0/actions/workflows/linux.yml/badge.svg?branch=main)](https://github.com/jflores31/ostinato-1.3.0/actions/workflows/linux.yml)

[Ostinato](https://ostinato.org) is a network packet crafter and traffic generator: the GUI (`ostinato.exe`) builds streams of packets, the agent (`drone.exe`) sends and captures them through Npcap.

This repository is **Ostinato 1.3.0 ported to Qt 6.12 LTS, MSVC and CMake**, built natively for **Windows 10/11 x64**, with fixes and new themes - see [What's different](#whats-different-from-ostinato-130). The upstream project is [pstavirs/ostinato](https://github.com/pstavirs/ostinato).

## Download

- **[Releases](https://github.com/jflores31/ostinato-1.3.0/releases)** - `ostinato-<version>-windows-x64.zip`: unzip anywhere, there is no installer. Check it against `SHA256SUMS` in the same release.
- **[Packages](https://github.com/users/jflores31/packages?repo_name=ostinato-1.3.0)** - the same distribution as the NuGet package `Ostinato`, under `tools/ostinato-windows`. With a token that has `read:packages`:

  ```powershell
  nuget sources add -Name jflores31 -Source https://nuget.pkg.github.com/jflores31/index.json -Username <user> -Password <token>
  nuget install Ostinato -Version 1.3.0-custom.1 -Source jflores31 -OutputDirectory C:\Tools
  ```

Versions are `1.3.0-custom.N`: upstream 1.3.0 plus the N-th build of this repository (tag `v1.3.0-custom.N`).

## Requirements

- Windows 10 or 11, x64.
- [Npcap](https://npcap.com), installed separately: its license does not allow redistributing it. drone loads `wpcap.dll`/`Packet.dll` from `System32\Npcap`, so an old WinPcap left in `System32` is never used; without Npcap, Ostinato shows a message with a link to install it.

## Use

| Program | |
|---|---|
| `Ostinato.exe` | The GUI. It starts a local drone (`bin\drone.exe`) and connects to it. |
| `Drone.exe` | The agent alone, in its console, listening on TCP 7878 - to drive this PC from Ostinato on another one. Ctrl+C stops it cleanly. |
| `bin\ostinato-cli.exe` | Console program, no window: imports and exports captures, lists the ports of a drone and transmits a streams file (see Command line below). |
| `bin\ostinato-controller.exe` | Optional console program: a REST API with keys and roles, on `127.0.0.1` ([its document](docs/next/CONTROLLER.md)). It knows whether your drones answer, and their ports, leases them, and runs scenarios on them as jobs that can be watched live, with limits and an audit log. The source code has a Python client for it ([`sdk/python`](sdk/python/README.md)). |

- **Security warning:** drone has no encryption unless you set up TLS (the point after the token), and no authentication unless you set a token (next point). The drone that `Ostinato.exe` starts listens only on `127.0.0.1` (it runs with `-a 127.0.0.1`) and ignores `RpcServer/Address`. `Drone.exe` (or `drone.exe` by hand), to drive this PC from another one, listens on all interfaces by default: anyone who can reach TCP 7878 can send and capture packets from this PC. Limit it with `-a <address>` or with `Address=` under `[RpcServer]` in `drone.ini`; `-a` wins. `StopTransmitOnLastDisconnect=true` under `[RpcServer]` makes drone stop the transmission of all ports when the last RPC connection closes; it is off by default, so a long test keeps running without the GUI. drone reads `bin\drone.ini` next to `drone.exe` if it exists (portable), otherwise `%APPDATA%\Ostinato\drone.ini` (`server/drone_main.cpp:106-118`). `localhost` means `127.0.0.1`; any other text that is not an IP address, another host name included, makes drone refuse to start and say so in the console. Do not expose the port to untrusted networks. Details in [the security model](docs/next/SECURITY_MODEL.md).
- **Themes:** File → Preferences → Theme. `fluent-dark`, `fluent-light`, `material-dark`, `material-light`, `qds-dark`, `qds-light`, or `default` for the native Windows look. All of them follow the Windows text size (Settings → Accessibility → Text size) and meet WCAG 2.2 AA contrast.
- **Token (optional):** put `Token=<value>` under `[RpcServer]` in `drone.ini` and drone only accepts the clients that send it; without the key it accepts everyone, as before. Use at least 16 characters; a value with commas goes in double quotes (`Token="a,b..."`), or drone refuses to start and says why. To make a random one, in Windows PowerShell 5.1: `$b = New-Object byte[] 16; [Security.Cryptography.RandomNumberGenerator]::Create().GetBytes($b); -join ($b | ForEach-Object { $_.ToString('x2') })`; on Linux: `openssl rand -hex 16`. When drone refuses a client, the GUI asks for the token in a dialog (one at a time if several drones ask) and can remember it for that `host:port` in its settings, in plain text: `ostinato.ini` or the registry, under `RpcTokens`. QSettings writes it as `127.0.0.1%3A7878=<token>` under `[RpcTokens]`. The token is not saved in sessions. **Without TLS the token travels in clear text and nothing is encrypted**: it keeps out clients that do not know it, nothing more, so do not rely on it across untrusted networks (turn on TLS, next point). drone logs never show it. An address that sends a wrong token waits, 1 s the first time and up to 60 s; the GUI then connects again by itself. To change the token without cutting every client at once, leave the old one in `PreviousToken=` for a while ([how](docs/next/SAFETY.md#who-gets-in)). A client of your own (for example python-ostinato) must send it in the `auth_token` field (number 3) of `VersionInfo` in `checkVersion`. **The drone that the GUI starts gets a token by itself:** at each start `Ostinato.exe` makes a random token (64 hexadecimal characters), gives it to its drone through the environment variable `OSTINATO_DRONE_TOKEN` (never on the command line, and drone removes it from its environment as soon as it starts) and sends it itself, so you set nothing and no dialog appears; other users of the same PC can no longer control that drone. It is kept in memory only, never in a file. If `drone.ini` also has `Token=`, that drone accepts both. A client of your own, such as python-ostinato, then needs one of them: to go back to the old behaviour put `AutomaticToken=false` under `[LocalDrone]` in `ostinato.ini` (or, in the registry, the value `AutomaticToken` = `false` under `HKCU\Software\Ostinato\Ostinato\LocalDrone`), or start drone by hand and the GUI with `-c`. Limit: with two GUIs at once only the first starts its drone; the second connects to the drone of the first, does not know its token and asks for it in the dialog. In the port group menu, **Set Port Group Token...** (with "Remember" to keep it in the settings) and **Forget Port Group Token** change or forget the token of the selected port group; neither connects nor disconnects: the token is used from the next connection.
- **TLS (optional):** `Tls=optional` (TLS or clear text) or `Tls=required` (TLS only) under `[RpcServer]` in `drone.ini`, with `TlsCertificate=<file>`: a PKCS#12 file, with no passphrase, that holds the certificate and its RSA key (2048 bits or more; a relative path is relative to the folder of `drone.ini`). drone looks at the first byte of each connection, so TLS and clear text share port 7878; `Tls=off`, the default, is as before. A bad value, or a certificate drone cannot load, makes drone refuse to start and say why. To make one (RSA 2048, valid 10 years, with the address it is reached at): `openssl req -x509 -newkey rsa:2048 -nodes -keyout drone.key -out drone.crt -days 3650 -subj "/CN=drone" -addext "subjectAltName=DNS:<name>,IP:<address>"` and then `openssl pkcs12 -export -inkey drone.key -in drone.crt -out drone.p12 -passout pass:`; keep `drone.p12` as private as `drone.ini` (it holds the private key). When it starts drone prints `TLS required: certificate SHA-256 fingerprint <fingerprint>`; to see it again, `openssl x509 -in drone.crt -noout -fingerprint -sha256` (the same format). In the GUI, **Use TLS** in the port group menu (checked when on; from the next connection, and never falls back to clear text) makes that port group connect with TLS. The first time, the GUI shows the fingerprint of the certificate in the dialog "Trust Drone Certificate": compare it with drone's and press "Trust and Connect" (Enter does not trust) and the GUI remembers it for that `host:port`, in the settings (`ostinato.ini` or the registry, under `RpcTls` and `RpcCertificates`, never in sessions). If the certificate changes later, the GUI refuses to connect and shows both fingerprints; **Forget Certificate** removes the remembered one, to be asked again. A drone with `Tls=required` answers a client without TLS (1.3.0, python-ostinato) with the error "TLS required by this drone", and the GUI then says to turn on Use TLS. With TLS the token is encrypted too. The GUI's own drone stays in clear text on `127.0.0.1`.
- **Choosing the interfaces (`PortList`):** `Include=` and/or `Exclude=` under `[PortList]` in `drone.ini` limit the interfaces drone uses. They are shell wildcards (`*`, `?`) that are case sensitive and match the whole name; on Windows against the interface name (`\Device\NPF_{...}`) or its description (the connection name, as the GUI shows it), on Linux against the name. An empty `Include=` accepts every interface; an interface that matches an `Exclude=` pattern is left out. For Npcap's loopback adapter use `Include=Adapter for loopback traffic capture` or `Include=*NPF_Loopback`. On that adapter drone sends packet by packet (Npcap refuses send queues there) and its stream statistics get their filter. No capture of drone holds drone's own RPC port (`not (tcp port <port>)`, 7878 unless `-p` changes it), so test traffic that uses that TCP port does not show in a capture either.
- **Packet list memory (`PacketList/MaxMemory`):** drone builds the packet list of each port in memory. `MaxMemory=` under `[PacketList]` in `drone.ini` is the most it reserves for one port, in MiB (a whole number). Without it the limit is half of the physical memory of the PC; `MaxMemory=0` removes the limit. The limit is per port, not for all of them together. When a list would pass it, drone stops building, empties the list of that port and answers Apply and Start with an error that the GUI writes in Logs: "Error building packet buffers - more than N MiB needed, the packet list memory limit (PacketList/MaxMemory in drone.ini)". The port then sends nothing until the streams are changed or the limit is raised. A value that is not a whole number is ignored and the default is used; drone says so in its log when it runs with `-d`. Drone also refuses, with an error, a list that would take too long to build (very different rates on many streams of an interleaved port), and more than 65,536 emulated devices or 4096 device groups on a port.
- **A drone that several people use (optional):** a client can lease ports, so that others do not change them and drone stops them if that client goes silent; `[Safety]` in `drone.ini` limits the rate, the duration and the destinations of what drone sends; and `Folder=` under `[Audit]` keeps a log of who sent what, to where and how it ended, which `ostinato-cli audit verify` checks. With the log on, drone sends nothing that it cannot write there. All of it is in [Safety of a shared drone](docs/next/SAFETY.md).
- **Exact rates of interleaved streams (optional):** an interleaved port repeats one turn of its schedule, as in Ostinato 1.3.0, and with very different rates a stream can go out far from its own: with 1000, 7 and 5 packets per second, the one of 7 is sent at 10. **Exact rates**, in the port configuration under Interleaved Streams, keeps every stream within 1 % with a longer packet list, which takes more memory. It is off by default, the dialog shows the deviation of the streams of the port, and opening a session saved without it turns it off. In a scenario it is `"exact_rates": true`.
- **TRex ports (optional, not tried with a real TRex yet):** with `Engines/TRex/…` in `drone.ini`, drone offers the ports of a TRex server as ports of its own, through a Python and a TRex client that you install. **Those settings choose a program that drone runs**, so only its administrator should be able to write `drone.ini` and those folders. In the same way, on Linux, `Engines/MoonGen/…` offers the ports that [MoonGen](https://github.com/emmericp/MoonGen) drives (transmit only, not tried with a real one yet). The settings, what is sent and what is refused are in [the engine adapters document](docs/next/ENGINE_ADAPTERS.md).
- **PCAP import (Rust reader):** importing a capture reads it, by default, with a library written in Rust: classic PCAP (version 2.4, both byte orders, microseconds or nanoseconds), PCAPNG and gzip files (also several gzip members), without `gzip` and without temporary files, and it limits what a file can ask for (256 KiB per packet, 4 GiB decompressed). With "Intelligent Import (via PDML)" on (the default) `tshark` still dissects the packets and the Rust reader gives their bytes; with it off, no `tshark` is needed. A format the Rust reader does not know (snoop and others) is converted to PCAP by `tshark` first. Only Ethernet captures become streams; when a PCAPNG declares an FCS (`if_fcslen` 4), it is not counted twice in the frame length. "Use the previous importer" selects the importer of 1.3.0 (it needs `gzip` for `.gz` and `tshark` for PCAPNG; it will be removed in a later release), and "Compare with the previous importer" (only without Intelligent Import) reads the file again with it and lists the streams that differ. What differs and why is in [the compatibility report](docs/next/IMPORT_COMPATIBILITY_REPORT.md). "Do a diff after import" compares inside Ostinato, packet by packet, the bytes of the capture with those of the imported streams, with no `awk` or `diff`.
- **Portable mode:** an empty `bin\ostinato.ini` keeps the GUI settings next to the program instead of in the registry. drone never uses the registry: with `bin\drone.ini` it keeps its settings there, without it in an INI file at `%APPDATA%\Ostinato\drone.ini`.
- **Unresponsive drone:** if drone goes 30 s without answering a call (not one byte in either direction), the GUI closes the connection, says so in the log and reconnects. Change the time with `CallTimeout=<ms>` under `[RpcClient]` in `ostinato.ini` (or `HKCU\Software\Ostinato\Ostinato\RpcClient` in the registry); 0 turns it off. With drone running with `-d` (debug log), large operations such as applying a session of 10,000 streams can take longer than 30 s: to debug, raise `CallTimeout` or set it to 0.
- **Command line (`bin\ostinato-cli.exe`):** the same readers, writers and RPC as the GUI, for scripts.

  ```powershell
  ostinato-cli import <capture> -o <file.ostm> [--legacy-importer] [--via-pdml]
  ostinato-cli export <file.ostm> -o <file.pcap|.pcapng>
  ostinato-cli ports --drone host[:port] [connection]
  ostinato-cli agents --drone host[:port] [connection]
  ostinato-cli run --drone host[:port] --port <id|name> --streams <file.ostm> [--replace-streams] [--timeout seconds] [--report file.json] [connection]
  ostinato-cli validate <scenario.json> [--online [--allow-agent host[:port]]... [connection]]
  ostinato-cli run --scenario <scenario.json> [--replace-streams] [--timeout seconds] [--report file.json] [--allow-agent host[:port]]... [connection]
  ostinato-cli schedule <scenario.json> [--speed Mbps]
  ostinato-cli audit verify <folder> [--contains sha256]
  # connection: [--token-file file] [--tls --pin <SHA-256 fingerprint>]
  ```

  Each command writes one JSON document to standard output, warnings and logs go to standard error; `--help` and `--version` write text. Exit codes: 0 done, 1 wrong arguments, 2 input (a file, the token, the port name), 3 connection, 4 refused (busy port, port with streams, build error), 5 timeout; `error.code` says which. `warnings`, when there is something to warn about, has the text the GUI would show: what an import left out, a streams file of a newer version, frames that drone will cut. The output file of `import` and `export` is overwritten if it exists, after the input has been read, and cannot be the input itself. The token comes from `--token-file` or from the `OSTINATO_DRONE_TOKEN` variable, never from the command line; `--tls` needs the pinned fingerprint of drone's certificate (there is no trust on first use). `agents` says what that drone is: version, system, engines, driver, firmware and queues of its network cards, the interfaces it leaves out and why, and the transmissions that a drone that died left cut. `run` transmits on the port you name: it refuses a port that is transmitting or that has streams (`--replace-streams` deletes them), keeps the transmit mode of the port, and leaves the streams on it when it ends. After `--timeout` (300 s by default, from the start of the transmission) it stops the transmission, reports what was sent and exits with 5. `--report` saves the same document when there are results. **While it runs, the ports are leased:** no other client can change them or send on them, and `ports` says who holds each one. After Ctrl+C drone stops the transmission in about 30 s; a 1.3.0 drone, which has no leases, goes on until the streams end, as when the GUI is closed ([port leases](docs/next/SAFETY.md#port-leases)). A **scenario** is a JSON file that says what several ports of one or more drones transmit, with the rate in packets per second, bits per second or percent of the line and the duration in seconds: `validate` checks it and `run --scenario` sends it, changing nothing unless every port passes its checks; the token goes only to the drones on this PC, to those you name with `--allow-agent` or, with `--tls --pin`, to the one with that certificate ([format](docs/next/SCENARIO_FORMAT.md)). `schedule` connects to nothing: for each interleaved port of a scenario it says what rate the schedule of drone gives each stream, how far it is from the one asked and, with `--speed`, whether the port keeps up. Streams can carry a random seed, a weighted list of frame lengths and field modifiers with a list of values or a repetition, set in a scenario (the GUI does not edit them); a drone that does not know them is sent nothing. For a stream with `sequence_numbers` in its signature, the drone that receives it counts lost, duplicate, reordered and late packets: the GUI shows them in the stream statistics, and the report of `run` in `sequence`. The port has to keep stream statistics: **Stream Statistics** in its configuration, off by default, which the GUI turns on, or a scenario with `"stream_stats": true` on the port (also one that only receives). The report of `run` also gives, in `rate`, the rate asked, the one achieved and its lowest and highest over about one second.
- Session (`.ossn`) and stream (`.ostm`) files of earlier Ostinato versions open unchanged.
- Executables are not signed: SmartScreen or an antivirus heuristic may warn the first time.

## What's different from Ostinato 1.3.0

- **Qt 6.12.1 LTS** with no Qt 5 compatibility module, **MSVC** and **CMake** with presets, instead of Qt 5 / MinGW / qmake. User scripts run on QuickJS-NG 0.18.0 (QtScript no longer exists), with 1 s, 64 MiB and 256 KiB of stack per entry; a script that exhausts a limit while sending is disabled until it is edited; protobuf 36.2 (with Abseil), the sessions and the RPC of 1.3.0 unchanged.
- **Themes:** new fluent-dark and fluent-light; the upstream material and qds themes on the Fusion style with fixes - contrast, font sizes, hover and focus feedback, dock tabs, the stream dialog's protocol pages. The Inter 4.1 font ships with the program.
- **Fixes:** MAC address input (any separator, never drops digits); port status icons; dock layout and View → Restore Defaults; dialogs no longer hidden by the splash screen; drone start errors reported once, with an Npcap hint; session paths with any Unicode character; signal connections and statistics filters that Qt 6 broke.
- **Save as PCAP or PCAPNG:** Save Streams offers PCAP and PCAPNG (by the extension), written by the Rust library; a frame longer than 65535 bytes is no longer cut (the file declares a snaplen of 262144), more than 262144 bytes is an error, and a write error is reported instead of leaving a broken file.
- **Rust capture reader:** the default PCAP/PCAPNG/gzip importer is written in Rust (`rust/`), checked by a corpus of 44 captures and by fuzzing; the importer of 1.3.0 stays behind "Use the previous importer", with a comparison against it in the import dialog.
- **Windows distribution:** `Ostinato.exe`/`Drone.exe` launchers, Qt and MSVC runtime DLLs next to the executables.
- **Tests:** Qt Test executables run by CTest, locally and in GitHub Actions on Windows and Linux.

The full list, with how each change was checked, is in [the migration plan](docs/superpowers/plans/2026-11-20-ostinato-qt6-msvc.md).

## Building from source

| Tool | Version |
|---|---|
| Visual Studio Build Tools (MSVC, CMake, Ninja, vcpkg) | 2026 (MSVC 14.51) |
| Qt, kit `msvc2022_64` | 6.12.1 |
| protobuf | 36.2 (with Abseil and utf8-range), built by vcpkg from `vcpkg.json` |
| Npcap SDK | 1.17 |
| Rust | 1.100.1 (rustup reads `rust-toolchain.toml`; the build needs `cargo` in `PATH`) |
| Python | 3.11 or later, only to package a release (`make_sbom.py` reads `rust/Cargo.lock` and runs `cargo metadata`) |

Qt 6.12.1 was installed by hand, because aqtinstall 3.3.0 cannot read the Qt repository format from 6.11 on: the archives of the base package `qt.qt6.6121.win64_msvc2022_64` (qtbase, qtsvg, qtdeclarative, qttools, qttranslations, qtdoc, opengl32sw) come from download.qt.io, with their SHA-1 checked against the `.sha1` files served next to them, and are extracted as the `Extract` operations of the package's `Updates.xml` say. The online installer or any other install of the same kit works too.

`CMakePresets.json` expects Qt in `C:\Qt\6.12.1\msvc2022_64` and the Npcap SDK in `D:\SDK\npcap-sdk`; on another machine, override them in a `CMakeUserPresets.json` (ignored by git). Then, from a Visual Studio x64 developer PowerShell:

```powershell
& 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\Tools\Launch-VsDevShell.ps1' -Arch amd64 -HostArch amd64 -SkipAutomaticLocation
cmake --preset msvc-release               # configure (vcpkg builds protobuf and Abseil the first time)
cmake --build --preset msvc-release
ctest --preset msvc-release               # unit tests
cmake --install out/build/msvc-release    # distribution in out/ostinato-windows
```

`msvc-debug` is the Debug equivalent. Everything generated goes to `out/`. To run from the build tree (`out/build/msvc-release`), put `C:\Qt\6.12.1\msvc2022_64\bin` in `PATH`.

**Linux** (Ubuntu 24.04, also in WSL): the presets `linux-release` (GCC 13), `linux-clang-release` (Clang 18) and `linux-asan` (GCC with AddressSanitizer and UBSan) build and test the same code, with `cmake --preset linux-release`, `cmake --build --preset linux-release` and `ctest --preset linux-release`. Qt 6.12.1 comes from `bash .github/scripts/install-qt-linux.sh "$HOME/Qt"`, and the packages are listed in `CLAUDE.md`. There is no Linux package yet: the build is for development and CI. Running drone on Linux needs root or the `CAP_NET_RAW` and `CAP_NET_ADMIN` capabilities, see [the security model](docs/next/SECURITY_MODEL.md).

The distribution:

```
Ostinato.exe, Drone.exe    launchers
COPYING
bin/                       ostinato.exe, drone.exe, Qt and MSVC runtime DLLs, Qt plugins
  themes/                  the six themes (.qss + .rcc)
  fonts/                   Inter + OFL.txt
```

## Releasing

1. `ctest` green and the change committed and pushed. Install a clean distribution into a new folder (`cmake --install` never deletes files, and `out\ostinato-windows` may hold files of your own, so leave it alone): `cmake --install out/build/msvc-release --prefix out/release-dist/1.3.0-custom.2`.
2. Package it, with the next version number:

   ```powershell
   python packaging/make_release.py out/release-dist/1.3.0-custom.2 1.3.0-custom.2 (git rev-parse HEAD) out/release --qt-prefix C:/Qt/6.12.1/msvc2022_64 --vcpkg-installed vcpkg_installed/x64-windows-static-md
   ```

   It writes the zip, the `.nupkg`, the SPDX 2.3 SBOM (`ostinato-<version>-windows-x64.spdx.json`, made by `packaging/make_sbom.py`) and `SHA256SUMS` of the three, leaving out `bin\streams\`, `*.ini` and `*.log`. `--qt-prefix` is the Qt kit (its `sbom` folder is read) and `--vcpkg-installed` the vcpkg folder of the target triplet.
3. Tag it and publish the release:

   ```powershell
   git tag -a v1.3.0-custom.2 -m "Ostinato 1.3.0-custom.2"
   git push origin v1.3.0-custom.2
   gh release create v1.3.0-custom.2 out/release/ostinato-1.3.0-custom.2-windows-x64.zip out/release/ostinato-1.3.0-custom.2-windows-x64.spdx.json out/release/SHA256SUMS --verify-tag --title "Ostinato 1.3.0-custom.2 (Windows x64, Qt 6)" --notes-file notes.md
   ```

4. Publish the package. The GitHub CLI token needs `write:packages` once (`gh auth refresh -h github.com -s write:packages`); then, from Git Bash, so that the token goes through stdin and not on the command line:

   ```bash
   printf 'user = "jflores31:%s"\n' "$(gh auth token)" | curl -sS -K - -X PUT -F "package=@out/release/Ostinato.1.3.0-custom.2.nupkg" https://nuget.pkg.github.com/jflores31
   ```

   The package's `<repository>` links it to this repository.

## License

Ostinato is free software under the GNU General Public License v3 or later ([COPYING](COPYING)); Copyright (C) 2010-2024 Srivats P. A release's source code is its tag. Bundled components: Qt 6 (LGPLv3, dynamically linked; Qt HTTP Server, which only `ostinato-controller` uses, is GPLv3), the Inter font (SIL Open Font License, `bin/fonts/OFL.txt`) and the Microsoft Visual C++ runtime (redistributable). Npcap is not included. Each release carries an SBOM in SPDX 2.3 format (`*.spdx.json`), and [docs/next/DEPENDENCIES.md](docs/next/DEPENDENCIES.md) lists the components and their license gaps.

## Upstream author's note

The upstream README carries this note from Ostinato's author:

> I have been developing and maintaining Ostinato [single-handedly](https://github.com/pstavirs/ostinato/graphs/contributors) for more than 12 years. And during this time I have grudgingly come around to the view that open source cannot survive and thrive without money. Mixing money with open-source is messy, but I don't see a way forward unless we as a community become open to the idea of talking about it and changing our culture so that money is no longer a bad word.
>
> I sell binary licenses on [ostinato.org](https://ostinato.org/downloads) to try and cover the costs of development. Please consider buying those - they are priced low enough that you can afford it or you could just as easily expense them to your organisation.
>
> If you build Ostinato from source and find it useful, please sponsor to keep the lights on and sustain the project.
>
> Srivats P, Author, Ostinato

[![Sponsor](https://img.shields.io/static/v1?label=Sponsor&message=%E2%9D%A4&logo=GitHub&color=%23fe8e86&style=for-the-badge)](https://github.com/sponsors/pstavirs) · Read the Ostinato [origin story](https://ostinato.org/about).
