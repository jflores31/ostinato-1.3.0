# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this repo is

Local customization of **Ostinato 1.3.0** — a Qt5 C++ network packet crafter/traffic generator — cross-compiled from Linux (Debian) to **Windows x86_64** using the MXE toolchain. This is NOT a git repo (upstream ships as a tarball). The Windows distribution lives at `/home/jeshu/Documentos/ostinato-windows/`.

## Build commands

**Every build must start with these two steps** (version.cpp is wiped by the build system because there is no git):

```bash
export PATH="/home/jeshu/mxe/usr/bin:$PATH"
printf 'const char *version = "1.3.0";\nconst char *revision = "custom@";\n' \
    > client/version.cpp
rm -f client/release/version.o
```

**Full rebuild:**
```bash
make -j4
cp client/release/ostinato.exe /home/jeshu/Documentos/ostinato-windows/bin/
```

**After icon changes** (forces QRC regeneration):
```bash
rm -f client/release/qrc_ostinato.cpp client/release/qrc_ostinato.o
make -j4
```

**After RC file changes** (Windows metadata/icon):
```bash
rm -f client/release/ostinato_res.o
make -j4
```

**SVG → PNG icon workflow** (Qt loads images by extension, not content — SVGs must be pre-rendered):
```bash
cd client/icons
rsvg-convert -w 32 -h 32 svg/<name>.svg -o <name>.png
# Then force QRC regen before make
```

## Toolchain locations

| Tool | Path |
|---|---|
| MXE root | `/home/jeshu/mxe/` |
| qmake | `/home/jeshu/mxe/usr/bin/x86_64-w64-mingw32.shared-qmake-qt5` |
| rcc | `/home/jeshu/mxe/usr/x86_64-w64-mingw32.shared/qt5/bin/rcc` |
| windres | `x86_64-w64-mingw32.shared-windres` |
| rsvg-convert | `/usr/bin/rsvg-convert` (package: `librsvg2-bin`) |

Wine is NOT installed — binaries cannot be tested locally; copy to a Windows machine.

## Project structure

```
ostinato-1.3.0/
  client/         Qt GUI app (ostinato.exe)
    icons/        PNG icons used at runtime (embedded in QRC)
    icons/svg/    SVG masters — edit here, then re-render to PNG
    icons/_original_png/  backup of upstream originals
    ostinato.qrc  resource manifest
    ostinato.rc   Windows metadata + icon (VERSIONINFO block)
    main.cpp      entry point — loads Inter font, sets window icon
    macedit.h     MAC address input widget (accepts any format)
    icononlydelegate.h  renders status icons in the port stats table
  common/         shared protocol code (protobuf, protocol implementations)
    macedit.h     MAC address editor used by mac.ui and stp.ui
    macaddressvalidator.h  validator used elsewhere (stpconfig.cpp)
  server/         drone daemon (drone.exe)
    drone.rc      Windows metadata for drone binary
  rpc/            protobuf RPC layer

ostinato-windows/        Windows distribution (deploy target)
  Ostinato.exe           custom launcher (no console, windowed)
  Drone.exe              custom launcher (console, waits for drone)
  bin/
    ostinato.exe / drone.exe
    *.dll                Qt5 + MinGW DLLs
    platforms/           Qt platform plugins
    themes/              6 .qss + 6 .rcc theme files
    fonts/               Inter font family (Regular/Medium/SemiBold/Bold)
```

## Theme system

Six themes in `ostinato-windows/bin/themes/`: `fluent-dark`, `fluent-light`, `material-dark`, `material-light`, `qds-dark`, `qds-light`. Each has a `.qss` and a `.rcc` file.

**Always append overrides at the end of each .qss** — never edit the upstream base sections (material/qds files are 1300+ line generated files). Later rules win in QSS cascade.

Accent colors per theme:
- fluent-dark: `#0078d4`
- fluent-light: `#0067b8`
- material-dark: `#ffd740`
- material-light: `#2979ff`
- qds-dark/light: `#1A72BB`

## Icon design conventions

- Status icon colors: green `#3eb56b`, red `#d05050`, orange `#e67e22`, blue `#0078d4`, gray `#909090`
- Network/port icons: RJ45 frontal view (NOT WiFi arcs, NOT chain links)
- `stroke-width="3"` minimum for icons rendered at 16–24px
- All `frag_*.png` icons (port status composite) must be the same size — currently 24×24

## Key architecture notes

**Main window layout** (`mainwindow.cpp`): `portsWindow` is the `centralWidget` (NOT a dock). `statsDock` (objectName=`"statsDock"`) sits in `BottomDockWidgetArea`. `logsDock_` is tabified with `statsDock`. The top border of `statsDock` is the user-draggable resize handle between ports and stats. Initial stats height set via `resizeDocks({statsDock}, {200}, Qt::Vertical)`.

**Critical invariant**: `statsDock` with objectName `"statsDock"` MUST remain a QDockWidget in BottomDockWidgetArea — `portstatswindow.cpp` calls `mainWindow->findChild<QDockWidget*>("statsDock")` and `mainWindow->tabifyDockWidget(statsDock, dock)` to attach per-stream-stats docks. Removing or renaming it breaks stream stats.

**Layout versioning**: `kMainWindowLayoutVersion = 2` (file scope in mainwindow.cpp). When the saved version in `"mainWindow/layoutVersion"` doesn't match, `restoreState()` is skipped and the default layout (statsDock = 200px) is used. Increment this constant whenever docks are added or removed to avoid corrupt restored layouts.

**Panel resize separator**: `QMainWindow::separator` is styled in all 6 `.qss` files (5px height, semi-transparent, accent color on hover). It appears as a thin horizontal bar between `portsWindow` (centralWidget) and the `statsDock` title bar. Both widgets have `setMinimumHeight(0)` to allow free dragging.

**Port status icon** (`portmodel.cpp:statusIcon()`): builds a composite QPixmap by overlaying `frag_link_*.png` + `frag_exclusive/transmit/capture.png`. Size is read from `frag_link_up.png` width — if you resize one, resize all six.

**Port stats table** (`portstatsmodel.cpp`): vertical header row 0 (`e_COMBO_STATE`) uses 7pt font set via `Qt::FontRole`. The `IconOnlyDelegate` renders only the icon in that row (no text). `text-transform: none` is needed on the vertical header QSS rule to override the global `QHeaderView::section` uppercase rule.

**Stream stats widget name**: `QTableView` inside `streamstatswindow.ui` has objectName `streamStats` (NOT `tvStreamStats`). QSS rules must target `QTableView#streamStats`, not `QTableView#tvStreamStats`.

**MAC address input** (`macedit.h`): accepts any format (`:`, `-`, `.`, space, or no separator). Strips non-hex chars in `value()`, normalizes to `AA:BB:CC:DD:EE:FF` on focus out.

**Theme loading** (`thememanager.cpp`): reads `.qss` + `.rcc` from `<appdir>/themes/` at runtime — no recompile needed for QSS-only changes.

**Inter font**: loaded at startup from `<appdir>/fonts/` via `QFontDatabase::addApplicationFont()`. Falls back to system font if files are missing.

## Windows build metadata

`client/ostinato.rc` and `server/drone.rc` contain `VERSIONINFO` blocks with:
- CompanyName: CBT
- FileDescription: JESHU Custom Build
- Copyright: Copyright (C) 2010-2024 Srivats P.
