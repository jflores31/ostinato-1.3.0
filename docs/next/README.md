# Documents of Ostinato Next

Status: Phase 1 (OST-010), base commit 61c49b8, 2026-12-04.

Each row names the document and the Plan Maestro section 16.2 row it answers.

| Document | What it holds | Plan 16.2 row |
|---|---|---|
| [SOURCE_PROVENANCE.md](SOURCE_PROVENANCE.md) | where each part of this tree comes from, with hashes | provenance |
| [REPOSITORY_DIFF.md](REPOSITORY_DIFF.md) | the 60 commits of upstream and hhubb22 after v1.3.0, one class each | repository diff |
| [DEPENDENCIES.md](DEPENDENCIES.md) | dependencies and licenses | dependencies |
| [sbom/ostinato.spdx.json](sbom/ostinato.spdx.json) | SBOM in SPDX | SBOM |
| [ARCHITECTURE.md](ARCHITECTURE.md) | targets, data flow, threads, file formats | architecture |
| [SECURITY_MODEL.md](SECURITY_MODEL.md) | attack surface and how to run drone safely | security model |
| [FUZZING_REPORT.md](FUZZING_REPORT.md) | fuzzing of the capture reader `ost-capture`: targets, invariants, runs, findings | fuzzing (OST-104) |
| [RELEASE_CHECKLIST.md](RELEASE_CHECKLIST.md) | steps of a release | release |
| [ADR-0001-base.md](ADR-0001-base.md) | decision: this repository is the base | ADR |
| [ADR-0002-stack.md](ADR-0002-stack.md) | decision: the technology stack | ADR |
| [ADR-0003-rpc-token.md](ADR-0003-rpc-token.md) | decision: an optional shared token on the drone RPC (OST-018) | ADR |
| [FINDINGS-1.3.0.md](FINDINGS-1.3.0.md) | status of the 17 findings and the 12 upstream corrections | findings |

Documents planned for later phases: FFI_CONTRACT, CAPTURE_FORMAT_SUPPORT, IMPORT_COMPATIBILITY_REPORT, PERFORMANCE_BASELINE.

Every fact is tagged **[observed]**, **[documented]** or **[not verified]**.
