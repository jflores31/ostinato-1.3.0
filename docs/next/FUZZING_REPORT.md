# Fuzzing report: `ost-capture` (OST-104)

Status: harness and short runs, 2026-12-10. Long run: pending.

## Scope

The capture reader of `rust/crates/ost-capture` (PCAP, PCAPNG, plain or gzip), through `CaptureReader::from_bytes`, `next_batch`, `counts` and `error`. Nothing else is fuzzed: no FFI, no C++. A broken invariant is a panic, and a panic is a finding.

The reader fuzzed is the one of commit `7a3a83b` (`feat(rust): ost-capture streaming PCAP/PCAPNG/gzip reader with bounded batches`). **[observed]** `git log -1 -- rust/crates/ost-capture`.

## Toolchain

| Tool | Version |
|---|---|
| Rust nightly | `nightly-2026-12-09` (rustc 1.102.0-nightly, 3839a756d 2026-12-08): `-Zsanitizer=address` needs nightly. The repo's `rust-toolchain.toml` (1.100.1) is for everything else |
| cargo-fuzz | 0.13.2 |
| `libfuzzer-sys` | 0.4.13, `(MIT OR Apache-2.0) AND NCSA` (bundles the libFuzzer sources of LLVM) |
| clang / g++ | 18.1.3 / 13.3.0 (WSL Ubuntu, to build libFuzzer) |

The crate is `rust/fuzz` (`ost-capture-fuzz`), outside the workspace (`exclude = ["fuzz"]` in `rust/Cargo.toml`), with its own `Cargo.lock`; the workspace lints and `cargo deny` do not apply to it. It is a development tool: never built by CMake, never distributed. Licenses of every crate: `docs/next/DEPENDENCIES.md`.

## Targets and invariants

`rust/fuzz/src/lib.rs` has the checker `check(bytes, OPTIONS)`, with `max_packet_bytes = 65_536` and `max_decompressed_bytes = 8 MiB`. It reads the bytes twice, with batches (1 packet, 0 bytes) and (65 536 packets, `u32::MAX` bytes).

- **`read_capture`**: any bytes as a file.
- **`read_gzip`**: bytes that start with `1f 8b` go in as they are (corrupt gzip: the decoder); any other bytes are gzip-compressed first (`Compression::fast()`), to fuzz the reader behind the decoder.

Invariants of every batch (each `assert!` names its invariant):

1. Limits: packets at most `max_packets` and data at most `max_bytes`, both clamped as `next_batch` does.
2. The packets cover `data` exactly: `data_offset` is the sum of the previous `captured_len`, the sum is `data.len()`, and each `captured_len <= max_packet_bytes`.
3. `packet_index` counts 0, 1, 2... over the whole file, with no gaps between batches.
4. A timestamp has `nanos < 10^9`.
5. The `(section_index, interface_id)` of a packet was announced in `new_interfaces` of its batch or an earlier one.
6. New interfaces: `interface_id` grows from 0 in each section; at most `MAX_INTERFACES` in all; `name.len() <= 3 * MAX_INTERFACE_NAME_BYTES` (`from_utf8_lossy` writes 3 bytes, U+FFFD, for each invalid byte).
7. Progress: `BatchEnd::More` implies a non-empty batch, so every reading ends.
8. Sticky ends: after `Failed(e)` two more calls give `Failed` with the same error and empty batches, and `error() == Some(&e)`; after `Eof`, two more give `Eof` and empty batches, and `error()` is `None`.
9. At the end, `counts().packets` and `counts().interfaces` are the packets delivered and the interfaces announced.

Differential: both readings give the same interfaces, the same `PacketMeta` (except `data_offset`), the same concatenated data and the same final `BatchEnd`.

## Options and seeds

libFuzzer options, in every run: `-max_len=1048576 -rss_limit_mb=2048 -timeout=30`. With a packet limit of 65 536, `PacketTooLarge` and the `max_bytes` clamp are reached by inputs of 1 MiB at most.

Seeds, from the top level of `tests/corpus/` (without the `.expect` files and `legacy/`), copied into `rust/fuzz/corpus/<target>/` (gitignored): `read_capture` gets the 39 `.pcap` and `.pcapng`; `read_gzip` gets those and the 5 `.gz`, 44 in all.

## Short runs (2026-12-10, WSL, `/mnt/d`)

**Red** (empty `lib.rs`): `cargo +nightly-2026-12-09 fuzz build --fuzz-dir rust/fuzz` failed with `error[E0432]: unresolved imports `ost_capture_fuzz::OPTIONS`, `ost_capture_fuzz::check``.

**Seeds** (`-runs=0`): no panic.

| Target | Seed files | Result |
|---|---|---|
| `read_capture` | 39 | `#40 DONE cov: 574 ft: 1081 corp: 30/528Kb`, `Done 40 runs` (the 39 and the empty input) |
| `read_gzip` | 44 | `#45 DONE cov: 1830 ft: 4574 corp: 40/541Kb`, `Done 45 runs` (the 44 and the empty input) |

**60 s per target** (`-max_total_time=60` and the common options): no finding, nothing in `rust/fuzz/artifacts/`.

| Target | Last status line |
|---|---|
| `read_capture` | `#43188 DONE cov: 709 ft: 1747 corp: 116/48Kb lim: 262261 exec/s: 708 rss: 524Mb` |
| `read_gzip` | `#28038 DONE cov: 2099 ft: 6685 corp: 435/17Mb lim: 262261 exec/s: 459 rss: 498Mb` |

(`lim: 262261` is libFuzzer's growing length limit; the cap stays `-max_len=1048576`.)

## Long run

Pending. Plan: 24 hours of CPU in a copy on the WSL ext4 disk, both targets at once, each `-fork=2 -max_total_time=21600` (2 targets x 2 processes x 6 h). A failure stops the run. Opus fills in this section with the raw data of the logs: `cov`, `ft`, corpus, CPU hours and peak memory.

## Findings

None so far (short runs). A finding is minimised with `cargo fuzz tmin`, its input goes to `rust/crates/ost-capture/tests/fuzz-regressions/<id>.bin`, and a test of `tests/fuzz_regressions.rs` checks that it gives an error, not a panic.

## `simd-adler32`

Its `unsafe` is not reached when reading gzip: the gzip of `flate2` is a raw deflate stream (`DeflateDecoder`, `Decompress::new(false)`: `flate2-1.1.11/src/gz/bufread.rs:249`, `src/deflate/bufread.rs:181`) and `miniz_oxide` does not compute Adler-32 on it (`TINFL_FLAG_IGNORE_ADLER32`, `miniz_oxide-0.9.1/src/inflate/stream.rs:201-204`). **[observed]** by reading those files; not by coverage.

## How to reproduce

From the repository root, in WSL (the nightly and cargo-fuzz installed); `cargo fuzz` takes `--fuzz-dir rust/fuzz` from the root:

```bash
mkdir -p rust/fuzz/corpus/read_capture rust/fuzz/corpus/read_gzip
cp tests/corpus/*.pcap tests/corpus/*.pcapng rust/fuzz/corpus/read_capture/
cp tests/corpus/*.pcap tests/corpus/*.pcapng tests/corpus/*.gz rust/fuzz/corpus/read_gzip/
cargo +nightly-2026-12-09 fuzz run read_capture --fuzz-dir rust/fuzz -- -max_total_time=60 -max_len=1048576 -rss_limit_mb=2048 -timeout=30
cargo +nightly-2026-12-09 fuzz run read_gzip    --fuzz-dir rust/fuzz -- -max_total_time=60 -max_len=1048576 -rss_limit_mb=2048 -timeout=30
# a saved input:
cargo +nightly-2026-12-09 fuzz run read_capture --fuzz-dir rust/fuzz rust/fuzz/artifacts/read_capture/<crash-file>
```

`.github/workflows/fuzz.yml` does the same daily (`cron: '23 4 * * *'`), 10 minutes per target, and uploads `rust/fuzz/artifacts/` if a run fails. Run on a work copy on the ext4 disk of WSL for long runs: the I/O of `/mnt/d` is slow with a big corpus.
