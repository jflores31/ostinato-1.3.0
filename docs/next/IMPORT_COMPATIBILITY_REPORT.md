# Import compatibility report: the previous PCAP importer and the Rust importer

Status: Phase 2 (OST-107), measured on commit `9c6ab43` plus the OST-107 tools (`tests/captureimporttool.cpp`, `rust/crates/ost-capture/examples/scan.rs`, `make_corpus.py --large`), 2026-12-10.

Since OST-112 (Phase 2b) the Rust importer is the default and the importer of 1.3.0 is called "the previous importer" (option `UseLegacyImporter`). The measurements below were made in OST-107, when the Rust importer was a Preview; there "the current importer" and "legacy" mean the importer of 1.3.0. The gates of OST-112 are in "Phase 2b gates" at the end.

Evidence tags: **[observed]** checked in this repository with a `path:line` or measured with the command that is written next to the data; **[documented]** from the plan; **[not verified]**. Every `path:line` is **[observed]** unless it is tagged otherwise.

## Summary

- On the 44 captures of the corpus, with `tshark` and `gzip` available (Windows), the two importers give the same result on **35** and a different one on **9**; all 9 are listed, with their reason, in `tests/corpus/expected-differences.txt`. In 7 of the 9 the Rust result is the one that agrees with the truth of the capture (its `.expect`), or fails where the current importer silently keeps a partial result; in the other 2 (E1, and E4 with a used interface) both fail and only the text differs. See "Results".
- Speed, on Windows, Release: the Rust importer takes **0.46 times** the time of the current one with a 1 GB capture (median 2493 ms against 5430 ms) and about the same memory (+1 %). The acceptance criterion of the plan (Rust median <= current median with 1 GB) is **met**.
- Memory of the reader: scanning a 4.4 GB capture (2 875 817 packets, more than 4 GiB) in batches took a peak of **4040 KiB** of resident memory, against a limit of 65 536 KiB. The memory of an *import* is a different matter: both importers build one stream per packet, about 1.4 GB for 1 GB of capture.
- Recommendation: the Rust importer can become the preferred one for the non-PDML path in Phase 2b, under the conditions at the end of this document.

## Method

1. **The references.** `tests/corpus/legacy/<capture>.txt` is what the importer of 1.3.0 (`PcapFileFormat::open()` with `ViaPdml` and `DoDiff` off and `UseLegacyImporter` on) makes of each capture, and `tests/corpus/rust/<capture>.txt` what the Rust importer makes (the default importer, with `ViaPdml` and `DoDiff` off). Both are written by `dumpImport()` (`tests/corpusdump.h`): result, category of the error, and one line per stream with its frame length, packet count, rate and a hash of the bytes. `tst_capturecorpus` checks each importer against its own reference (`tests/tst_capturecorpus.cpp:203`, `:239`). `referencesAgree` compares the two references capture by capture and requires every difference to be listed, with a category, in `tests/corpus/expected-differences.txt` (and every listed capture to differ): `tests/tst_capturecorpus.cpp:321`. The format of the file and the categories E1 to E7 are in `tests/corpus/README.md`. **[observed]**
2. **The comparison tool.** `captureimporttool compare <file>...` runs both importers on each file and prints one line, `<name> legacy=ok|fail(<category>) rust=ok|fail(<category>) streams=<legacy>/<rust> differing=<n>`; `differing` comes from `compareStreamLists()` (`common/capture/streamlistdiff.h`) and is `-` unless both succeed. `<category>` is `errorKind()` of `tests/corpusdump.h`, the same for both, so lines are comparable (`tests/captureimporttool.cpp:99-118`). **[observed]**
3. **The benchmark.** `captureimporttool bench --importer legacy|rust <file>` times only `PcapFileFormat::open()` with a `QElapsedTimer` and reports the peak working set of the process (`PeakWorkingSetSize`, Windows) or `ru_maxrss` (Linux) (`tests/captureimporttool.cpp:77-132`). The files are made by `make_corpus.py --large`: little-endian microsecond PCAP, Ethernet, packets of 1514 bytes, so one packet is one stream. **[observed]**
4. **The reader alone.** `rust/crates/ost-capture/examples/scan.rs` reads a whole file in batches of 1024 packets or 4 MiB and prints `packets=<n> bytes=<sum of captured_len> end=...` (it builds no streams), measured with `/usr/bin/time -v` on the release binary, not through `cargo run`. **[observed]**

The corpus is synthetic and small (`tests/corpus/README.md`); it covers the rules of the formats, not the variety of real captures. No capture of the user was used.

## Results

### The 44 captures

`captureimporttool compare tests/corpus/*.pcap tests/corpus/*.pcapng tests/corpus/*.gz` on Windows (tshark 5.0.0 and GNU gzip from Git for Windows, the tools of the references), `msvc-release`, **[observed]**. The category is the one of `expected-differences.txt`; "same" means that the two importers give the same result (`differing=0`, or the same category of failure on both).

| Capture | Previous importer | Rust | Category |
|---|---|---|---|
| `bad-crc.pcap.gz` | ok (3 streams) | fail(corrupt-compressed) | E5 |
| `multi-member.pcap.gz` | ok (6 streams) | ok (6 streams) | same |
| `pcap-1-byte.pcap` | fail(magic) | fail(magic) | same |
| `pcap-2-bytes.pcap` | fail(too-short) | fail(too-short) | same |
| `pcap-be-nsec.pcap` | ok (3 streams) | ok (3 streams) | same |
| `pcap-be-usec.pcap` | ok (3 streams) | ok (3 streams) | same |
| `pcap-caplen-lt-origlen.pcap` | ok (3 streams) | ok (3 streams) | same |
| `pcap-decreasing-ts.pcap` | ok (3 streams) | ok (3 streams) | same |
| `pcap-empty.pcap` | ok (0 streams) | ok (0 streams) | same |
| `pcap-equal-ts.pcap` | ok (3 streams) | ok (3 streams) | same |
| `pcap-fcs-flag.pcap` | fail(link-type) | fail(link-type) | same |
| `pcap-incl-above-snaplen.pcap` | fail(above-snaplen) | fail(above-snaplen) | same |
| `pcap-le-nsec.pcap` | ok (3 streams) | ok (3 streams) | same |
| `pcap-le-usec.pcap` | ok (3 streams) | ok (3 streams) | same |
| `pcap-le-usec.pcap.gz` | ok (3 streams) | ok (3 streams) | same |
| `pcap-linktype-105.pcap` | fail(link-type) | fail(link-type) | same |
| `pcap-max-packet.pcap` | ok (1 streams) | ok (1 streams) | same |
| `pcap-over-max.pcap` | fail(too-large) | fail(too-large) | same |
| `pcap-snaplen-huge.pcap` | ok (3 streams) | ok (3 streams) | same |
| `pcap-snaplen-zero.pcap` | ok (3 streams) | ok (3 streams) | same |
| `pcap-trailing-bytes.pcap` | fail(packet-header) | fail(packet-header) | same |
| `pcap-trunc-file-header.pcap` | fail(too-short) | fail(too-short) | same |
| `pcap-trunc-packet-data.pcap` | fail(packet-data) | fail(packet-data) | same |
| `pcap-trunc-packet-header.pcap` | fail(packet-header) | fail(packet-header) | same |
| `pcap-version-2-3.pcap` | fail(version) | fail(version) | same |
| `pcap-zero-length-packet.pcap` | ok (3 streams) | ok (3 streams) | same |
| `pcapng-bad-block-length.pcapng` | ok (1 streams) | fail(other) | E2 |
| `pcapng-be-single.pcapng` | ok (3 streams) | ok (3 streams) | same |
| `pcapng-fcslen.pcapng` | ok (2 streams) | ok (2 streams) | same |
| `pcapng-le-single.pcapng` | ok (3 streams) | ok (3 streams) | same |
| `pcapng-le-single.pcapng.gz` | ok (3 streams) | ok (3 streams) | same |
| `pcapng-linktype-105-unused.pcapng` | fail(too-short) | ok (3 streams) | E4 |
| `pcapng-linktype-105-used.pcapng` | fail(too-short) | fail(link-type) | E4 |
| `pcapng-multi-interface.pcapng` | ok (4 streams) | ok (4 streams) | same |
| `pcapng-multi-section.pcapng` | ok (4 streams) | ok (4 streams) | same |
| `pcapng-not-a-capture.pcapng` | fail(too-short) | fail(not-capture) | E1 |
| `pcapng-odd-lengths.pcapng` | ok (2 streams) | ok (2 streams) | same |
| `pcapng-spb.pcapng` | ok (2 streams) | ok (2 streams) | same |
| `pcapng-trunc-block.pcapng` | ok (1 streams) | fail(packet-data) | E2 |
| `pcapng-tsoffset.pcapng` | ok (2 streams) | ok (2 streams) | same |
| `pcapng-tsresol-binary.pcapng` | ok (2 streams) | ok (2 streams) | same |
| `pcapng-unknown-blocks.pcapng` | ok (1 streams) | ok (2 streams) | E2 |
| `pcapng-unknown-interface.pcapng` | ok (1 streams) | fail(other) | E2 |
| `trunc.pcap.gz` | ok (3 streams) | fail(corrupt-compressed) | E5 |

Totals: 24 captures where both succeed with `differing=0`, 11 where both fail in the same category, and 9 that differ: E1 once, E2 four times, E4 twice and E5 twice. Nothing in the corpus needs E3 (a Simple Packet Block without a time stamp: `pcapng-spb.pcapng` gives `differing=0`: both references have `pps=none` for it, `tests/corpus/legacy/pcapng-spb.pcapng.txt` and `tests/corpus/rust/pcapng-spb.pcapng.txt`) or E6 (only the text of an error differs).

What each category means, checked against the `.expect` of each capture (`tests/corpus/expected-differences.txt`):

| Category | Captures | The previous importer | The Rust importer | Which one agrees with the truth |
|---|---|---|---|---|
| E1 | `pcapng-not-a-capture.pcapng` | tries tshark on a file with an unknown magic and ends with "is too short" | "is not a valid PCAP or PCAPNG file" | both fail; only the text and category change |
| E2 | `pcapng-bad-block-length.pcapng`, `pcapng-trunc-block.pcapng`, `pcapng-unknown-interface.pcapng` | tshark tolerates the damaged block: 1 stream, the rest of the file is lost without a message | fails with the position of the error | Rust: the file is damaged (`.expect` ends with an error) |
| E2 | `pcapng-unknown-blocks.pcapng` | reads 1 stream of 2: blocks of unknown type between the packets make tshark stop early | skips the unknown blocks and reads the 2 packets | Rust: the `.expect` has 2 packets and a clean end |
| E4 | `pcapng-linktype-105-unused.pcapng` | fails ("is too short"), because tshark does not convert a file with a non-Ethernet interface | 3 streams: an interface no packet uses does no harm | Rust (`.expect`: 3 packets, all on the Ethernet interface) |
| E4 | `pcapng-linktype-105-used.pcapng` | fails ("is too short") | fails naming the link type | both fail; the Rust text says why |
| E7 | `pcapng-fcslen.pcapng` | tshark keeps the 64 and 74 bytes and the import adds the FCS again: `frame_len` 68 and 78 | OST-112: the content leaves the 4 declared FCS bytes out and `frame_len` is 64 and 74 (the table above was made before OST-112 and lists this capture as the same) | Rust: the `.expect` has `fcs=4` and `caplen` 64 and 74 |
| E5 | `bad-crc.pcap.gz`, `trunc.pcap.gz` | `gzip -d` leaves the data it could decompress, its exit code is not looked at: 3 streams from a corrupt file | fails with "Corrupt gzip data" | Rust (`.expect`: `CorruptCompressed`) |

### The same, on Linux (WSL)

The WSL machine has `gzip` but **no `tshark`**, so the current importer cannot read any PCAPNG there. `captureimporttool compare` on the same files, `linux-release`, **[observed]**:

- 14 captures with `differing=0` (PCAP and gzip PCAP);
- 11 PCAP captures where both fail in the same category;
- 2 captures of category E5 (`bad-crc.pcap.gz`, `trunc.pcap.gz`), as on Windows;
- 17 PCAPNG captures (16 `.pcapng` and one `.pcapng.gz`) with `legacy=fail(tool-missing)`: Rust reads the 12 that are valid and fails on the 5 that the `.expect` says are damaged or use a non-Ethernet interface, with the same results as on Windows.

That is the practical gain of the Rust importer on Linux: PCAPNG without tshark.

The full output of both runs follows (the first column is the file).

Windows:

```
bad-crc.pcap.gz legacy=ok rust=fail(corrupt-compressed) streams=3/- differing=-
multi-member.pcap.gz legacy=ok rust=ok streams=6/6 differing=0
pcap-1-byte.pcap legacy=fail(magic) rust=fail(magic) streams=-/- differing=-
pcap-2-bytes.pcap legacy=fail(too-short) rust=fail(too-short) streams=-/- differing=-
pcap-be-nsec.pcap legacy=ok rust=ok streams=3/3 differing=0
pcap-be-usec.pcap legacy=ok rust=ok streams=3/3 differing=0
pcap-caplen-lt-origlen.pcap legacy=ok rust=ok streams=3/3 differing=0
pcap-decreasing-ts.pcap legacy=ok rust=ok streams=3/3 differing=0
pcap-empty.pcap legacy=ok rust=ok streams=0/0 differing=0
pcap-equal-ts.pcap legacy=ok rust=ok streams=3/3 differing=0
pcap-fcs-flag.pcap legacy=fail(link-type) rust=fail(link-type) streams=-/- differing=-
pcap-incl-above-snaplen.pcap legacy=fail(above-snaplen) rust=fail(above-snaplen) streams=-/- differing=-
pcap-le-nsec.pcap legacy=ok rust=ok streams=3/3 differing=0
pcap-le-usec.pcap legacy=ok rust=ok streams=3/3 differing=0
pcap-le-usec.pcap.gz legacy=ok rust=ok streams=3/3 differing=0
pcap-linktype-105.pcap legacy=fail(link-type) rust=fail(link-type) streams=-/- differing=-
pcap-max-packet.pcap legacy=ok rust=ok streams=1/1 differing=0
pcapng-bad-block-length.pcapng legacy=ok rust=fail(other) streams=1/- differing=-
pcapng-be-single.pcapng legacy=ok rust=ok streams=3/3 differing=0
pcapng-fcslen.pcapng legacy=ok rust=ok streams=2/2 differing=0
pcapng-le-single.pcapng legacy=ok rust=ok streams=3/3 differing=0
pcapng-le-single.pcapng.gz legacy=ok rust=ok streams=3/3 differing=0
pcapng-linktype-105-unused.pcapng legacy=fail(too-short) rust=ok streams=-/3 differing=-
pcapng-linktype-105-used.pcapng legacy=fail(too-short) rust=fail(link-type) streams=-/- differing=-
pcapng-multi-interface.pcapng legacy=ok rust=ok streams=4/4 differing=0
pcapng-multi-section.pcapng legacy=ok rust=ok streams=4/4 differing=0
pcapng-not-a-capture.pcapng legacy=fail(too-short) rust=fail(not-capture) streams=-/- differing=-
pcapng-odd-lengths.pcapng legacy=ok rust=ok streams=2/2 differing=0
pcapng-spb.pcapng legacy=ok rust=ok streams=2/2 differing=0
pcapng-trunc-block.pcapng legacy=ok rust=fail(packet-data) streams=1/- differing=-
pcapng-tsoffset.pcapng legacy=ok rust=ok streams=2/2 differing=0
pcapng-tsresol-binary.pcapng legacy=ok rust=ok streams=2/2 differing=0
pcapng-unknown-blocks.pcapng legacy=ok rust=ok streams=1/2 differing=2
pcapng-unknown-interface.pcapng legacy=ok rust=fail(other) streams=1/- differing=-
pcap-over-max.pcap legacy=fail(too-large) rust=fail(too-large) streams=-/- differing=-
pcap-snaplen-huge.pcap legacy=ok rust=ok streams=3/3 differing=0
pcap-snaplen-zero.pcap legacy=ok rust=ok streams=3/3 differing=0
pcap-trailing-bytes.pcap legacy=fail(packet-header) rust=fail(packet-header) streams=-/- differing=-
pcap-trunc-file-header.pcap legacy=fail(too-short) rust=fail(too-short) streams=-/- differing=-
pcap-trunc-packet-data.pcap legacy=fail(packet-data) rust=fail(packet-data) streams=-/- differing=-
pcap-trunc-packet-header.pcap legacy=fail(packet-header) rust=fail(packet-header) streams=-/- differing=-
pcap-version-2-3.pcap legacy=fail(version) rust=fail(version) streams=-/- differing=-
pcap-zero-length-packet.pcap legacy=ok rust=ok streams=3/3 differing=0
trunc.pcap.gz legacy=ok rust=fail(corrupt-compressed) streams=3/- differing=-
```

WSL (the debug lines the application prints to stderr are not part of it):

```
bad-crc.pcap.gz legacy=ok rust=fail(corrupt-compressed) streams=3/- differing=-
multi-member.pcap.gz legacy=ok rust=ok streams=6/6 differing=0
pcap-1-byte.pcap legacy=fail(magic) rust=fail(magic) streams=-/- differing=-
pcap-2-bytes.pcap legacy=fail(too-short) rust=fail(too-short) streams=-/- differing=-
pcap-be-nsec.pcap legacy=ok rust=ok streams=3/3 differing=0
pcap-be-usec.pcap legacy=ok rust=ok streams=3/3 differing=0
pcap-caplen-lt-origlen.pcap legacy=ok rust=ok streams=3/3 differing=0
pcap-decreasing-ts.pcap legacy=ok rust=ok streams=3/3 differing=0
pcap-empty.pcap legacy=ok rust=ok streams=0/0 differing=0
pcap-equal-ts.pcap legacy=ok rust=ok streams=3/3 differing=0
pcap-fcs-flag.pcap legacy=fail(link-type) rust=fail(link-type) streams=-/- differing=-
pcap-incl-above-snaplen.pcap legacy=fail(above-snaplen) rust=fail(above-snaplen) streams=-/- differing=-
pcap-le-nsec.pcap legacy=ok rust=ok streams=3/3 differing=0
pcap-le-usec.pcap legacy=ok rust=ok streams=3/3 differing=0
pcap-le-usec.pcap.gz legacy=ok rust=ok streams=3/3 differing=0
pcap-linktype-105.pcap legacy=fail(link-type) rust=fail(link-type) streams=-/- differing=-
pcap-max-packet.pcap legacy=ok rust=ok streams=1/1 differing=0
pcap-over-max.pcap legacy=fail(too-large) rust=fail(too-large) streams=-/- differing=-
pcap-snaplen-huge.pcap legacy=ok rust=ok streams=3/3 differing=0
pcap-snaplen-zero.pcap legacy=ok rust=ok streams=3/3 differing=0
pcap-trailing-bytes.pcap legacy=fail(packet-header) rust=fail(packet-header) streams=-/- differing=-
pcap-trunc-file-header.pcap legacy=fail(too-short) rust=fail(too-short) streams=-/- differing=-
pcap-trunc-packet-data.pcap legacy=fail(packet-data) rust=fail(packet-data) streams=-/- differing=-
pcap-trunc-packet-header.pcap legacy=fail(packet-header) rust=fail(packet-header) streams=-/- differing=-
pcap-version-2-3.pcap legacy=fail(version) rust=fail(version) streams=-/- differing=-
pcap-zero-length-packet.pcap legacy=ok rust=ok streams=3/3 differing=0
pcapng-bad-block-length.pcapng legacy=fail(tool-missing) rust=fail(other) streams=-/- differing=-
pcapng-be-single.pcapng legacy=fail(tool-missing) rust=ok streams=-/3 differing=-
pcapng-fcslen.pcapng legacy=fail(tool-missing) rust=ok streams=-/2 differing=-
pcapng-le-single.pcapng legacy=fail(tool-missing) rust=ok streams=-/3 differing=-
pcapng-le-single.pcapng.gz legacy=fail(tool-missing) rust=ok streams=-/3 differing=-
pcapng-linktype-105-unused.pcapng legacy=fail(tool-missing) rust=ok streams=-/3 differing=-
pcapng-linktype-105-used.pcapng legacy=fail(tool-missing) rust=fail(link-type) streams=-/- differing=-
pcapng-multi-interface.pcapng legacy=fail(tool-missing) rust=ok streams=-/4 differing=-
pcapng-multi-section.pcapng legacy=fail(tool-missing) rust=ok streams=-/4 differing=-
pcapng-not-a-capture.pcapng legacy=fail(tool-missing) rust=fail(not-capture) streams=-/- differing=-
pcapng-odd-lengths.pcapng legacy=fail(tool-missing) rust=ok streams=-/2 differing=-
pcapng-spb.pcapng legacy=fail(tool-missing) rust=ok streams=-/2 differing=-
pcapng-trunc-block.pcapng legacy=fail(tool-missing) rust=fail(packet-data) streams=-/- differing=-
pcapng-tsoffset.pcapng legacy=fail(tool-missing) rust=ok streams=-/2 differing=-
pcapng-tsresol-binary.pcapng legacy=fail(tool-missing) rust=ok streams=-/2 differing=-
pcapng-unknown-blocks.pcapng legacy=fail(tool-missing) rust=ok streams=-/2 differing=-
pcapng-unknown-interface.pcapng legacy=fail(tool-missing) rust=fail(other) streams=-/- differing=-
trunc.pcap.gz legacy=ok rust=fail(corrupt-compressed) streams=3/- differing=-
```

## Performance (Windows)

- **Machine:** Intel Core i5-10400 (2.90 GHz, 6 cores, 12 threads), 39.9 GB of RAM, Windows 11. **Disk:** the capture files are on a hard disk (`D:`, a 1 TB Seagate ST1000DM010 behind a RAID controller). With 40 GB of RAM the files end up in the file cache, so the discarded warm-up run is the one that pays for the disk; the three that count are mostly CPU and memory.
- **Build:** the `msvc-release` preset (Release, MSVC 14.51), Rust 1.100.1 built with `--release` through Corrosion, protobuf 3.21.12 (`vcpkg_installed`), commit `9c6ab43` plus the OST-107 tools. Nothing else was running; the OST-104 fuzzing in WSL had ended (`pgrep -fa "fuzz run"` showed only itself).
- **Procedure:** for each size and importer, one run that is discarded (warm-up) and three that count, one process per run, importer after importer (not alternated). Script: `captureimporttool.exe bench --importer legacy|rust out/corpus-large/<size>.pcap`. The files: `10m.pcap` (`packets=6536 bytes=10000104`), `100m.pcap` (`packets=65360 bytes=100000824`) and `1g.pcap` (`packets=653595 bytes=1000000374`), made with `make_corpus.py --large <file> --bytes <N>`.

Raw data (`out/bench-windows.txt`):

```
10m warmup importer=legacy ok=1 streams=6536 elapsed_ms=68 peak_rss_kib=31428
10m run1 importer=legacy ok=1 streams=6536 elapsed_ms=63 peak_rss_kib=31376
10m run2 importer=legacy ok=1 streams=6536 elapsed_ms=59 peak_rss_kib=31416
10m run3 importer=legacy ok=1 streams=6536 elapsed_ms=58 peak_rss_kib=31332
10m warmup importer=rust ok=1 streams=6536 elapsed_ms=24 peak_rss_kib=32328
10m run1 importer=rust ok=1 streams=6536 elapsed_ms=24 peak_rss_kib=32040
10m run2 importer=rust ok=1 streams=6536 elapsed_ms=23 peak_rss_kib=32356
10m run3 importer=rust ok=1 streams=6536 elapsed_ms=23 peak_rss_kib=32172
100m warmup importer=legacy ok=1 streams=65360 elapsed_ms=558 peak_rss_kib=155992
100m run1 importer=legacy ok=1 streams=65360 elapsed_ms=552 peak_rss_kib=155956
100m run2 importer=legacy ok=1 streams=65360 elapsed_ms=562 peak_rss_kib=155908
100m run3 importer=legacy ok=1 streams=65360 elapsed_ms=542 peak_rss_kib=156012
100m warmup importer=rust ok=1 streams=65360 elapsed_ms=234 peak_rss_kib=159716
100m run1 importer=rust ok=1 streams=65360 elapsed_ms=225 peak_rss_kib=159532
100m run2 importer=rust ok=1 streams=65360 elapsed_ms=385 peak_rss_kib=159680
100m run3 importer=rust ok=1 streams=65360 elapsed_ms=271 peak_rss_kib=159768
1g warmup importer=legacy ok=1 streams=653595 elapsed_ms=5648 peak_rss_kib=1402648
1g run1 importer=legacy ok=1 streams=653595 elapsed_ms=4882 peak_rss_kib=1402668
1g run2 importer=legacy ok=1 streams=653595 elapsed_ms=5430 peak_rss_kib=1402668
1g run3 importer=legacy ok=1 streams=653595 elapsed_ms=7658 peak_rss_kib=1402568
1g warmup importer=rust ok=1 streams=653595 elapsed_ms=2975 peak_rss_kib=1417404
1g run1 importer=rust ok=1 streams=653595 elapsed_ms=2358 peak_rss_kib=1417380
1g run2 importer=rust ok=1 streams=653595 elapsed_ms=2493 peak_rss_kib=1417220
1g run3 importer=rust ok=1 streams=653595 elapsed_ms=2494 peak_rss_kib=1417764
```

Medians of the three counted runs:

| Capture | Time, current (ms) | Time, Rust (ms) | Rust / current | Peak memory, current (KiB) | Peak memory, Rust (KiB) | Rust / current |
|---|---|---|---|---|---|---|
| `10m.pcap` (10 000 000 bytes, 6536 packets) | 59 | 23 | 0.39 | 31376 | 32172 | 1.025 |
| `100m.pcap` (100 000 000 bytes, 65360 packets) | 552 | 271 | 0.49 | 155956 | 159680 | 1.024 |
| `1g.pcap` (1 000 000 000 bytes, 653595 packets) | 5430 | 2493 | 0.46 | 1402668 | 1417380 | 1.010 |

- **Acceptance of the plan: met.** With `1g.pcap` the median of the Rust importer (2493 ms) is below the one of the current importer (5430 ms). The ranges do not overlap (Rust 2358-2494 ms, current 4882-7658 ms).
- Both importers keep about 2.1 KiB of memory per packet (1.4 GB for 653 595 packets): each packet is a `Stream` with a `HexDump` protocol in a protobuf list that stays in memory (`common/capture/captureimport.cpp:169-186`, `common/pcapfileformat.cpp:784-785`). The Rust importer uses 1 % more because of the batch it holds besides the streams. The memory gain of the reader (next section) does not reach the import.
- Noise: the current importer varies by 50 % between runs with 1 GB (4882 to 7658 ms); one run of Rust with 100 MB took 385 ms against 225-271 ms. Three runs and a median is what the plan asked for; this is not a statistical study, and the numbers are of this machine only. **[not verified]** on other machines and on Linux (the benchmark was not run in WSL: the current importer needs tshark there for PCAPNG, and the files on `/mnt/d` would measure the Windows file system through WSL).

## Memory of the reader with a capture of 4.4 GB

A PCAP of 4 400 000 034 bytes (`make_corpus.py --large ~/ost-large/4g.pcap --bytes 4400000000`, `packets=2875817`) on the ext4 file system of WSL (not on `/mnt/d`), larger than 4 GiB so that the offsets pass 32 bits. The reader was built with `cargo build --release --example scan --manifest-path rust/Cargo.toml --locked` (`CARGO_TARGET_DIR=out/cargo/linux`) and run directly:

```
$ /usr/bin/time -v out/cargo/linux/release/examples/scan ~/ost-large/4g.pcap
packets=2875817 bytes=4353986938 end=eof
Elapsed (wall clock) time (h:mm:ss or m:ss): 0:08.05
User time (seconds): 1.26
System time (seconds): 5.59
Maximum resident set size (kbytes): 4040
Exit status: 0
```

- `end=eof`, the number of packets is the one the generator printed, and `bytes` is 2 875 817 x 1514.
- **Acceptance (CAP-005): met.** The peak resident size is 4040 KiB, against a limit of 65 536 KiB. It is the 4 MiB batch limit and the buffers (`rust/crates/ost-capture/src/reader.rs:150-152`, `common/capture/captureimport.h:30-31`), not the size of the file.
- The file was deleted afterwards (`~/ost-large`); `out/corpus-large/` stays in the build folder, which git ignores.

## Fuzzing

The reader is fuzzed with two cargo-fuzz targets; the runs, the findings and what each target checks are in [FUZZING_REPORT.md](FUZZING_REPORT.md). Their numbers are not repeated here.

## Recommendation for Phase 2b (decided in OST-112)

**The Rust importer became the preferred importer in OST-112** (both with and without Intelligent Import). The reasons, from the data above: it gives the same result as the current importer on every capture where the current one is right; where they differ, the current one loses data without saying so (E2, E5) or refuses a valid file (E4) and the Rust one agrees with the truth of the capture; it needs no external tool (the current importer needs `tshark` for every PCAPNG and `gzip` for every `.gz`); it is 2.2 times faster with 1 GB; and its reader holds 4 MiB however large the file is.

Conditions, and how OST-112 met them:

1. **The PDML path (OST-111, OST-112: done).** OST-111 gave the PDML reader a `PacketSource`, and with OST-112 `openPdmlWithRust()` (`common/pcapfileformat.cpp:428`) is the default: tshark dissects and the Rust reader gives the bytes. What follows was the state when the report was written. **The PDML path stayed with the old reader.** "Intelligent Import (via PDML)" is on by default (`common/pcapfileformat.cpp:103`) and the Rust path only runs with it off (`common/pcapfileformat.cpp:162-164`). The PDML path still reads packets with `readPacket` and ignores its result (`common/pdmlreader.cpp:237`, F-04 in [FINDINGS-1.3.0.md](FINDINGS-1.3.0.md)). Making Rust "preferred" means deciding what the default of that option is, or moving the PDML path onto the reader too.
2. **Accept the changes of behaviour that the nine differences show:** a damaged or cut PCAPNG and a corrupt gzip become errors where they used to import a partial result; a PCAPNG with an unused non-Ethernet interface imports; the text of some errors changes (the Rust importer keeps the old text for the errors it shares, `common/capture/captureimport.cpp:42-65`, and adds new ones: [CAPTURE_FORMAT_SUPPORT.md](CAPTURE_FORMAT_SUPPORT.md)). A script that parses the old error texts would notice.
3. **Keep "Compare with the previous importer"** (`common/pcapfileformat.cpp:142-177`) for at least one release after the change of default, so that a user who sees something different can say what. Done: it stays for the direct path (OST-112); the previous importer goes in OST-115.
4. **No open findings of the fuzzing.** Met when this report was written: the long run (24 CPU-hours) ended with no crash and no out-of-memory, and its five timeouts do not reproduce ([FUZZING_REPORT.md](FUZZING_REPORT.md)). A finding of the daily `fuzz.yml` run before the change would reopen this condition.
5. **Memory of an import** is not solved by the reader: one stream per packet costs about 2.1 KiB, so a 4.4 GB capture would need about 6 GB in the GUI. A limit on the packets imported, or a different representation, is a design decision for the phase.
6. **Measurements to repeat before the change:** on Linux, and with real captures (none was used here). The frame length policy (`+ 4`, F-06) is the same in both importers and is not decided by this report.
7. **File names with an unpaired UTF-16 surrogate** reach the reader without that character ([FFI_CONTRACT.md](FFI_CONTRACT.md), "Paths"); a check in the adapter is cheap and should go in before Rust is the default. Done in OST-112 (`common/capture/rustcapturereader.cpp:173-178`, test `unpairedSurrogatePathFails`).

## Phase 2b gates (OST-112)

Measured by the orchestrator before the change of default, on commit `1496eaf` (OST-111 on top of the Phase 2 merge).

### Condition 6: performance on Linux

`captureimporttool bench` with a 1 GB PCAP (`packets=653595 bytes=1000000374`, `make_corpus.py --large`) on the ext4 file system of WSL (`linux-release`), Intel Core i5-10400 (12 threads), kernel 6.6.114.1-microsoft-standard-WSL2, in two rounds. The benchmark times `PcapFileFormat::open()` only, with `ViaPdml` and `DoDiff` off.

**Round a** (`out/bench-linux-ost112.txt`): one discarded warm-up and three runs per importer, one importer after the other, with another load on the machine:

```
commit
cpu Intel(R) Core(TM) i5-10400 CPU @ 2.90GHz nproc=12
kernel 6.6.114.1-microsoft-standard-WSL2
file packets=653595 bytes=1000000374
1g warmup importer=legacy ok=1 streams=653595 elapsed_ms=2468 peak_rss_kib=1401160
1g run1 importer=legacy ok=1 streams=653595 elapsed_ms=2408 peak_rss_kib=1401208
1g run2 importer=legacy ok=1 streams=653595 elapsed_ms=1938 peak_rss_kib=1401284
1g run3 importer=legacy ok=1 streams=653595 elapsed_ms=2450 peak_rss_kib=1401288
1g warmup importer=rust ok=1 streams=653595 elapsed_ms=997 peak_rss_kib=1389996
1g run1 importer=rust ok=1 streams=653595 elapsed_ms=1532 peak_rss_kib=1389868
1g run2 importer=rust ok=1 streams=653595 elapsed_ms=2927 peak_rss_kib=1389944
1g run3 importer=rust ok=1 streams=653595 elapsed_ms=3663 peak_rss_kib=1389984
```

Medians of the three runs: previous importer 2408 ms, Rust 2927 ms (ratio 1.22). **Anomaly:** the Rust times rise run after run (997, 1532, 2927, 3663 ms) while the previous importer stays at 1938-2468 ms and the memory is the same in every run. The machine had another load at the time, so this round is not used for the decision; it is kept because it shows how noisy the machine is.

**Round b** (`out/bench-linux-ost112-b.txt`): one warm-up of each, then five alternated pairs (previous importer, then Rust), with the free memory of the VM constant (about 18 GB):

```
commit 1496eaf
cpu Intel(R) Core(TM) i5-10400 CPU @ 2.90GHz nproc=12
kernel 6.6.114.1-microsoft-standard-WSL2
file packets=653595 bytes=1000000374
mem free_mib=18119 avail_mib=19333
1g warmup importer=legacy ok=1 streams=653595 elapsed_ms=2815 peak_rss_kib=1401016
mem free_mib=18106 avail_mib=19345
1g warmup importer=rust ok=1 streams=653595 elapsed_ms=1537 peak_rss_kib=1389796
mem free_mib=18105 avail_mib=19344
1g pair1 importer=legacy ok=1 streams=653595 elapsed_ms=2621 peak_rss_kib=1401180
mem free_mib=18107 avail_mib=19346
1g pair1 importer=rust ok=1 streams=653595 elapsed_ms=1711 peak_rss_kib=1390040
mem free_mib=18107 avail_mib=19346
1g pair2 importer=legacy ok=1 streams=653595 elapsed_ms=2152 peak_rss_kib=1401236
mem free_mib=18103 avail_mib=19343
1g pair2 importer=rust ok=1 streams=653595 elapsed_ms=1009 peak_rss_kib=1390040
mem free_mib=18108 avail_mib=19347
1g pair3 importer=legacy ok=1 streams=653595 elapsed_ms=1669 peak_rss_kib=1401168
mem free_mib=18103 avail_mib=19342
1g pair3 importer=rust ok=1 streams=653595 elapsed_ms=996 peak_rss_kib=1390040
mem free_mib=18107 avail_mib=19346
1g pair4 importer=legacy ok=1 streams=653595 elapsed_ms=1628 peak_rss_kib=1401168
mem free_mib=18104 avail_mib=19343
1g pair4 importer=rust ok=1 streams=653595 elapsed_ms=956 peak_rss_kib=1389836
mem free_mib=18111 avail_mib=19350
1g pair5 importer=legacy ok=1 streams=653595 elapsed_ms=2318 peak_rss_kib=1401216
mem free_mib=18111 avail_mib=19351
1g pair5 importer=rust ok=1 streams=653595 elapsed_ms=927 peak_rss_kib=1390040
```

Medians of the five pairs: previous importer **2152 ms**, Rust **996 ms** (ratio **0.46**); Rust is faster in the five pairs. Peak memory: 1401168 KiB for the previous importer (median) against 1390040 KiB for Rust (ratio 0.99). The acceptance of the plan (Rust median <= previous median with 1 GB, on Linux) is **met** in round b.

### Real captures

None were used: no real capture was provided for this task. The corpus (44 synthetic captures) is the only evidence of compatibility, as in OST-107.

### Condition 4: daily fuzzing on `main`

Daily fuzzing on main: met. The first scheduled run of `.github/workflows/fuzz.yml` on `main`, on the merge of Phase 2 (`75fac6c`), ended with success: run 48874988017, job `fuzz` from 2026-12-11 21:02:10 to 21:22:57 UTC (both targets, 10 minutes each, no crash). Checked with `gh run list --workflow fuzz.yml` and `gh run view 48874988017`.
