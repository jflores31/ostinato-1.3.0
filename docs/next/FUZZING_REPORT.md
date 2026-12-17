# Fuzzing report: `ost-capture` (OST-104)

Status: harness, short runs and the long run (24 CPU-hours), 2026-12-10. No crash, no out-of-memory; five timeouts that do not reproduce (see "Findings").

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

2026-12-10, from 16:09:59 to 22:11:33 UTC, in a copy on the WSL ext4 disk (Ubuntu 24.04, 12 logical CPUs, Intel i5-10400). Reader of commit `7a3a83b` (unchanged since: `git log -1 -- rust/crates/ost-capture/src/reader.rs`), harness of commit `383af61`. Both targets at once, each `cargo +nightly-2026-12-09 fuzz run <target> --fuzz-dir rust/fuzz -- -fork=2 -max_total_time=21600 -max_len=1048576 -rss_limit_mb=2048 -timeout=30` under `/usr/bin/time -v`, seeded as above. In fork mode libFuzzer keeps going after a timeout or an out-of-memory (`-ignore_timeouts` and `-ignore_ooms` default to 1 there) and stops at a crash. **[observed]** in the logs of the run.

| Target | Last status line | Corpus at the end | Wall time | CPU (user + system) | Peak RSS of one process | Exit |
|---|---|---|---|---|---|---|
| `read_capture` | `#34312726: cov: 1677 ft: 6879 corp: 733 exec/s: 416 oom/timeout/crash: 0/4/0 time: 21693s job: 296` | 742 files, 7.7 MB | 6:01:33 | 41 948 s + 1 397 s = 12.0 h | 684 052 KB | 0 |
| `read_gzip` | `#10175608: cov: 2351 ft: 8481 corp: 822 exec/s: 204 oom/timeout/crash: 0/1/0 time: 21688s job: 293` | 828 files, 39 MB | 6:01:28 | 42 381 s + 950 s = 12.0 h | 680 008 KB | 0 |

24.1 CPU-hours in all, 44.5 million executions. Coverage grew little in the last hours: `read_capture` was at `cov: 1669 ft: 6858` at 16 736 s and `read_gzip` at `cov: 2315 ft: 8231` at 13 622 s. (`cov` and `ft` are libFuzzer's counters of edges and features; the corpus is the `rust/fuzz/corpus/<target>/` of the copy, seeds included.)

## Findings

**No crash and no out-of-memory** in the short runs and the long run: no broken invariant, no panic.

**Five timeouts, none reproducible.** The long run saved five `timeout-*` inputs: four of `read_capture` (64, 94, 386 and 2 237 bytes) and one of `read_gzip` (126 bytes), written at 20:00, 20:52, 21:55, 21:56 and 22:01 UTC. Triage, on the same build after the run:

- each input run 100 times by the fuzz binary with `-runs=100 -timeout=5`: no timeout; 19.6 s to 35.2 s for the 100 runs, so 0.2 to 0.35 s per run under AddressSanitizer;
- each input read by the release build of `examples/scan` (`out/cargo/linux/release/examples/scan`): 0.01 s, at most 18 304 KB of RSS, and the expected error at the end (exit code 1).

A run near 0.3 s cannot pass the 30 s limit by itself; the cause of the five timeouts is **[not verified]**: most likely stalls of the WSL virtual machine on a PC that was doing other work at the same time. They are not counted as findings, and no regression input was added.

They are still the slowest inputs found, and the reason is a property of the reader: a PCAPNG block header can declare up to `MAX_BLOCK_BYTES` (16 MiB), and the reader sizes its buffer to the declared length, zero-filled, before it reads the body (`rust/crates/ost-capture/src/reader.rs:460`, `:516`, `size_buf()` at `:250-256`). The 64-byte input declares a block of 16 121 876 bytes (15.4 MiB), so it costs an allocation of that size before the reader finds the file short, and the fuzz checker reads every input twice. The cost is bounded by the limit and paid once per block that the file declares, so it is not a defect of the design; growing the buffer with the bytes that really arrive would remove it (done in OST-114, see "M4" below). **[observed]** by reading the code and by the measurements above.

A future finding is minimised with `cargo fuzz tmin`, its input goes to `rust/crates/ost-capture/tests/fuzz-regressions/<id>.bin`, and a test of `tests/fuzz_regressions.rs` checks that it gives an error, not a panic.

## OST-114: the writer (M3) and the reader's buffer (M4)

### M3: `write_roundtrip`

Target `rust/fuzz/fuzz_targets/write_roundtrip.rs`, checker `check_write()` in `rust/fuzz/src/lib.rs`. The input gives a format (PCAP or PCAPNG), a snaplen (none, 60, 1514, 65 535, 100 000 or 262 144) and up to 16 packets (seconds around the limits of PCAP and PCAPNG, negative or huge; nanoseconds valid or not; `original_len`; a length up to 327 675 bytes, so above the 262 144 limit too). The packets are written to memory with `CaptureWriter::new(&mut Vec<u8>)` and read back with `CaptureReader::from_bytes`. Checked: what the writer accepts agrees with a model of the rules written in the checker (not taken from the writer), the reader returns the same data, `caplen`, `origlen`, seconds and nanoseconds, one interface with link type 1 and the declared snaplen, what is refused is `InvalidExportPacket` and sticks (the next packet and `finish()` give the same error), the bytes written before a refusal still read as a capture, and nothing panics. Workflow: `.github/workflows/fuzz.yml` runs it 10 minutes a day with the other two targets (`timeout-minutes` 60).

Local run, WSL (Ubuntu 24.04), `cargo +nightly-2026-12-09 fuzz build write_roundtrip --fuzz-dir rust/fuzz`, then the binary with `-max_total_time=3600 -max_len=1048576 -rss_limit_mb=2048 -timeout=30`, empty start corpus, on the work tree of `/mnt/d`: started 2026-12-16 23:47:42 UTC, ended 2026-12-17 00:47:43 UTC. **Result [observed] in the log of the run: `Done 198660 runs in 3601 second(s)`, last status line `#198660 DONE cov: 624 ft: 1896 corp: 225/18Kb lim: 1120 exec/s: 55 rss: 465Mb`, exit code 0, no crash, no timeout, no out-of-memory, nothing in the artifacts folder.** The rate was low (55 to 560 executions per second, falling as the corpus grew) because each input writes up to 2 MiB and reads it back under AddressSanitizer; coverage did not move from `cov: 624` in the second half of the run. The run used the writer as it was before the review fixes of OST-114 (the options are now validated before the file is created); the target was built again afterwards and compiles.

### M4: the reader no longer reserves the declared size of a block

Before: `size_buf()` reserved and zero-filled the whole declared length of a PCAPNG block (up to 16 MiB) before reading it. Now `fill_buf()` (`rust/crates/ost-capture/src/reader.rs`) grows the buffer by `BLOCK_READ_STEP` (1 MiB at most, to the next multiple of it) as bytes arrive, with `try_reserve` at each step; errors, messages and results are the same (`Truncated packet data (36 of 16121876 bytes)` for the input below). Test `short_file_with_huge_declared_block_allocates_little`: `buf.capacity()` stays at 1 MiB at most (it was 16 121 868 bytes).

Measure: the 64-byte input of this report (a section header block, then a block that declares 16 121 876 bytes with 28 bytes of data), built by a script, run once by the fuzz binary of `read_capture` (AddressSanitizer, it reads the input twice): **before** (base `0782460`) `Executed m4-64.bin in 351 ms`; **after** `Executed m4-64.bin in 28 ms`. 100 runs of the binary in a loop (process start included): 44.4 to 45.7 s before, three times. **[observed]** in WSL, same machine, same run.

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
