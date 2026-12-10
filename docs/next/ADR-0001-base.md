# ADR-0001: this repository is the base

Status: Phase 1 (OST-010), base commit 61c49b8, 2026-12-04.

- **State:** Accepted.
- **Date:** 2026-12-02.
- **Decided by:** the project owner. **[documented]** the OST-010 brief (task brief of this phase); the date is the one the owner gave, not a date seen in the repository.

Evidence tags: **[observed]** checked in this repository or in the audit clone; **[documented]** from the Plan Maestro; **[not verified]**.

## Context

The Plan Maestro (section 17.3) recommends adopting `hhubb22/ostinato` as the candidate base after auditing its diff, keeping `v1.3.0` as the reference. The audit of Phase 1 ([REPOSITORY_DIFF.md](REPOSITORY_DIFF.md)) found:

- hhubb22 is on Qt 5 and says its Windows build is not validated (its `BUILDING.md`, lines 8 and 156-157); the Plan itself lists this as a high risk (section 17, and R60). **[observed]** `git show hhubb22/master:BUILDING.md`; **[documented]** Plan section 17.
- Upstream `master` has no code: the last two commits delete it, and the repository is archived (2024-04-14). **[observed]** `git log hhubb22/master..master`, [SOURCE_PROVENANCE.md](SOURCE_PROVENANCE.md).
- This repository is already on Qt 6.12.1, MSVC and CMake, builds and tests on Windows and Linux in CI, and has the Phase 1 fixes. **[observed]** `CMakeLists.txt:1-8`, `.github/workflows/windows.yml`, `.github/workflows/linux.yml`, `README.md`, and the commits listed in [FINDINGS-1.3.0.md](FINDINGS-1.3.0.md).
- Of the 60 commits after `v1.3.0` in the two other repositories, 5 are `port-candidate`, 29 `phase-reference`, 7 `equivalent` and 19 `not-applicable`. **[observed]** [REPOSITORY_DIFF.md](REPOSITORY_DIFF.md).

## Decision

This repository is the base of the product. hhubb22 and upstream after 1.3.0 contribute only specific commits, one at a time, through the task cycle of `CLAUDE.md` ("AI workflow": brief, scout, implementer, review). Each commit that comes in:

- carries "Based on <repository> commit <sha> by <author>" in its message;
- adds a row to [SOURCE_PROVENANCE.md](SOURCE_PROVENANCE.md);
- keeps the license of the origin: both are GPL v3 or later, so there is no conflict. **[observed]** `COPYING` of upstream (same blob here) and of hhubb22 (`git show hhubb22/master:COPYING`: GNU GPL version 3); the "or later" of hhubb22's own sources was **[not verified]**.

No merge of either repository is done.

## Consequences

- The history here is the only history of the product; nothing is rebased onto hhubb22.
- Differences with hhubb22 grow over time, so every commit taken needs porting to Qt 6 and C++20; `port-candidate` and `phase-reference` rows are the starting list.
- The first commit of this repository is not the pristine upstream tree (see [SOURCE_PROVENANCE.md](SOURCE_PROVENANCE.md)); the provenance table is the record of what is external.
- Plan section 17.3 recommended the other option; this ADR is the registered deviation (G8 of section 32.4 asks for an ADR when architecture or contracts change).

## Alternatives

| Alternative | Why it was rejected |
|---|---|
| hhubb22 as the base (the Plan's recommendation, section 17.3) | Qt 5 and unvalidated Windows (Plan section 17, R60); the Electron/Svelte desktop, Docker and Qt-free layers it adds are not part of this product; taking it would mean redoing the Qt 6 and MSVC port on a larger tree. |
| upstream `master` | Its code is deleted and the repository is archived: there is nothing to build. |
| upstream `v1.3.0` as pristine base | It is the reference for audits (`git diff v1.3.0 ...`), but this repository already contains the port; starting again from the tag would repeat the work of Phase 1. |
