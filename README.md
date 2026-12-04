# Ostinato 1.3.0 for Windows - Qt 6 build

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

- **Themes:** File → Preferences → Theme. `fluent-dark`, `fluent-light`, `material-dark`, `material-light`, `qds-dark`, `qds-light`, or `default` for the native Windows look. All of them follow the Windows text size (Settings → Accessibility → Text size) and meet WCAG 2.2 AA contrast.
- **Portable mode:** an empty `bin\ostinato.ini` (and `bin\drone.ini` for drone) keeps the settings next to the program instead of in the registry.
- Session (`.ossn`) and stream (`.ostm`) files of earlier Ostinato versions open unchanged.
- Executables are not signed: SmartScreen or an antivirus heuristic may warn the first time.

## What's different from Ostinato 1.3.0

- **Qt 6.12.1 LTS** with no Qt 5 compatibility module, **MSVC** and **CMake** with presets, instead of Qt 5 / MinGW / qmake. User scripts run on QJSEngine (QtScript no longer exists); protobuf stays at 3.21.12.
- **Themes:** new fluent-dark and fluent-light; the upstream material and qds themes on the Fusion style with fixes - contrast, font sizes, hover and focus feedback, dock tabs, the stream dialog's protocol pages. The Inter 4.1 font ships with the program.
- **Fixes:** MAC address input (any separator, never drops digits); port status icons; dock layout and View → Restore Defaults; dialogs no longer hidden by the splash screen; drone start errors reported once, with an Npcap hint; session paths with any Unicode character; signal connections and statistics filters that Qt 6 broke.
- **Windows distribution:** `Ostinato.exe`/`Drone.exe` launchers, Qt and MSVC runtime DLLs next to the executables.
- **Tests:** 18 Qt Test executables run by CTest, locally and in GitHub Actions on Windows and Linux.

The full list, with how each change was checked, is in [the migration plan](docs/superpowers/plans/2026-11-20-ostinato-qt6-msvc.md).

## Building from source

| Tool | Version |
|---|---|
| Visual Studio Build Tools (MSVC, CMake, Ninja, vcpkg) | 2026 (MSVC 14.51) |
| Qt, kit `msvc2022_64` | 6.12.1 |
| protobuf | 3.21.12, built by vcpkg from `vcpkg.json` |
| Npcap SDK | 1.17 |
| Python | 3.x, only to package a release |

Qt 6.12.1 was installed by hand, because aqtinstall 3.3.0 cannot read the Qt repository format from 6.11 on: the archives of the base package `qt.qt6.6121.win64_msvc2022_64` (qtbase, qtsvg, qtdeclarative, qttools, qttranslations, qtdoc, opengl32sw) come from download.qt.io, with their SHA-1 checked against the `.sha1` files served next to them, and are extracted as the `Extract` operations of the package's `Updates.xml` say. The online installer or any other install of the same kit works too.

`CMakePresets.json` expects Qt in `C:\Qt\6.12.1\msvc2022_64` and the Npcap SDK in `D:\SDK\npcap-sdk`; on another machine, override them in a `CMakeUserPresets.json` (ignored by git). Then, from a Visual Studio x64 developer PowerShell:

```powershell
& 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\Tools\Launch-VsDevShell.ps1' -Arch amd64 -HostArch amd64 -SkipAutomaticLocation
cmake --preset msvc-release               # configure (vcpkg builds protobuf the first time)
cmake --build --preset msvc-release
ctest --preset msvc-release               # unit tests
cmake --install out/build/msvc-release    # distribution in out/ostinato-windows
```

`msvc-debug` is the Debug equivalent. Everything generated goes to `out/`. To run from the build tree (`out/build/msvc-release`), put `C:\Qt\6.12.1\msvc2022_64\bin` in `PATH`.

The distribution:

```
Ostinato.exe, Drone.exe    launchers
COPYING
bin/                       ostinato.exe, drone.exe, Qt and MSVC runtime DLLs, Qt plugins
  themes/                  the six themes (.qss + .rcc)
  fonts/                   Inter + OFL.txt
```

## Releasing

1. `ctest` green and the change committed and pushed. Install a clean distribution: `cmake --install` never deletes files, so first remove `out\ostinato-windows` - after saving anything of your own you keep there.
2. Package it, with the next version number:

   ```powershell
   python packaging/make_release.py out/ostinato-windows 1.3.0-custom.2 (git rev-parse HEAD) out/release
   ```

   It writes the zip, the `.nupkg` and `SHA256SUMS`, leaving out `bin\streams\`, `*.ini` and `*.log`.
3. Tag it and publish the release:

   ```powershell
   git tag -a v1.3.0-custom.2 -m "Ostinato 1.3.0-custom.2"
   git push origin v1.3.0-custom.2
   gh release create v1.3.0-custom.2 out/release/ostinato-1.3.0-custom.2-windows-x64.zip out/release/SHA256SUMS --verify-tag --title "Ostinato 1.3.0-custom.2 (Windows x64, Qt 6)" --notes-file notes.md
   ```

4. Publish the package. The GitHub CLI token needs `write:packages` once (`gh auth refresh -h github.com -s write:packages`); then, from Git Bash, so that the token goes through stdin and not on the command line:

   ```bash
   printf 'user = "jflores31:%s"\n' "$(gh auth token)" | curl -sS -K - -X PUT -F "package=@out/release/Ostinato.1.3.0-custom.2.nupkg" https://nuget.pkg.github.com/jflores31
   ```

   The package's `<repository>` links it to this repository.

## License

Ostinato is free software under the GNU General Public License v3 or later ([COPYING](COPYING)); Copyright (C) 2010-2024 Srivats P. A release's source code is its tag. Bundled components: Qt 6 (LGPLv3, dynamically linked), the Inter font (SIL Open Font License, `bin/fonts/OFL.txt`) and the Microsoft Visual C++ runtime (redistributable). Npcap is not included.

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
