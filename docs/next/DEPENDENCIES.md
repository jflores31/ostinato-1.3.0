# Dependencies and licenses

Status: Phase 1 (OST-010), base commit 61c49b8, 2026-12-04.

Inventory of what the Windows x64 distribution contains, links to or is built with (Plan Maestro section 16.2). Evidence tags: **[observed]** checked in this repository or on this build machine, **[documented]** taken from a public document or the project notes, **[not verified]** not checked. No license is written here that was not seen in the repository or in an SBOM file: otherwise the cell says `NOASSERTION` and "not verified".

## Components of the distribution

Link: static (inside an executable), dynamic (DLL next to the executables), bundled (data files), build-only (not shipped), not distributed (needed at run time, installed by the user).

| Component | Pinned version | Direct / transitive | Link | License (SPDX id) | Origin and hash | Platform | Used for | Risk | Evidence |
|---|---|---|---|---|---|---|---|---|---|
| Ostinato (this repo) | 1.3.0, releases `1.3.0-custom.N` | direct | -- | GPL-3.0-or-later | upstream tag `v1.3.0` (`eb9d5eaf1ac00b446ec13fdcf605959c5d78194b`) plus local changes | Windows x64, Linux (build only) | GUI client and drone agent | low | **[observed]** header "any later version" in `client/applymsg.h:3-9`; `COPYING:1-2` is GPL v3; `CMakeLists.txt:3` |
| Qt 6 (Core, Gui, Widgets, Network, Svg, Qml) | 6.12.1 (`find_package` asks for 6.12) | direct | dynamic | `LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only` (the Qt SBOM entry; the project uses it under LGPL 3.0) | download.qt.io, base package `qt.qt6.6121.win64_msvc2022_64`; archive SHA-256 in `.github/scripts/install-qt.ps1:14-21` | Windows x64 | whole GUI, networking, SVG, `QJSEngine` for user scripts | medium: LGPL obligations (relink, notices) | **[observed]** `CMakeLists.txt:10` also asks for Xml and Test, but their DLLs are not in the distribution (only the six above are); license string read from the Qt SBOM files in `<qt-prefix>/sbom`; README says "LGPLv3, dynamically linked" (`README.md:114`) |
| Qt plugins: `platforms/qwindows`, `styles/qmodernwindowsstyle`, `imageformats/{qgif,qico,qjpeg,qsvg}`, `iconengines/qsvgicon`, `tls/{qcertonlybackend,qschannelbackend}`, `networkinformation/qnetworklistmanager` | 6.12.1 | transitive (copied by windeployqt) | dynamic | as Qt above | as Qt above | Windows x64 | platform integration, images, TLS | medium | **[observed]** the 16 Qt files of the distribution, all listed in `sbom/ostinato.spdx.json` |
| protobuf | 3.21.12, port version 4 | direct | static | BSD-3-Clause | vcpkg port (commit `7a874adf6e222ee14c665bd62a2b04a0d65ea1b1`), source `git+https://github.com/protocolbuffers/protobuf@v3.21.12`, SHA-512 `152f8441c325e808b942153c15e82fdb533d5273b50c25c28916ec568ada880f79242bb61ee332ac5fb0d20f21239ed6f8de02ef6256cc574b1fc354d002c6b0`; triplet `x64-windows-static-md` | Windows (vcpkg); Linux uses the distro package (not distributed) | RPC messages and session files; its `cc_generic_services` is what the RPC layer uses | medium: pinned to the last release without abseil (see `CLAUDE.md` "Gotchas") | **[observed]** `vcpkg.json:1-12`, `vcpkg_installed/x64-windows-static-md/share/protobuf/vcpkg.spdx.json` (SPDX-2.3, `licenseConcluded` BSD-3-Clause) |
| Microsoft Visual C++ runtime (`msvcp140*`, `vcruntime140*`, `concrt140`) | file version 14.51.36247.0 (the same on every file) | transitive | dynamic | NOASSERTION (not verified) | copied by `InstallRequiredSystemLibraries` from the Visual Studio redistributable | Windows x64 | C++ runtime of the executables | low | **[observed]** `CMakeLists.txt:82-83`; version read from `VS_FIXEDFILEINFO` of the installed DLLs by `packaging/make_sbom.py` |
| Inter (4 TTF files and `OFL.txt`) | 4.1 | direct | bundled | OFL-1.1 | `https://github.com/rsms/inter`, `Inter-4.1.zip` of the v4.1 release, SHA-256 `9883fdd4a49d4fb66bd8177ba6625ef9a64aa45899767dde3d36aa425756b11e` | Windows x64 | application font | low | **[observed]** `client/CMakeLists.txt:94-97`; license text in `client/fonts/OFL.txt` |
| qhexedit2 | 0.8.4 | direct | static | NOASSERTION: the shipped text is LGPL 2.1 but no source says "only" or "or later" (not verified) | vendored in upstream Ostinato 1.3.0 under `extra/qhexedit2`; no hash | all | hex editor widget of the stream dialog | low | **[observed]** `extra/qhexedit2/CMakeLists.txt:3` (static library), `extra/qhexedit2/src/license.txt:1-2`, `extra/qhexedit2/src/VERSION.txt:1`; `extra/qhexedit2/src/qhexedit.h:22` still says 0.8.3 |
| Themes `material-*` (4 files in `bin/themes/`) | not recorded | direct | bundled | NOASSERTION (not verified) | qt-material, `https://github.com/UN-GCPDS/qt-material`; generated files with their `.rcc` | all | style sheets | medium: no license notice shipped | **[observed]** `client/themes/material-dark.qss:2-3` names qt-material and its author; `client/themes/CMakeLists.txt:3-4` |
| Themes `qds-*` (4 files in `bin/themes/`) | QDarkStyleSheet v3.0.2 | direct | bundled | NOASSERTION (not verified) | named in the files, no URL or hash recorded; generated files with their `.rcc` | all | style sheets | medium: no license notice shipped | **[observed]** `client/themes/qds-dark.qss:10` and `client/themes/qds-dark.qss:2213` ("QDarkStyleSheet v3.0.2"), the same lines of `client/themes/qds-light.qss`; `git ls-tree -r v1.3.0 client/themes` of upstream lists the four `qds-*` files and no license file |
| Themes `fluent-*` (4 files in `bin/themes/`) | -- | direct | bundled | GPL-3.0-or-later (own) | generated by CMake from `client/themes/fluent/fluent.qss.in` and the SVG templates | all | style sheets | low | **[observed]** `client/themes/CMakeLists.txt:1-6` |
| Icons (PNG embedded from `client/icons/`, SVG masters in `client/icons/svg/`) | -- | direct | static (embedded in `ostinato.exe`) | NOASSERTION (not verified) | origin not recorded | all | toolbar and status icons | medium: origin unknown | **[observed]** `client/CMakeLists.txt:64` (`ostinato.qrc`) |
| Npcap SDK | 1.17 | direct (build) | build-only | NOASSERTION (not verified) | `https://npcap.com/dist/npcap-sdk-1.17.zip`, SHA-256 `ab7e1a6cb8d07427e0071ec11be380bd9d2bb19ae6ab3f5ede0698c301638258` | Windows x64 | headers and import libraries for drone | medium: license undetermined | **[observed]** `.github/scripts/install-npcap-sdk.ps1:13-14`; `server/CMakeLists.txt:8-14` |
| Npcap runtime (`wpcap.dll`, `Packet.dll`) | the one installed on the PC | direct (run time) | not distributed | NOASSERTION (not verified; the project notes say it is not redistributable) | npcap.com, installed separately | Windows x64 | packet capture and injection in drone | medium: drone fails without it | **[observed]** `CMakeLists.txt:51` ("Npcap is not redistributable"); **[documented]** `CLAUDE.md` "Toolchain" |
| modeltest | -- | direct (Debug builds only) | build-only | NOASSERTION (not verified) | vendored in `extra/modeltest` | all | model tests | low | **[observed]** `client/CMakeLists.txt:88-90` |
| libpcap, libnl-3, libnl-route-3 | distro package | direct | not distributed (no Linux package is published) | not verified | Ubuntu 24.04 apt | Linux | capture in drone | low | **[observed]** package list in `.github/workflows/linux.yml:43-49` |

## Build tools

Not distributed. Versions are those found on the build machine on 2026-12-04.

| Tool | Version | Evidence |
|---|---|---|
| MSVC (Visual Studio Build Tools 2026) | cl 19.51.36260 (toolset 14.51) | **[observed]** `cl` in the developer shell; **[documented]** `CLAUDE.md` "Toolchain" |
| CMake | 4.3.1 here; the project asks for 3.25 or newer | **[observed]** `CMakeLists.txt:1`, `cmake --version` |
| Ninja | 1.13.2 | **[observed]** `ninja --version`; generator in `CMakePresets.json:9` |
| vcpkg | the one bundled with Visual Studio (manifest mode) | **[observed]** `vcpkg.json:1-12`; **[documented]** `CLAUDE.md` "CI" |
| protoc | 3.21.12 (from the vcpkg port; the apt package on Linux) | **[observed]** `vcpkg_installed/x64-windows-static-md/tools/protobuf/protoc.exe --version`; **[documented]** `CLAUDE.md` "Linux" |
| Python | 3.14.7 here; standard library only | **[observed]** `python --version`; used by `packaging/make_release.py` and `packaging/make_sbom.py` |
| GCC 13, Clang 18 | Ubuntu 24.04 packages | **[documented]** `CLAUDE.md` "Linux" |
| 7-Zip | any (CI and the Qt installer scripts) | **[observed]** `.github/scripts/install-qt.ps1:27-30` |

## GitHub Actions used by the CI

All pinned by commit SHA.

| Action | Version | SHA | Evidence |
|---|---|---|---|
| `actions/checkout` | v7.0.1 | `3d3c42e5aac5ba805825da76410c181273ba90b1` | **[observed]** `.github/workflows/windows.yml:35`, `.github/workflows/linux.yml:36` |
| `actions/cache/restore` and `actions/cache/save` | v6.1.0 | `55cc8345863c7cc4c66a329aec7e433d2d1c52a9` | **[observed]** `.github/workflows/windows.yml:50`, `.github/workflows/windows.yml:61`, `.github/workflows/linux.yml:52`, `.github/workflows/linux.yml:64` |
| `actions/upload-artifact` | v7.0.2 | `cf430e030ddbb5b0abf93d22962f4752f3646cd9` | **[observed]** `.github/workflows/windows.yml:103`, `.github/workflows/linux.yml:80` |

## Linux packages (CI, not redistributed)

`build-essential cmake ninja-build pkg-config clang protobuf-compiler libprotobuf-dev libpcap-dev libnl-3-dev libnl-route-3-dev libgl1-mesa-dev libegl-dev libxkbcommon-dev libfontconfig1 libfreetype6 libdbus-1-3 libglib2.0-0t64 p7zip-full`. **[observed]** `.github/workflows/linux.yml:43-49`. Qt 6.12.1 for Linux comes from `.github/scripts/install-qt-linux.sh:14-19` with pinned SHA-256 hashes.

## License gaps (G7)

Most gaps need a license text or an origin, which needs a download: those follow-ups require approval first. The protobuf one does not need a download.

| Gap | What is missing | Proposed follow-up |
|---|---|---|
| `material-*` themes | the qt-material license notice is not shipped (not in the repository, and not in upstream `v1.3.0`) | with approval, read the license of qt-material in the version the `.qss` was generated from, add the notice to `bin/themes/` and the SBOM |
| `qds-*` themes | the license notice of QDarkStyleSheet v3.0.2 is not shipped | with approval, confirm the license of QDarkStyleSheet v3.0.2 and ship the notice |
| Icons | origin of the PNG and SVG files is not recorded | review the icon set, record each source and license in a file next to `client/icons/` |
| Npcap SDK | license not determined | with approval, read the license of the SDK zip and record it (build-only, so no notice is shipped) |
| Microsoft Visual C++ runtime | the redistribution terms are not shipped with the DLLs | with approval, find the redistributable terms of the Visual Studio version used and ship them or state them |
| qhexedit2 | its LGPL 2.1 text is in the repository (`extra/qhexedit2/src/license.txt`) but is not installed, and "only" or "or later" is not stated | install the notice with the distribution; with approval, check the upstream project for the exact terms |
| Qt 6 | the LGPL-3.0 text (and the Qt notices) are not shipped: only `COPYING` and `bin/fonts/OFL.txt` are installed as notices (**[observed]** the file list in `sbom/ostinato.spdx.json`) | with approval, download the LGPL-3.0 text and the Qt license notice and install them with the distribution |
| protobuf | the BSD-3-Clause notice is not shipped | no download needed: install `vcpkg_installed/x64-windows-static-md/share/protobuf/copyright` (**[observed]** it exists there) as a notice of the distribution |


## Qt files and code signing

**[observed]** The 16 Qt DLLs of the distribution have a valid Authenticode signature (`Get-AuthenticodeSignature`, status `Valid`, signer `CN=The QT Company Oy, O=The QT Company Oy, L=Espoo, S=Uusimaa, C=FI`). The SBOM files Qt installs list those binaries before they were signed: the SHA1 of a Qt DLL equals the SBOM entry only after removing the signature. `packaging/make_sbom.py` accepts a Qt file when its SHA1 is identical, or when it is identical after removing the signature (the certificate table at the end of the file, its entry in the data directory and the header CheckSum set to zero). Any other difference stops the script. The checksums written for each file are those of the distributed (signed) file, and the `comment` of each says how it matched.

## How the SBOM is made

`packaging/make_sbom.py` writes an SPDX 2.3 document of the distribution: one entry per file (the same filter as the zip and the NuGet package), the packages above, and the relationships between them. Qt is described by reference to the SBOMs Qt installs, through `externalDocumentRefs` that carry the SHA1 of each Qt file. `packaging/make_release.py` writes it next to the zip and the package and adds it to `SHA256SUMS`:

```powershell
python packaging/make_sbom.py <dist_dir> <version> <commit> <out_file> --qt-prefix C:/Qt/6.12.1/msvc2022_64 --vcpkg-installed vcpkg_installed/x64-windows-static-md [--created 2026-12-04T10:22:32Z]
```

With the same inputs and the same `--created` the bytes are identical. The copy in [sbom/ostinato.spdx.json](sbom/ostinato.spdx.json) is a **reference** made from the distribution of the base commit (version `1.3.0-custom.dev`, `--created` the commit date in UTC): it shows the shape and the license gaps, and it is not the SBOM of any release. Each release has its own, built from its own distribution; regenerate this copy when the dependencies change (gate G7 of the pull request template, which arrives with this phase). The Npcap runtime is listed as a package with `NOASSERTION` and the comment "not included".
