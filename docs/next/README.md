# Documents of Ostinato Next

Status: Phase 1 (OST-010), base commit 61c49b8, 2026-12-04; updated in OST-107 (Phase 2), OST-408 (Phase 3) and OST-501 (Phase 4).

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
| [FFI_CONTRACT.md](FFI_CONTRACT.md) | contract v1 of the Rust/C++ bridge of the capture reader: types, ownership, threads, errors, limits, paths | FFI contract (OST-107) |
| [CAPTURE_FORMAT_SUPPORT.md](CAPTURE_FORMAT_SUPPORT.md) | what `ost-capture` reads and what the Preview import makes of it, with each error code and its text | capture format support (OST-107) |
| [IMPORT_COMPATIBILITY_REPORT.md](IMPORT_COMPATIBILITY_REPORT.md) | the two PCAP importers on 44 captures, speed and memory, 4.4 GB reader memory, recommendation for Phase 2b | import compatibility (OST-107) |
| [SAFETY.md](SAFETY.md) | the port leases of drone, the limits of what it sends, its audit log, and who gets in, for whoever runs one that several people use (OST-505, OST-507a, OST-507b, OST-507c) | safety |
| [CONTROLLER.md](CONTROLLER.md) | `ostinato-controller`: how to start it, `controller.ini`, keys and roles, the API, the drones it knows, the jobs it runs, its limits, its data and the proxy in front (OST-502b, OST-503, OST-504a) | controller |
| [SCENARIO_FORMAT.md](SCENARIO_FORMAT.md) | the scenario documents of `ostinato-cli`: keys, rate units, duration, limits, issue codes and an example (OST-404a) | scenario format |
| [TX_BASELINE_REPORT.md](TX_BASELINE_REPORT.md) | the TX before OST-403 and OST-405: benchmarks of the TX helpers and of the packet list build, the loopback measurement of `7132b35` and this build, and the check at the end of Phase 3 | TX baseline (OST-400) |
| [ENGINE_ADAPTERS.md](ENGINE_ADAPTERS.md) | the external traffic engines of drone: TRex STL and ASTF, and MoonGen, their settings, what they send and refuse, and what a laboratory has to check (OST-407a to OST-407c, OST-504b) | engine adapters |
| [RELEASE_CHECKLIST.md](RELEASE_CHECKLIST.md) | steps of a release | release |
| [ADR-0001-base.md](ADR-0001-base.md) | decision: this repository is the base | ADR |
| [ADR-0002-stack.md](ADR-0002-stack.md) | decision: the technology stack | ADR |
| [ADR-0003-rpc-token.md](ADR-0003-rpc-token.md) | decision: an optional shared token on the drone RPC (OST-018) | ADR |
| [ADR-0004-rpc-v2.md](ADR-0004-rpc-v2.md) | decision: RPC v2, with call ids, deadlines, `done` once and optional TLS on the same port (OST-301) | ADR |
| [ADR-0005-traffic-backend.md](ADR-0005-traffic-backend.md) | decision: the `TrafficBackend` contract and the capability manifest of each port, with `getCapabilities` behind `rpc_features` bit 1 (OST-402) | ADR |
| [ADR-0006-controller.md](ADR-0006-controller.md) | decision: `ostinato-controller` as a separate program, port leases in drone, SQLite, API keys with roles, limits and the audit log (OST-501) | ADR |
| [FINDINGS-1.3.0.md](FINDINGS-1.3.0.md) | status of the 17 findings and the 12 upstream corrections | findings |

Documents planned for later phases: PERFORMANCE_BASELINE.

Every fact is tagged **[observed]**, **[documented]** or **[not verified]**.
