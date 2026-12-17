# Capture formats: what the Rust reader reads and what the import makes of it

Status: Phase 2 (OST-107), commit `9c6ab43`.

Evidence tags: **[observed]** checked in this repository with a `path:line` (or by a command named in the text); **[documented]** from a specification or the plan; **[not verified]**. Every `path:line` is **[observed]** unless it is tagged otherwise. Paths of the form `reader.rs`, `pcap.rs`, `pcapng.rs`, `source.rs`, `model.rs`, `time.rs` and `error.rs` are in `rust/crates/ost-capture/src/`.

Two layers are described, and they do not read the same:

1. **The reader** (`ost-capture`) reads the container: it hands out packets with their time stamps and the interface they were captured on. It does not judge the link type.
2. **The import** (`common/capture/captureimport.cpp`) turns the packets into streams, and only Ethernet becomes a stream. It is the default import (OST-112); "Use the previous importer" selects the importer of 1.3.0 instead.

The list of captures that exercise each rule is the section "Captures" of [`tests/corpus/README.md`](../../tests/corpus/README.md). It is not copied here. How the result differs from the previous importer is in [IMPORT_COMPATIBILITY_REPORT.md](IMPORT_COMPATIBILITY_REPORT.md).

## Container formats

| Format | What is accepted | What is refused | Evidence |
|---|---|---|---|
| Classic PCAP | version **2.4** only; little and big endian, microsecond (`0xA1B2C3D4`) and nanosecond (`0xA1B23C4D`) magic, in either byte order | any other version: `UnsupportedVersion`, the header is already read so `info()` reports the version; any other magic: `NotACapture`; fewer than 2 bytes: `NoMagic`; 2 or 3 bytes, or an incomplete 24-byte header: `TruncatedFileHeader` | `pcap.rs:24-38`, `pcap.rs:63-65`, `reader.rs:281-308`, `reader.rs:310-333` |
| PCAPNG | section header block (SHB) with major version **1** (any minor); little and big endian, set by the byte-order magic of each section | major other than 1: `UnsupportedVersion`; an SHB of fewer than 16 bytes of body or a first block that is not an SHB: `MalformedBlock`; a byte-order magic that is neither order: `NotACapture` in the first section, `MalformedBlock` in a later one | `pcapng.rs:23`, `pcapng.rs:42-59`, `reader.rs:296-306`, `reader.rs:442-451`, `reader.rs:533-555` |
| gzip | one or more members, one after the other (`MultiGzDecoder`); detected by the first two bytes `1f 8b`, not by the name | a corrupt member or CRC, or a cut file: `CorruptCompressed`; more decompressed data than the limit: `DecompressedLimit`. Other compressors (zstd, xz, lz4) are not detected: the bytes are read as a capture and fail as `NotACapture` | `source.rs:149-170`, `source.rs:216-224`, `source.rs:120-137` |

A gzip file holds a PCAP or a PCAPNG (`pcapng-le-single.pcapng.gz` and `multi-member.pcap.gz` are in the corpus). The reader does not need the file to end in `.gz`. **[observed]**

## PCAP records

- The record header is 16 bytes: seconds, sub-second ticks, captured length, original length (`pcap.rs:93-109`). The sub-second ticks are microseconds or nanoseconds by the magic (`pcap.rs:67-70`). They are not checked against the unit: a value above one second adds to the seconds, because the reader works on `sec * units + frac` ticks and divides again (`reader.rs:372-377`, `time.rs:35-48`). A product that overflows is `MalformedBlock` ("Timestamp out of range"). **[observed]**
- A header cut short is `TruncatedPacketHeader`; data cut short is `TruncatedPacketData` with the bytes it got (`reader.rs:352-371`). Bytes left over that are fewer than a header (the corpus has `pcap-trailing-bytes.pcap`) are `TruncatedPacketHeader`, not the end of the file. **[observed]**
- A captured length of 0 is a valid packet (`reader.rs:260-277` has no lower bound).
- The file header's snaplen is the interface's snaplen. `snaplen = 0` means "no limit by itself", and a captured length above a non-zero snaplen is `CapturedAboveSnapLen` (`reader.rs:270-275`).
- The interface of a PCAP is the file header: section 0, id 0, `link_type` is the **whole** `network` field, so the bits of the FCS flag stay in it. If the flag `0x10000000` is set, the FCS length is twice the bits 29-31, in bytes (`pcap.rs:26-27`, `pcap.rs:72-90`).

## PCAPNG blocks

| Block | Type | What the reader does | Evidence |
|---|---|---|---|
| Section Header (SHB) | `0x0A0D0D0A` | starts a section: the byte order and the version are read, the interface list of the previous section is cleared and the section counter goes up | `pcapng.rs:23`, `reader.rs:533-555` |
| Interface Description (IDB) | 1 | adds an interface: link type (16 bits, widened to `u32`), snaplen and the options below | `pcapng.rs:24`, `pcapng.rs:63-118`, `reader.rs:558-585` |
| Enhanced Packet (EPB) | 6 | a packet on the interface it names; unknown interface or a captured length that does not fit the block: `MalformedBlock` | `pcapng.rs:26`, `pcapng.rs:128-137`, `reader.rs:588-620` |
| Simple Packet (SPB) | 3 | a packet on interface 0 of the section, with **no time stamp**; its captured length is the original length cut to what the block holds and to the interface's snaplen | `pcapng.rs:25`, `reader.rs:623-648` |
| any other (obsolete packet block, name resolution, interface statistics, decryption secrets, custom blocks...) | other | skipped without keeping it; its trailing length is still checked against the leading one | `reader.rs:490-515` |

- Every block must have a length of at least 12 and a multiple of 4, at most `MAX_BLOCK_BYTES` (16 MiB), and the same length at its end; otherwise `MalformedBlock` (`reader.rs:460-465`, `reader.rs:511-513`, `reader.rs:525-527`).
- Fewer than 8 bytes of a block are `TruncatedPacketHeader`; a block cut after its head is `TruncatedPacketData` (`reader.rs:414-426`, `reader.rs:469-483`). In the first block the same truncations are `TruncatedFileHeader`.
- **Several sections** are read in order. A packet reports its section; interfaces are numbered inside their section and the tables restart with each SHB (`reader.rs:550-553`, `reader.rs:568-569`, `reader.rs:613`). The byte order can change between sections. The import keeps the link type by (section, interface) (`common/capture/captureimport.cpp:67-70`, `:98-99`). Test file: `pcapng-multi-section.pcapng`.
- **Several interfaces** are allowed, up to 65 536 in the whole file (`model.rs:25`, `reader.rs:562-567`).

### Interface options

| Option | Code | Read as | If it is missing |
|---|---|---|---|
| `if_name` | 2 | text, the first 256 bytes, invalid UTF-8 replaced (`pcapng.rs:95-99`) | empty |
| `if_tsresol` | 9 | first byte; top bit clear: decimal, `10^-v` with `v` up to 19; top bit set: binary, `2^-(v & 0x7F)` with the exponent up to 63; anything else is `MalformedBlock` ("Unsupported if_tsresol value") (`pcapng.rs:100-107`, `time.rs:18-32`) | `10^-6` (`pcapng.rs:77-78`) |
| `if_fcslen` | 13 | first byte, in bytes (`pcapng.rs:108`) | not declared (-1 across the bridge) |
| `if_tsoffset` | 14 | 8 bytes, signed seconds added to every time stamp of the interface; an option of another length is ignored (`pcapng.rs:109-111`) | 0 |

An option that runs past the end of the block is `MalformedBlock` ("Option runs past the end of the block", `pcapng.rs:39`, `pcapng.rs:85-93`). Options are padded to 4 bytes (`pcapng.rs:114-115`). All the other options are skipped.

### Time stamps

A packet's time is `ticks`, the raw count (for PCAP `sec * units + frac`, for an EPB the 64-bit value of its two words, `pcapng.rs:128-136`), with `seconds = ticks / units + offset` and `nanos = (ticks % units) * 10^9 / units`, truncated (`time.rs:35-48`; the same formulas as `tests/corpus/README.md`). Seconds that do not fit in an `i64` are `MalformedBlock`. An SPB has no time stamp (`reader.rs:645`).

## What the import makes of the packets

| Rule | Detail | Evidence |
|---|---|---|
| **Link type** | only Ethernet (link type 1) becomes a stream. In a **PCAP** the raw `network` field is compared with 1, so a link type with the FCS bits set (`pcap-fcs-flag.pcap`) is refused, as the previous importer does; the check is made before any packet, even with none. In a **PCAPNG** the link type of the interface that a packet uses is checked when the packet arrives: an interface of another type that no packet uses does no harm (`pcapng-linktype-105-unused.pcapng` imports), one that a packet uses fails the import | `common/capture/captureimport.cpp:34`, `:99-102`, `:111-118` |
| **One stream per packet** | a `HexDump` stream with the captured bytes, `pad_until_end` off, enabled, `num_packets` 1, `frame_len` = content length + 4 (the FCS; F-06 in [FINDINGS-1.3.0.md](FINDINGS-1.3.0.md)). When the capture declares an FCS of 4 bytes (`if_fcslen`) and the whole frame was captured, the content leaves those 4 bytes out, so `frame_len` counts the FCS once (`pcapng-fcslen.pcapng`: 64 and 74, E7); the PDML path gives all the captured bytes | `common/capture/captureimport.cpp:169-186`, `common/capture/capturetiming.h:58-75` |
| **Rate** | `packets_per_sec` = 1e9 / the nanoseconds to the next packet, only if both have a time stamp and the difference is positive; the previous stream takes the rate to the next packet and the last one keeps its own (the rate of the packet before it); an SPB has no rate | `common/capture/capturetiming.h:33-52`, `common/capture/captureimport.cpp:188-193` |
| **Cancel and progress** | the import checks the stop flag after each packet and reports a percentage of the file bytes consumed (compressed bytes for gzip) once per batch | `common/capture/captureimport.cpp:201`, `:210-218` |
| **Not used** | the FCS length when it is not 4 (Ethernet has only a 4-byte FCS: a writer that declares bits is ignored), the interface name and the packet's interface after the link type check are read by the reader but do not change the streams | `common/capture/capturetiming.h:63-72` |
| **No process on the direct path** | the direct import (`ViaPdml` off) starts no process for PCAP, PCAPNG or gzip: no `tshark`, no `gzip`, no `awk`; the temporary file and `tshark` come only for a format Rust does not read (next paragraph) | `common/pcapfileformat.cpp:532-536` (`open()`), `:485-529` (`openRust()`) |

By default (`UseLegacyImporter` off) `PcapFileFormat::open()` goes to `openRust()` (`common/pcapfileformat.cpp:532-536`): with `ViaPdml` (the default) tshark dissects the capture and the Rust reader gives the bytes (`openPdmlWithRust()`, `:428`); without it the direct path reads everything (`openWithRust()`, `:142`). A capture the Rust reader does not know (`ErrorCode::NotACapture`: snoop and other formats) is first converted by tshark to a temporary PCAP (`convertToStandardPcap()`, `tshark -r<file> -Fnsecpcap -w -`, through `runTshark()`: cancellable and checked for its exit code); the Rust reader reads the conversion and the error texts name the user's file. If the conversion fails the error is `<file> is not a valid PCAP or PCAPNG file, and tshark could not convert it: <reason>` (`common/pcapfileformat.cpp:496-514`). A file name with an unpaired UTF-16 surrogate is refused before it is opened (`ErrorCode::Io`, `common/capture/rustcapturereader.cpp:173-178`).

## Export: what saving as PCAP or PCAPNG writes (OST-114)

`PcapFileFormat::save()` writes through the Rust writer (`rust/crates/ost-capture/src/writer.rs`; contract in [FFI_CONTRACT.md](FFI_CONTRACT.md), "The writer"). The format comes from the extension: `.pcapng` (any case) gives PCAPNG, anything else PCAP. The file always has one Ethernet interface, nanosecond time stamps and big endian numbers; the PCAP has the same bytes as the save of 1.3.0 (test `pcapOutputIsUnchanged`, reference `tests/corpus/export/streams-3.pcap`). The snaplen is 65535 and becomes 262 144 when a frame is longer than 65535 bytes: no frame is cut any more. A frame above 262 144 bytes is an error, and the file is not created. Any error while writing is reported ("Unable to write <file>: <reason>") and the half-written file is deleted.

What is **not** kept, because the streams do not hold it: comments, interfaces and options of the original capture (a PCAPNG gets one interface with `if_tsresol` only), the original time stamps (they are rebuilt from the rate of each stream: 0 for the first packet, then the interval `1e9 / rate`, as in 1.3.0), the FCS (`orig_len` is `frame_len - 4`; the 4 bytes are not written) and everything of the stream that is not its frame (the other protocols are expanded into the frame bytes). PCAPNG is only written, never needed to read back: the reader of Ostinato and tshark read it.

## Limits

The limits are those of [FFI_CONTRACT.md](FFI_CONTRACT.md), "Limits": 262 144 bytes per packet, 16 MiB per block, 4 GiB decompressed (gzip), 65 536 interfaces, 256 bytes of interface name. A plain file has no total limit: memory depends on the batch (1024 packets or 4 MiB) and on the largest packet.

## Error codes and what the user reads

The import writes the text that the dialog shows. Two shapes:

- the file could not be opened or its header is bad (`reader.open()` returns false): `openErrorText()` (`common/capture/captureimport.cpp:48-74`), which keeps the texts of the previous importer where it has one;
- an error while reading: `<file name>: packet <n>: <message of the reader>` with `n` = the packets read before the error + 1 (`common/capture/captureimport.cpp:205-208`).

| Code | Message of the reader | At open, the user reads | While reading, the user reads |
|---|---|---|---|
| `Io` | `Cannot open the file: <system text>` (`reader.rs:87`); `Read error: <system text>` (`source.rs:133`) | `Unable to open file: <path>` | `<name>: packet <n>: Read error: ...` |
| `NoMagic` | `Not a capture file: no magic number` (`reader.rs:285`) | `Unable to read magic from <path>` | -- (only at open) |
| `TruncatedFileHeader` | `Truncated file header` (`reader.rs:288`, `:316`, `:421`, `:434`, `:477`) | `<path> is too short` | -- |
| `NotACapture` | `Not a PCAP or PCAPNG capture file` (`reader.rs:307`); `Not a PCAPNG capture file` (`reader.rs:444`) | `<path> is not a valid PCAP or PCAPNG file` | -- |
| `UnsupportedVersion` | `Unsupported PCAP version <M>.<m>` (`reader.rs:325`); `Unsupported PCAPNG version <M>.<m>` (`reader.rs:547`) | `<path> is in PCAP (or PCAPNG) version <M>.<m> format which is not supported - Sorry!` | PCAPNG: a later section with another version: `<name>: packet <n>: Unsupported PCAPNG version ...` |
| `TruncatedPacketHeader` | `Truncated packet header` (`reader.rs:360`, `:423`) | -- | `<name>: packet <n>: Truncated packet header` |
| `TruncatedPacketData` | `Truncated packet data (<got> of <want> bytes)` (`reader.rs:369`, `:481`); `Truncated section header block` (`reader.rs:437`) | -- | `<name>: packet <n>: Truncated packet data (...)` |
| `PacketTooLarge` | `Captured length <n> exceeds the maximum of <max> bytes` (`reader.rs:265`) | -- | `<name>: packet <n>: Captured length ...` |
| `CapturedAboveSnapLen` | `captured length <n> exceeds the snapshot length <s>` (`reader.rs:273`) | -- | `<name>: packet <n>: captured length ...` |
| `MalformedBlock` | `Invalid block length <n>` (`reader.rs:463`), `Block length differs from its trailing length` (`reader.rs:487`), `Unknown interface <n>` (`reader.rs:601`), `Captured length exceeds the block` (`reader.rs:606`), `Timestamp out of range` (`reader.rs:377`, `:611`), `Too many interfaces (limit ...)` (`reader.rs:565`), `Expected a section header block` (`reader.rs:304`), and the option and short-block texts of `pcapng.rs` | `<path>: <message>` (only for the first block) | `<name>: packet <n>: <message>` |
| `DecompressedLimit` | `Decompressed data exceeds the limit of <max> bytes` (`source.rs:127`) | `<path>: <message>` (if it happens inside the header) | `<name>: packet <n>: Decompressed data exceeds ...` |
| `CorruptCompressed` | `Corrupt gzip data: <text of flate2>` (`source.rs:131`) | `<path>: <message>` | `<name>: packet <n>: Corrupt gzip data: ...` |
| `OutOfMemory` | `Out of memory building a batch` (`reader.rs:194`), `Out of memory reading a block` (`reader.rs:253`), `Out of memory adding an interface` (`reader.rs:573`, `:577`) | `<path>: <message>` | `<name>: packet <n>: Out of memory ...` |
| `Internal` | made in C++: the text of the exception (`internal error in the capture library: ...`), `capture library version <n>, expected <m>`, `not open` (`common/capture/rustcapturereader.cpp:145`, `:163-166`, `:198`) | `<path>: <message>` | `<name>: packet 1: <message>` |
| (link type) | not a code of the reader; made by the import | `<name> has non-ethernet encapsulation (<n>) which is not supported - Sorry!` (PCAP, `captureimport.cpp:99-103`) | `<name>: packet <n> has link type <l>, which is not supported (only Ethernet, 1)` (PCAPNG, `captureimport.cpp:114-117`) |

The texts of the previous importer that this keeps are the ones of `Unable to open file`, `Unable to read magic`, `is too short`, `is not a valid PCAP`, the version text and the encapsulation text; the others are new and are the reason for the category E6 of `tests/corpus/expected-differences.txt`. The test helper `errorKind()` (`tests/corpusdump.h`) groups both importers' texts into categories so they can be compared.

When the reader fails in the middle of a file, the packets before the error **are discarded**: the import returns false and the user gets the error, not a partial list (`common/capture/captureimport.cpp:205-208`). The previous importer does not always fail like that: for a corrupt gzip it imports whatever the external `gzip` wrote, and for a PCAPNG that TShark cannot convert completely it imports what TShark wrote (categories E5 and E2 of the report, **[observed]** in `tests/corpus/legacy/bad-crc.pcap.gz.txt` and `tests/corpus/legacy/pcapng-trunc-block.pcapng.txt`).
