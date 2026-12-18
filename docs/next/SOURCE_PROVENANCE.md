# Source provenance

Status: Phase 1 (OST-010), base commit 61c49b8, 2026-12-04.

Where the code of this repository comes from (Plan Maestro section 16.2, "SOURCE_PROVENANCE.md"). Evidence tags: **[observed]** checked in this repository or in the audit clone, with a `path:line` or the git command; **[documented]** taken from the Plan Maestro or from public documentation, with the section; **[not verified]** not checked. Nothing is written here as a license or an origin unless it was seen in the repository, in the audit clone or in an SBOM file.

The audit clone is the bare repository `out/audit/ostinato-upstream.git` (ignored by git), with the remotes `origin` (pstavirs/ostinato) and `hhubb22`, and this repository's `main` at `refs/ours/main`. Every `git` command below is run as `git --git-dir=out/audit/ostinato-upstream.git <command>` and only reads it.

## Upstream

| Item | Value | Evidence |
|---|---|---|
| Repository | `https://github.com/pstavirs/ostinato` (archived on 2024-04-14) | **[observed]** remote `origin` in the clone's `config`; **[documented]** Plan section 17 Annex D, R02 |
| Tag | `v1.3.0`, an annotated tag; tag object `a329dbed8e26d2b4a6421a924aac13e78554d606`, tagged 2023-10-25 | **[observed]** `git for-each-ref refs/tags/v1.3.0`, `git show --no-patch --format=fuller v1.3.0` |
| Commit | `eb9d5eaf1ac00b446ec13fdcf605959c5d78194b` "Bump version to 1.3.0", 2023-10-19 | **[observed]** `git rev-parse v1.3.0^{commit}` |
| Author | Srivats P. (author, committer and tagger) | **[observed]** the same `git show` |
| License | GPL v3 or later: the text of `COPYING:1-2` is GPL version 3, and the header of `client/applymsg.h:3-9` says "either version 3 of the License, or (at your option) any later version" | **[observed]** both files; `COPYING` has the same blob in `v1.3.0` and in the baseline (`94a9ed02...`) |
| Later history | `master` is `9460b067efa7f423fd07b314f9138b79cab39d77` (2024-04-14); its last two commits, `e5c8018` and `9460b06`, delete the code. 15 real commits sit between `v1.3.0` and the deletions | **[observed]** `git log --format='%h %ad %an %s' --date=short v1.3.0..master`; classified one by one in [REPOSITORY_DIFF.md](REPOSITORY_DIFF.md) |

## ZIP of the Plan, section 18

The Plan was written from `ostinato-1.3.0 (1).zip`: 1,511,189 bytes, SHA-256 `cef434c25feb1b724024bef953065e33136099a671e2da7eb2fecdb2f682de4d`, without `.git`, with the packaging date 2023-10-19. **[documented]** Plan section 18, "Identidad verificable del archivo". **[not verified]**: the ZIP is not in this repository or on the build machine, so the hash was not recomputed and the ZIP was not compared with the tag (the Plan itself asks for that comparison and does not treat the name as proof).

## First commit of this repository against `v1.3.0`

CLAUDE.md used to say that the first commit was the upstream tree. It is not exactly that.

- The first commit is `0b45670485bda8fd185b8212cd5bd94a1808e441` (2026-11-20), "baseline: Ostinato 1.3.0 tree as copied from the MXE/Debian build". **[observed]** `git log --reverse refs/ours/main`; its message adds "Sources and assets only; MXE-generated Makefiles, moc/ui/pb files and binaries are ignored. Adds .gitattributes (LF everywhere) and the Qt6/MSVC/CMake migration plan". Where that MXE/Debian copy came from is **[not verified]**.
- `git diff --name-status v1.3.0 0b45670` lists 211 files: 122 added (A), 89 modified (M), none deleted. `git diff --numstat` shows 204 with content changes (113 of them binary) and 7 without any line change: 6 files that only change mode from 100755 to 100644 (`common/gmp.cpp`, `common/gmp.h`, `common/gmp.proto`, `common/gmp.ui`, `common/igmp.proto`, `common/mld.proto`; `git diff --summary` prints "mode change") and one empty added file, `client/icons/logo_traced.svg`. **[observed]**
- What the 211 files are (all **[observed]** in `git diff --name-status v1.3.0 0b45670`):

| Category | Files | Notes |
|---|---|---|
| Icons | 174 under `client/icons/`: 117 added (54 of them the PNG originals in `client/icons/_original_png/`) and 57 modified | 173 have content changes; the 174th is the empty `client/icons/logo_traced.svg` |
| Repository files | `CLAUDE.md`, `.gitattributes`, `.gitignore` | 3 files |
| Client sources | 20 files of `client/`: `.ui` files (about, logs, port config, port stats, ports, port widget), `.cpp`/`.h` of the main window, ports, port stats, streams and preferences, `client/icononlydelegate.h`, `client/ostinato.qrc`, `client/ostinato.rc` | 20 files |
| Common sources | `common/macedit.h`, `common/streambase.cpp` (one line), and the 6 mode-only files above | 8 files; no `.proto` file changes content |
| Server | `server/drone.pro`, `server/drone.rc`, `server/winhostdevice.h`, `server/winpcapport.h` | 4 files |
| Migration plan and tooling | `docs/superpowers/plans/2026-11-20-ostinato-qt6-msvc.md`, `extra/modeltest/target_wrapper.sh` | 2 files |

174 + 3 + 20 + 8 + 4 + 2 = 211.

The one line of `common/streambase.cpp` is in `StreamBase::frameLen()` (line 238 in the baseline, `git show 0b45670:common/streambase.cpp`), where the random frame length seeds `qsrand`:

```
-            qsrand(reinterpret_cast<ulong>(this));
+            qsrand(static_cast<uint>(reinterpret_cast<quintptr>(this)));
```

The full list of the 211 files is the output of `git diff --name-status v1.3.0 0b45670`. So the right sentence is: the first commit is the upstream 1.3.0 tree plus earlier local changes, and the repository has no commit of the pristine tag.

## External components inside the tree

Everything that is not Ostinato's own code and is stored in the repository, or fetched by the build. The versions and licenses of what the distribution ships are in [DEPENDENCIES.md](DEPENDENCIES.md) and in the SBOM [sbom/ostinato.spdx.json](sbom/ostinato.spdx.json); this table says where each one sits in the tree and what was changed.

| Component | Version | Origin | License | Location in the tree | Hash (git tree or blob at `v1.3.0`) | Modifications here |
|---|---|---|---|---|---|---|
| qhexedit2 | 0.8.4 (`extra/qhexedit2/src/VERSION.txt:1`; `extra/qhexedit2/src/qhexedit.h:22` still says 0.8.3) | vendored by upstream 1.3.0 **[observed]** it is in `git ls-tree -r v1.3.0 extra`; the upstream URL is **[not verified]** | the text shipped is LGPL 2.1 (`extra/qhexedit2/src/license.txt:1-2`); "only" or "or later" is not stated by the file | `extra/qhexedit2/` | tree `84b357a750aea2dd30fe78fafe381e9090b3ce1a`, identical in `v1.3.0` and in the baseline | `extra/qhexedit2/qhexedit2.pro` removed, `extra/qhexedit2/CMakeLists.txt` added, a one-line change in `extra/qhexedit2/src/qhexedit.cpp` (`git diff --stat 0b45670 HEAD -- extra/qhexedit2`) |
| modeltest | not recorded | vendored by upstream 1.3.0 (`git ls-tree -r v1.3.0 extra`); it is a file of the Qt test suite | the header names "The Qt Company Ltd." and a `QT_BEGIN_LICENSE:GPL-EXCEPT` block (`extra/modeltest/modeltest.h:1-12`); no SPDX id is asserted | `extra/modeltest/` (linked in Debug builds only: `CMakeLists.txt:35-37`) | tree `a801482f26005dc5ff40764562e3b6fbbabe653a` at `v1.3.0`; the baseline adds `target_wrapper.sh` | `.pro` removed, CMake added, a 4-line change in `extra/modeltest/modeltest.cpp` |
| Themes `material-*` | generated by qt-material 2.8.18 (`client/themes/material-dark.qss:1307`) | `https://github.com/UN-GCPDS/qt-material` (`client/themes/material-dark.qss:2`); in `v1.3.0` | not stated in the files; no notice shipped | `client/themes/material-*.qss` and `.rcc` | tree of `client/themes` at `v1.3.0` and in the baseline: `362c24548bdaefc1a1750831cebf3e1e3ac54cd9`; `material-dark.qss` blob `0a968a4f37b864c3fddae39c0e69b5e84622d796` | a block "Ostinato overrides" appended at the end (CLAUDE.md "Theme system"); blob now `0945d509f45d27f6664af7c0a0137a3b41840198` |
| Themes `qds-*` | "QDarkStyleSheet v3.0.2" (`client/themes/qds-dark.qss:10`, `:2213`) | named in the files; no URL recorded; in `v1.3.0` | not stated; no notice shipped | `client/themes/qds-*.qss` and `.rcc` | `qds-dark.qss` blob `584d689677ec70e640f5d9b6e51d65d93372097c` at `v1.3.0` and in the baseline | same appended block; blob now `4b49de68fae778777ef5bc3c3d4619a575630e0e` |
| Themes `fluent-*` | -- | own work of this repository, generated by CMake (`client/themes/CMakeLists.txt:5-7`) | GPL-3.0-or-later, as the rest | `client/themes/fluent/` | -- | -- |
| Inter | 4.1 | downloaded by the build from the Inter 4.1 release (`client/CMakeLists.txt:95-97`); not stored in git as a zip | SIL OFL 1.1, text in `client/fonts/OFL.txt` | `client/fonts/` (four TTF files and the license text) | SHA-256 of the zip in `client/CMakeLists.txt:97` | none |
| Icons | -- | origin not recorded in the repository; 174 files of `client/icons/` differ from `v1.3.0` (see above) | not verified | `client/icons/`, embedded by `client/ostinato.qrc` | -- | the PNG originals of upstream sit in `client/icons/_original_png/` |
| protobuf | 36.2 (port 7.36.2#1; with Abseil and utf8-range) | built by vcpkg from `vcpkg.json`, not stored in the tree | BSD-3-Clause per the vcpkg SPDX file | `vcpkg_installed/` (ignored by git) | see DEPENDENCIES.md | none |

## Reproduction

Commands for the audit, from the Plan Maestro Annex A, adapted to the bare clone and to this repository. They need network access only for the two clones.

```
git clone --bare https://github.com/pstavirs/ostinato.git out/audit/ostinato-upstream.git
git --git-dir=out/audit/ostinato-upstream.git remote add hhubb22 https://github.com/hhubb22/ostinato.git
git --git-dir=out/audit/ostinato-upstream.git config remote.hhubb22.fetch "+refs/heads/*:refs/remotes/hhubb22/*"
git --git-dir=out/audit/ostinato-upstream.git fetch hhubb22
git --git-dir=out/audit/ostinato-upstream.git fetch . "<path of this repository's main>:refs/ours/main"

git --git-dir=out/audit/ostinato-upstream.git show --no-patch --format=fuller v1.3.0
git --git-dir=out/audit/ostinato-upstream.git diff --name-status v1.3.0 0b45670
git --git-dir=out/audit/ostinato-upstream.git diff --summary v1.3.0 0b45670
git --git-dir=out/audit/ostinato-upstream.git merge-base master hhubb22/master
git --git-dir=out/audit/ostinato-upstream.git log --format='%h %ad %an %s' --date=short v1.3.0..318fe12
git --git-dir=out/audit/ostinato-upstream.git log --format='%h %ad %an %s' --date=short 318fe12..hhubb22/master
git --git-dir=out/audit/ostinato-upstream.git diff --find-renames --name-status v1.3.0...hhubb22/master
```

How the audit clone of this phase was created is **[not verified]** beyond the clone's `config`: the remotes and the `hhubb22` refspec are as above, and `refs/ours/main` is `7132b35b897d8dcfbc5d680d6e7acabb11392f1b`, an earlier commit of this repository, so the audit sees `refs/ours/main` as it was when the clone was made.

## Attribution rule

Code taken from upstream after 1.3.0 or from hhubb22 enters only through the task cycle, one commit at a time, with "Based on <repository> commit <sha> by <author>" in the commit message and a row added here. See [ADR-0001](ADR-0001-base.md). No commit has been brought in so far: **[observed]** `git log` of this repository contains no such line, and [REPOSITORY_DIFF.md](REPOSITORY_DIFF.md) only classifies.
