# Capture corpus

44 small, synthetic capture files for testing capture readers: 23 PCAP, 16
PCAPNG and 5 gzip. They are made by `tools/capture-corpus/make_corpus.py`
(GPL-3.0-or-later, like the rest of the repository), contain no real traffic
and are the same on every machine: the generator is deterministic and writes
the gzip members itself, so the bytes do not depend on the zlib of the system.

Each capture has two companion files:

- `<capture>.expect`: the truth about the capture, written by the generator
  (format, header, interfaces, packets and how the file ends). A new reader
  is compared with these.
- `legacy/<capture>.txt`: what the current PCAP importer
  (`PcapFileFormat::open()`) makes of the capture. `tst_capturecorpus` checks
  that it still does.

And for the whole corpus:

- `rust/<capture>.txt`: what the Rust importer makes of the capture,
  in the same format as `legacy/` but without the `tools` line (it needs no
  external tool). `tst_capturecorpus` checks it too.
- `expected-differences.txt`: the captures where the two references differ,
  one line each (see "The Rust references and the expected differences").

## Regenerate and check

```
python tools/capture-corpus/make_corpus.py --out tests/corpus
python tools/capture-corpus/make_corpus.py --check tests/corpus
```

`--check` compares byte by byte with the files of the folder (the
`*.pcap`, `*.pcapng`, `*.gz` and `*.expect` of its top level; this file and
`legacy/` are ignored) and exits with 1 if one is missing, differs or is left
over. CI runs it before the build. Python 3.10 or later, standard library only.

## The `.expect` format

UTF-8 text, `\n` line ends, in this order:

```
format pcap|pcapng|unknown
gzip yes|no
header version=<major>.<minor> endian=le|be
interface <section> <id> link=<u32> snaplen=<u32> ts=<base>^<exp> offset=<i64> fcs=<i16>
packet <index> <section> <id> caplen=<u32> origlen=<u32> ts=<ticks>|none sec=<i64> ns=<u32> fnv=<16 hex>
end eof
end error <Code> <packet_index>
```

- `header` only if the PCAP file header or the first PCAPNG section header was
  read: the version and byte order of the first one.
- `interface` where the interface appears (an Interface Description Block; in
  PCAP, right after `header`, section 0, id 0). `link` is the raw value (in
  PCAP the whole `network` field). `fcs` is the FCS length in bytes, or -1 if
  not declared: in PCAP, twice the bits 29-31 of `network` when the F bit
  (`0x10000000`) is set; in PCAPNG, `if_fcslen`. `ts=<base>^<exp>` is the tick
  of the timestamps: `if_tsresol` with the top bit clear is `10^v`, with it
  set `2^(v & 0x7F)`, and `10^6` without the option.
- `packet`, only for valid packets. `index` counts from 0 in the whole file.
  `ts` is the raw tick count (PCAP: `sec*units + subsec`; PCAPNG: the 64-bit
  value); `sec = ticks / units + offset` and
  `ns = (ticks % units) * 10^9 / units`, truncated. A Simple Packet Block
  belongs to interface 0 of its section and has `ts=none sec=0 ns=0`. `fnv` is
  FNV-1a 64 of the `caplen` captured bytes.
- `end` is always the last line. The error codes are `NoMagic`,
  `TruncatedFileHeader`, `NotACapture`, `UnsupportedVersion`,
  `TruncatedPacketHeader`, `TruncatedPacketData`, `PacketTooLarge`,
  `CapturedAboveSnapLen`, `MalformedBlock`, `DecompressedLimit` and
  `CorruptCompressed`; the number is how many valid packets came before the
  error (0 for an error of the header). Fewer than 2 bytes is `NoMagic`; an
  incomplete file header, magic included, is `TruncatedFileHeader`; another
  magic is `NotACapture`; `PacketTooLarge` is checked before
  `CapturedAboveSnapLen`; in PCAPNG, fewer than 8 bytes of a block are
  `TruncatedPacketHeader` and an incomplete block `TruncatedPacketData`.
  `pcap-version-2-3.pcap` has a `header` line but no `interface`: the file is
  refused before its interface is accepted.

## The legacy references

`legacy/<capture>.txt` is made by `dumpImport()` in `tests/corpusdump.h`:

```
tools none|gzip|tshark|gzip,tshark
result ok|fail
error-kind none|open|magic|too-short|not-capture|version|link-type|packet-header|packet-data|too-large|above-snaplen|tool-missing|other
stream <id> enabled=<0|1> frame_len=<n> num_packets=<n> pps=<%.17g|none> fnv=<16 hex of the HexDump content>
```

The `stream` lines appear only with `result ok`. The references say what the
importer does today, defects included: they are not the `.expect`. Where they
differ, the references show that the importer ignores the exit code of gzip and
tshark (a corrupt gzip or a PCAPNG that tshark cannot convert completely is
imported with whatever the tool wrote), refuses non-Ethernet link types (a
PCAP with another link type, or the FCS flag in `network`) and gives up on the
whole file at the first bad packet.

The references were made on Windows with tshark 5.0.0 (Wireshark 5.0.0) and
GNU gzip 1.15 from Git for Windows. The PCAPNG ones depend on that tshark
version, since tshark converts them to PCAP first. TShark 4.2.2 from Ubuntu
24.04 gives the same results; the `linux-release` CI job installs it.

## The Rust references and the expected differences

`rust/<capture>.txt` is made by `dumpImport()` like the legacy ones, with the
default importer (`PcapFileFormat` with `ViaPdml` and `DoDiff` off; the legacy
ones add `UseLegacyImporter`). The
`error-kind` values add `corrupt-compressed`, `decompressed-limit` and
`out-of-memory`, the categories of the Rust importer's texts (see
`errorKind()` in `tests/corpusdump.h`).

`expected-differences.txt` has one line per capture whose two references
are not equal:

```
<capture> E1|E2|E3|E4|E5|E6|E7 <reason>
```

Lines that start with `#` and empty lines are ignored; the file's own header
explains the categories (E1 unknown magic, E2 PCAPNG through tshark, E3 Simple
Packet Block without a time stamp, E4 PCAPNG with several link types, E5 gzip
without looking at how it ended, E6 error text of another category, E7 the FCS
the capture declares, which the direct Rust path does not import twice). The test
`referencesAgree` compares, capture by capture, the legacy reference (without
its `tools` line) with the Rust one: if they differ the capture must be in the
file, and if they agree it must not be. `expectedDifferencesNameCaptures`
checks that every name is a capture of the corpus. The results of running both
importers are in `docs/next/IMPORT_COMPATIBILITY_REPORT.md`.

On a PC with tshark and gzip, `captureimporttool compare` (built in the build
tree) prints the same comparison for any capture files:
`captureimporttool compare tests/corpus/*.pcap`.

## Running `tst_capturecorpus`

| Capture | Tool the importer runs |
|---|---|
| `*.pcap` | none |
| `*.pcap.gz` | gzip |
| `*.pcapng` | tshark |
| `*.pcapng.gz` | gzip and tshark |

A row of the test is skipped (QSKIP) when its tool is not found. The test looks
for the tools in this order:

1. `OST_TEST_TSHARK` / `OST_TEST_GZIP`: the full path of the program;
2. `PATH`;
3. `C:/Program Files/Wireshark` (tshark) and `C:/Program Files/Git/usr/bin`
   (gzip).

`OST_CORPUS_WRITE_REFERENCES=1` writes both `legacy/<capture>.txt` (from the
current importer) and `rust/<capture>.txt` (from the Rust one) instead of
comparing, and every row passes. Do it only on purpose, and
review the diff against the `.expect` files.

## Export reference

`export/streams-3.pcap` is what `PcapFileFormat::save()` of 1.3.0 wrote for the three streams of `tst_pcapexport` (60, 61 and 1514 bytes, rates 1000, 2000 and none): `pcapOutputIsUnchanged` compares the Rust writer with it. `OST_CORPUS_WRITE_REFERENCES=1` rewrites it.

## Big captures for benchmarks

`make_corpus.py --large FILE --bytes N` writes a big classic PCAP that is not
part of the corpus (little endian, microseconds, snaplen 65535, Ethernet,
packets of 1514 bytes 1 ms apart from 0) and prints `packets=<n> bytes=<size>`.
It stops at the first packet that makes the file reach `N` bytes, and writes in
blocks, so any size fits. Keep these files out of the repository (`out/`).

## Captures

`T` is 1 700 000 000 s. `std3` is three packets of 60, 70 and 1514 bytes at
`T` + 0, 1000 and 3000 microseconds (or the same instants in nanoseconds).

| Capture | What it tests | Ends |
|---|---|---|
| `pcap-le-usec.pcap` | little endian, microseconds, std3 | eof |
| `pcap-be-usec.pcap` | big endian, microseconds, std3 | eof |
| `pcap-le-nsec.pcap` | little endian, nanoseconds, std3 | eof |
| `pcap-be-nsec.pcap` | big endian, nanoseconds, std3 | eof |
| `pcap-empty.pcap` | only the file header | eof |
| `pcap-caplen-lt-origlen.pcap` | snaplen 96, captured length below the original one | eof |
| `pcap-equal-ts.pcap` | two packets with the same timestamp | eof |
| `pcap-decreasing-ts.pcap` | timestamps that go backwards | eof |
| `pcap-zero-length-packet.pcap` | a packet of 0 bytes between two others | eof |
| `pcap-max-packet.pcap` | a packet of exactly 262144 bytes | eof |
| `pcap-over-max.pcap` | a packet of 262145 bytes, with all its data | PacketTooLarge |
| `pcap-linktype-105.pcap` | link type 105 (the reader does not judge it) | eof |
| `pcap-version-2-3.pcap` | version 2.3 | UnsupportedVersion |
| `pcap-fcs-flag.pcap` | `network` with the F bit and 2 words of FCS | eof |
| `pcap-snaplen-zero.pcap` | snaplen 0 | eof |
| `pcap-snaplen-huge.pcap` | snaplen 0xFFFFFFFF | eof |
| `pcap-incl-above-snaplen.pcap` | captured length above the snaplen | CapturedAboveSnapLen |
| `pcap-trunc-file-header.pcap` | 10 bytes of a file header | TruncatedFileHeader |
| `pcap-trunc-packet-header.pcap` | 8 bytes of a record header | TruncatedPacketHeader |
| `pcap-trunc-packet-data.pcap` | a record cut inside its data | TruncatedPacketData |
| `pcap-trailing-bytes.pcap` | a valid file and one extra byte | TruncatedPacketHeader |
| `pcap-1-byte.pcap` | one byte | NoMagic |
| `pcap-2-bytes.pcap` | two bytes, the start of a magic | TruncatedFileHeader |
| `pcapng-le-single.pcapng` | one section, little endian, std3 | eof |
| `pcapng-be-single.pcapng` | the same, big endian | eof |
| `pcapng-multi-section.pcapng` | two sections, little endian then big endian | eof |
| `pcapng-multi-interface.pcapng` | two interfaces, microseconds and `if_tsresol=9` | eof |
| `pcapng-tsresol-binary.pcapng` | `if_tsresol=0x94` (ticks of 2^-20 s) | eof |
| `pcapng-tsoffset.pcapng` | `if_tsoffset=100` | eof |
| `pcapng-spb.pcapng` | Simple Packet Blocks, one cut by the snaplen | eof |
| `pcapng-unknown-blocks.pcapng` | name resolution, statistics, custom and unknown blocks between packets | eof |
| `pcapng-odd-lengths.pcapng` | packets of 61 and 63 bytes (padding) | eof |
| `pcapng-fcslen.pcapng` | `if_fcslen=4` | eof |
| `pcapng-linktype-105-unused.pcapng` | an interface with link type 105 that no packet uses | eof |
| `pcapng-linktype-105-used.pcapng` | packets on an interface with link type 105 | eof |
| `pcapng-bad-block-length.pcapng` | a block whose length is 13 | MalformedBlock |
| `pcapng-trunc-block.pcapng` | a packet block cut after 20 bytes | TruncatedPacketData |
| `pcapng-unknown-interface.pcapng` | a packet of interface 3 with only one declared | MalformedBlock |
| `pcapng-not-a-capture.pcapng` | a text line | NotACapture |
| `pcap-le-usec.pcap.gz` | `pcap-le-usec.pcap`, fixed Huffman block | eof |
| `pcapng-le-single.pcapng.gz` | `pcapng-le-single.pcapng`, stored blocks | eof |
| `multi-member.pcap.gz` | six packets in two members, the first ending inside a packet | eof |
| `trunc.pcap.gz` | `pcap-le-usec.pcap.gz` without its ISIZE field | CorruptCompressed |
| `bad-crc.pcap.gz` | `pcap-le-usec.pcap.gz` with a wrong CRC32 | CorruptCompressed |
