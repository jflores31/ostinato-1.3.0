---
name: ostinato-build-windows
description: Build, test, package, publish and check Ostinato 1.3.0 ported to Qt 6.12 + MSVC + CMake on Windows x64 (this repo). Use it for any configure/compile/link, ctest, cmake --install, windeployqt, launcher, theme or font deployment task here, for a GitHub Release or the NuGet package on GitHub Packages, for running the app to see a change working, and whenever a build, a test or the installed app fails (protobuf, Npcap/WinPcap, missing Qt plugins or DLLs, QSS themes, drone not starting) - even when the user only says "compila", "prueba", "empaqueta", "instala", "publica" or "¿funciona?".
---

# Ostinato on Windows: build, test, package, check

Ostinato is two programs: `ostinato.exe` (Qt Widgets GUI) and `drone.exe` (agent that sends and captures packets through Npcap, listening on TCP 7878). Everything builds with CMake presets from a Visual Studio developer shell; the distribution comes out of `cmake --install`.

## 1. Environment

Enter the VS Build Tools x64 developer shell in the PowerShell session that will build (environment variables do not survive between separate tool calls, so do it in the same command):

```powershell
. .claude/skills/ostinato-build-windows/scripts/devshell.ps1
```

It prints `"vswhere.exe" no se reconoce...` - harmless. Paths it relies on, all in `CMakePresets.json`: Qt 6.12.1 `msvc2022_64` in `C:\Qt\6.12.1\msvc2022_64`, Npcap SDK in `D:\SDK\npcap-sdk`, vcpkg from Build Tools. On another machine override them in a gitignored `CMakeUserPresets.json` rather than editing the presets.

Rust: rustup with the toolchain of `rust-toolchain.toml` (1.100.1); put `$env:USERPROFILE\.cargo\bin` in `PATH` in the same command (CMake runs `cargo` through Corrosion, and `make_sbom.py` runs `cargo metadata`). Corrosion 0.6.1 is fetched by CMake (a hash is pinned).

## 2. Build and test loop

```powershell
cmake --preset msvc-release                  # only the first time or after cache changes
cmake --build --preset msvc-release
ctest --preset msvc-release --timeout 60     # all Qt Test executables
```

- Rust checks, from the repository root (use `$env:CARGO_TARGET_DIR = 'out/cargo/windows'`): `cargo fmt --manifest-path rust/Cargo.toml --all -- --check`, `cargo clippy --manifest-path rust/Cargo.toml --workspace --all-targets --locked -- -D warnings`, `cargo test --manifest-path rust/Cargo.toml --workspace --locked`. The CMake build also builds the bridge crate (the `ost_ffi` step runs in every build).
- Builds are incremental (Ninja); CMake reconfigures by itself when a `CMakeLists.txt`, a `.qss`, a fluent template or token file changes.
- One test: `out\build\msvc-release\tst_macedit.exe -o result.txt,txt` (Qt bin dir in `PATH`), or `ctest --preset msvc-release -R tst_macedit`. Widget tests use the `offscreen` platform; it has no system fonts unless `QT_QPA_FONTDIR=C:/Windows/Fonts`.
- New test: `tests/tst_<name>.cpp` with its own `main()`, registered with `ost_add_test()` in `tests/CMakeLists.txt` (see the existing ones for sources, include dirs and libs). Write the test first and watch it fail against the old code: several tests here exist because a "fix" was wrong the first time.
- Warning `C4805` in `client/streamconfigdialog.cpp:857` is upstream and known.

## 3. Run the app and look

Tests do not show what the user sees, so for UI changes run the real program:

- From the build tree `out\build\msvc-release\` (with `C:\Qt\6.12.1\msvc2022_64\bin` in `PATH`). `ostinato.exe` starts `drone.exe` from its own directory.
- **Portable mode** gives a known state: an `ostinato.ini` next to `ostinato.exe` replaces the registry settings. Use an empty one for the default dock layout, `[General]` + `Theme=fluent-dark` (etc.) to start with a theme. Copy the executables to a scratch folder for this rather than leaving an ini in the build tree.
- **Logs:** release builds log only with `-d`; set `QT_FORCE_STDERR_LOGGING=1` and redirect stderr. Qt writes it in the ANSI code page: read it with `Get-Content -Encoding Default`.
- **Screenshots:** `scripts/probe.ps1 -Exe <ostinato.exe> -Out <png> -Log <log> [-AppArgs ...]` starts the program, lists its visible windows (main window, message boxes - a splash still up shows as an extra window), brings the top one to the front, captures the area and stops only the processes it started. Without bringing the window to the front the capture shows whatever covers it.

## 4. Package

```powershell
Remove-Item out\ostinato-windows -Recurse -Force -ErrorAction SilentlyContinue   # install never deletes stale files
cmake --install out/build/msvc-release        # -> out/ostinato-windows (the presets' installDir)
powershell -NoProfile -File .claude/skills/ostinato-build-windows/scripts/dist-test.ps1
```

The user runs the distribution from `out\ostinato-windows` and keeps files there (e.g. saved streams in `bin\streams\`): before removing the folder, look for anything that `cmake --install` did not put there and ask.

Layout: `Ostinato.exe` and `Drone.exe` (launchers, `launcher/`) at the top; `bin/` with `ostinato.exe`, `drone.exe`, `themes/`, `fonts/`, Qt DLLs, plugins in `bin/platforms`, `bin/styles`... (no `qt.conf`) and the MSVC runtime DLLs; `COPYING`. About 40 MB. Npcap is not redistributable: drone needs it installed.

`dist-test.ps1` copies the distribution to a folder with a space in its name, keeps only Windows in `PATH` and checks: `Drone.exe -v` (console launcher, redirected output, exit code, Npcap loaded), `Ostinato.exe` with a session file path containing spaces (the "File not found" dialog proves the argument arrived intact), and drone started by ostinato listening on 7878. A freshly copied executable can be slow the first time (antivirus scan): rerun once before calling a failure real.

## 4b. Publish (GitHub Release and NuGet package)

Only when the user asks; each publish, tag push and package push is outward-facing. `README.md` ("Releasing") has the commands; `CLAUDE.md` ("Release") the conventions. In short:

1. Clean `cmake --install` of a committed, pushed `HEAD`, `ctest` green.
2. `python packaging/make_release.py out/ostinato-windows <version> <commit> out/release` - zip, `.nupkg`, `SHA256SUMS`; it leaves out `bin/streams/`, `*.ini`, `*.log`. Versions: `1.3.0-custom.N`.
3. Annotated tag `v<version>`, `git push origin <tag>`, `gh release create <tag> <zip> out/release/SHA256SUMS --verify-tag --title ... --notes-file ...` (notes in English).
4. NuGet: the `gh` token needs `write:packages`, a scope only the user can grant. In the Terminal panel `gh auth refresh -h github.com -s write:packages` stops at an "Authenticate Git" question the user may not see; run it in the background without a TTY instead (`GH_PROMPT_DISABLED=1 ... < /dev/null`): it prints the one-time code and the URL `https://github.com/login/device` - relay both, and the command ends once the user authorizes. Then the curl push from `README.md` (token through stdin, never on the command line).
5. Download the zip and the package back (`gh release download`, `https://nuget.pkg.github.com/jflores31/download/ostinato/<version>/ostinato.<version>.nupkg`) and compare SHA-256 with `out/release`.

## 5. Themes and fonts

- Six themes in `client/themes/`; `client/themes/CMakeLists.txt` copies or generates them to `themes/` next to the executables. `ThemeManager` switches the base style to Fusion while a theme is on and applies the link colour each theme declares (`ostinato-link-color: <colour>` in a comment - style sheets cannot set it).
- **Upstream themes** (`material-*`, `qds-*`) are generated files: add rules only at the end, in the "Ostinato overrides" block. Rewriting them in place makes later upstream updates impossible to merge.
- **Fluent themes:** edit `client/themes/fluent/fluent.qss.in`, the tokens in `fluent-<theme>.cmake` or `fluent/icons/*.svg.in`; the `.qss` in the build tree is generated.
- Contrast target WCAG 2.2 AA: text and links 4.5:1, accents and input strokes 3:1.
- `tests/tst_thememanager.cpp` covers style, link colour, resources and the native look back.
- Fonts: Inter 4.1 in `client/fonts/` (SIL OFL, `OFL.txt` must ship with them), copied to `fonts/`; `main.cpp` loads them. Material themes override the family to Inter. Theme font sizes are `system-font-size`, which `ThemeManager::setTheme()` replaces with the application font's point size (never a fixed pt/px size).

## 6. Pitfalls (symptom - cause - fix)

| Symptom | Cause | Fix |
|---|---|---|
| cargo rebuilds everything, or fails on files of the other OS, after using the same worktree from Windows and WSL | one `target` folder shared by both | `CARGO_TARGET_DIR=out/cargo/windows` on Windows and `out/cargo/linux` in WSL, never the same one; CMake's own cargo build keeps its target inside the build folder |
| `protobuf 36.2 is required, found ...` at configure, or protobuf errors after "updating" vcpkg | protobuf other than 36.2 (the RPC layer is checked against 36.2 only) | Keep the `vcpkg.json` override (7.36.2#1) and the baseline of `vcpkg-configuration.json`; descriptor getters return `std::string_view` |
| `LNK2001` on `version`/`revision` | a `char *` declaration somewhere | MSVC decorates the type: declare them only through `common/version.h` (`extern const char *`) |
| drone fails to start, `STATUS_DLL_NOT_FOUND`, or finds no interfaces | old WinPcap in `System32` loaded first, or Npcap missing | drone delay-loads `wpcap.dll`/`Packet.dll` from `System32\Npcap` (`SetDllDirectoryW`); install Npcap |
| install fails in windeployqt with `EXECUTABLE "/ostinato.exe"` | versionless `qt_generate_deploy_script` is a macro and expands `${QT_DEPLOY_BIN_DIR}` at configure time | use `qt6_generate_deploy_script` |
| `Ostinato.exe` replaces `ostinato.exe` | Windows file names ignore case | launchers build to `out/build/<preset>/launcher/` |
| white lines in table cells or odd focus frames under a theme | the Qt 6.8 `windows11` style draws under style sheets | ThemeManager uses Fusion with a theme; do not remove it |
| `QApplication::style()->name()` is empty | with a style sheet set, `style()` is the nameless style sheet proxy | read the name with no style sheet set |
| `QObject::connect: Cannot queue arguments of type 'QProcess::ProcessError'` | queued `SIGNAL()`/`SLOT()` connection | pointer-to-member `connect` |
| link text unreadable on a theme | palette Link not set | declare `ostinato-link-color` in the theme |
| layout restored badly after a Qt upgrade or dock change | saved `restoreState()` data | bump `kMainWindowLayoutVersion` (`mainwindow.cpp`) |
| a changed header does not rebuild the objects that include it; odd crashes (fields read at the wrong offset) after an incremental build | Ninja recorded no header dependencies: a localized cl writes its `/showIncludes` prefix in the console code page, which the prefix CMake detected does not match | the presets set `VSLANG=1033` (English language pack of Build Tools): build with `--preset`, configure again with `--fresh` after installing the pack; `ninja -t deps` must show dependencies for every source with headers |
| PowerShell script mixes up two variables | PowerShell names ignore case (`$G` is `$g`) | distinct names |
| "the file contains a virus or potentially unwanted software"; `ostinato.exe` (build tree or a copy) unreadable or gone | Windows Defender heuristic detection (`Trojan:Win32/Bearfoos.A!ml`) of a freshly built, unsigned exe, seen when run from a `%TEMP%` copy | never touch Defender settings or exclusions: tell the user, who can review it in Windows Security > Protection history (allow, or submit as a false positive); relinking writes a new file |
| Dock tabs ("Port Statistics", "Logs") blank, now and then, with material/qds themes | an empty `QTabBar` left over the real one after re-adding a dock that was already tabified (Qt 6.8) | dock again only what is out of place: `arrangeBottomTabbedDocks()`, `tst_docklayout` |
| small `<img>` in a label with stepped edges, or Qt's "image not found" icon instead of it | QLabel scales rich text images without smoothing, and does not ask the default resource provider | `richTextIcon()` + `label->setResourceProvider(richTextIconProvider())`, `tst_richtexticon` |
| qds themes: fields without a box, flat buttons on the stream dialog's Protocol Data pages | QDarkStyle's `QToolBox QScrollArea QWidget QWidget` rule (QToolBox puts each page in a QScrollArea) applies to every control on the page | the overrides at the end of `qds-*.qss` restore each control's rule one type selector more specific; `toolBoxPagesLookAsElsewhere` |
| a fluent rule for a text area (or any QFrame subclass) has no effect | `QFrame[frameShape="6"]` (0,1,1) outweighs a type selector (0,0,1) | a state selector, e.g. `QTextEdit:enabled`, placed after the QFrame rule and before `:focus` |
| input border hard to see, or combo/spin box arrows grey while enabled (qds) | upstream qds strokes at 1.5:1 / 2:1 and the disabled arrow images in the normal state | qds overrides; `inputBoundariesContrast` checks the six themes |
| theme text does not follow the Windows text size | a fixed `pt`/`px` font size in the `.qss` | `font-size: system-font-size` (ThemeManager replaces it), `tst_thememanager` |
| UI Automation: a port or stream selected with `SelectionItem.Select()`, `SetFocus()` or Invoke, but the ports window does not show it | in Qt item views those change the selection, not the current index | with the user's OK for keyboard/mouse: keys in the tree, double click on a stream's icon column (the name column is editable: a double click edits it and emits no `activated()`) |
| a capture of a dialog shows areas in the wrong colours (qds-dark protocol page light) | `PrintWindow(PW_RENDERFULLCONTENT)` renders some Qt areas wrongly | capture the screen (`CopyFromScreen`) with the app in front |
| a child `powershell -Command "..."` fails: `kernel32` does not exist, a string lost its quotes | PowerShell 5.1 drops the double quotes of a native command's arguments | pass the script with `-EncodedCommand` (UTF-16LE base64) |
| `gh api /users/...` from Git Bash: `invalid API endpoint: "C:/Program Files/Git/users/..."` | MSYS rewrites arguments that look like paths | omit the leading slash: `gh api users/...` |
| `QObject::connect: No such signal QSpinBox::valueChanged(QString)` (or another overload) | string `SIGNAL()` connect to a signal overload Qt 6 removed: compiles, fails at run time | pointer-to-member `connect`; add the dialog to `tst_signalconnections` |

## 7. Before committing

- `ctest` green, and for UI changes a look at the real app (section 3).
- This project requires a UI review for anything touching the interface: `qt-development-skills:qt-ui-design` (layout, themes, contrast, states) and `qt-development-skills:qt-cpp-review` (Qt C++ code), checking Qt APIs with the qt-docs MCP; resolve the findings before the commit.
- `CLAUDE.md` describes the architecture and the invariants (for instance the `statsDock` object name that stream stats depend on); keep it current when they change.
