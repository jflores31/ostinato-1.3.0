## Summary

<!-- What changes and why, in a few lines. -->

Brief: OST-NNN

Risk level: low / medium / high / critical

## How tested

<!-- Exact commands and their real output. A test that never ran does not count as passed. -->

## Gates (Plan Maestro section 32.4)

- [ ] G1 Source: provenance, upstream commit, authorship and license. If code comes from another repository: "Based on <repository> commit <sha> by <author>" is in the commit message and a row is added to `docs/next/SOURCE_PROVENANCE.md`.
- [ ] G2 Build: clean build with `msvc-release` and the `linux-*` presets; CI green.
- [ ] G3 Test: `ctest` passes; a new test for every change in behavior; session and stream fixtures if the file formats are touched.
- [ ] G4 Safety: the ASan/UBSan job is green; external inputs are validated and bounded; no secrets or personal data.
- [ ] G5 Performance: only if a critical path is touched; otherwise write "N/A" and the reason.
- [ ] G6 Docs: `CLAUDE.md`, `README.md` and `docs/next` are up to date.
- [ ] G7 License: licenses of new dependencies checked, SBOM regenerated, notices updated.
- [ ] G8 Review: verdict of the Opus review (PASS); an ADR if the architecture or a contract changes.
