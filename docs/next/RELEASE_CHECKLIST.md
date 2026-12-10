# Release checklist

Status: Phase 1 (OST-010), base commit 61c49b8, 2026-12-04.

The release process of [README.md](../../README.md) ("Releasing") as a checklist. Publishing a release, a tag or a package needs the approval of the project owner each time. Replace `1.3.0-custom.N` and `<commit>` with the real values.

## 1. Before packaging

- [ ] CI is green on the commit to release, in both workflows: `.github/workflows/windows.yml` and `.github/workflows/linux.yml` (Linux: GCC, Clang and the ASan/UBSan job).
- [ ] `ctest --preset msvc-release --timeout 60` passes locally, from the VS developer shell, after `cmake --build --preset msvc-release`.
- [ ] `git status --short` is empty and the commit is pushed.
- [ ] The dependencies did not change, or [DEPENDENCIES.md](DEPENDENCIES.md) and the reference SBOM [sbom/ostinato.spdx.json](sbom/ostinato.spdx.json) were updated in the same change.

## 2. Clean distribution

`cmake --install` never deletes files, and the user keeps own files in `out/ostinato-windows` (for example `bin/streams/*.ostm`): do not delete that folder. Install into a new directory instead:

```powershell
cmake --install out/build/msvc-release --prefix out/release-dist/<version>
```

- [ ] The directory is new (or `bin/streams` was saved first), so the distribution holds no stale files.
- [ ] It has `Ostinato.exe`, `Drone.exe`, `COPYING` and `bin/` with the Qt DLLs, the plugin folders, `themes/` and `fonts/`.

## 3. Package

```powershell
python packaging/make_release.py out/release-dist/<version> 1.3.0-custom.N (git rev-parse HEAD) out/release --qt-prefix C:/Qt/6.12.1/msvc2022_64 --vcpkg-installed vcpkg_installed/x64-windows-static-md
```

- [ ] The script printed three lines: the zip, the `.nupkg` and the `.spdx.json`.
- [ ] It did not stop on a Qt file: every Qt DLL matches the Qt SBOM, identical or after removing the Authenticode signature (see [DEPENDENCIES.md](DEPENDENCIES.md)).
- [ ] `out/release/SHA256SUMS` has exactly three lines, and from Git Bash `cd out/release && sha256sum -c SHA256SUMS` prints `OK` three times.
- [ ] The zip and the `.nupkg` hold the same files as the distribution (the `.nupkg` adds its own 4 package parts), without `bin/streams/`, `*.ini` or `*.log`.

## 4. Review the SBOM

- [ ] Packages in `*.spdx.json`: Ostinato, upstream, protobuf, MSVC runtime, Inter, qhexedit2, the `material` and `qds` themes, Npcap SDK and Npcap.
- [ ] No new `NOASSERTION` license compared with the "License gaps (G7)" table of [DEPENDENCIES.md](DEPENDENCIES.md); any new gap is added there with its follow-up.
- [ ] The version, the commit in `downloadLocation` and the document name match the release.

## 5. Tag and publish

```powershell
git tag -a v1.3.0-custom.N -m "Ostinato 1.3.0-custom.N"
git push origin v1.3.0-custom.N
gh release create v1.3.0-custom.N out/release/ostinato-1.3.0-custom.N-windows-x64.zip out/release/ostinato-1.3.0-custom.N-windows-x64.spdx.json out/release/SHA256SUMS --verify-tag --title "Ostinato 1.3.0-custom.N (Windows x64, Qt 6)" --notes-file notes.md
```

- [ ] The tag is annotated and on a pushed commit; the notes are in English.
- [ ] The NuGet package is pushed as the README ("Releasing", step 4) says: the `gh` token needs `write:packages`, and the token goes through stdin to `curl`, never on the command line.

## 6. Verify the downloads

- [ ] Download the zip, the SPDX file and `SHA256SUMS` from the release page and run `sha256sum -c SHA256SUMS`.
- [ ] Download the `.nupkg` from GitHub Packages (needs a token with `read:packages`) and compare its SHA-256 with the one in `SHA256SUMS`.
- [ ] Unzip into an empty folder and start `Ostinato.exe`; `Drone.exe` needs Npcap installed.

## Signing

Not available: there is no code-signing certificate, so `ostinato.exe`, `drone.exe` and the launchers are unsigned (the Qt DLLs keep the signature of The Qt Company). Integrity rests on `SHA256SUMS`.

## Rollback

- Delete the GitHub release and the tag: `gh release delete v1.3.0-custom.N --cleanup-tag`, or delete the tag by hand on GitHub and locally.
- Delete the package version in GitHub Packages, in the package settings on github.com.
- Record the reason in the log of the task.
