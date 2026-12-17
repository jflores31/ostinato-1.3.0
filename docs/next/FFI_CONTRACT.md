# FFI contract of the capture reader and writer (version 2)

Status: Phase 2b (OST-114), contract version 2. Version 1 (OST-107, commit `9c6ab43`; OST-105 `a212c69` made the bridge, OST-106 `9c6ab43` uses it from the importer) had only the reader; version 2 adds the writer and the error code `InvalidExportPacket` (see "The writer"). The `path:line` references were renumbered to the code of OST-114.

Evidence tags: **[observed]** checked in this repository with a `path:line` (or measured with a command named in the text); **[documented]** from the Plan Maestro, the plan of Phase 2 or a library's documentation; **[not verified]**. Every `path:line` is **[observed]** unless it is tagged otherwise.

The bridge is the only place where Rust and C++ meet in this repository. It lets the GUI read a capture with the crate `ost-capture` (see [CAPTURE_FORMAT_SUPPORT.md](CAPTURE_FORMAT_SUPPORT.md)). This document says what each side may rely on.

## Where it lives

| Piece | File | Notes |
|---|---|---|
| Bridge (Rust) | `rust/crates/ost-ffi/src/lib.rs:40-183` | the `#[cxx::bridge(namespace = "ostinato::capture")]` module |
| Hand-written Rust around it | `rust/crates/ost-ffi/src/lib.rs:185-423` | mapping, panic guard, `open`, `info`, `next_batch` |
| Qt types of the contract | `common/capture/capturetypes.h:30-148` | only Qt, no CXX |
| C++ adapter | `common/capture/rustcapturereader.h`, `common/capture/rustcapturereader.cpp` | the only file that includes the generated header (`common/capture/rustcapturereader.cpp:21`) |
| Build | `cmake/OstRust.cmake:22-39` | Corrosion builds `ost-ffi` as a static library; `corrosion_add_cxxbridge(ostcapture_ffi ...)` generates the C++ side |
| Link | `common/CMakeLists.txt:284-287` | `ostprotogui` links `ostcapture_ffi` PRIVATE; `ostinato.exe` gets it through `ostprotogui` (`client/CMakeLists.txt:81`); `drone` links neither (`server/CMakeLists.txt:62-70`) |

## Versions

| What | Version | Evidence |
|---|---|---|
| Contract | 2 | `CAPTURE_FFI_VERSION` at `rust/crates/ost-ffi/src/lib.rs:34`; `kCaptureFfiVersion` in `common/capture/capturetypes.h` (shared by the reader and the writer adapters) |
| cxx | 1.0.206, pinned with `=` | `rust/Cargo.toml:16` (OST-101 fixed it; the plan said 1.0.205) |
| Corrosion | 0.6.1, source archive with a SHA-256 | `cmake/OstRust.cmake:23-24` |
| Rust | 1.100.1 | `rust-toolchain.toml:2` (CMake reads the same file, `cmake/OstRust.cmake:14-19`) |
| flate2 | 1.1.11, `rust_backend` (no zlib, no C) | `rust/Cargo.toml:18` |

The check is made at run time, before the reader is used: `RustCaptureReader::open()` calls `ffi_version()` and, if it is not `kCaptureFfiVersion`, returns `ErrorCode::Internal` with the text `capture library version <n>, expected <m>` and does not call anything else (`common/capture/rustcapturereader.cpp:162-170`). In a normal build both sides come from the same commit, so the check protects against a mixed build, not against a user's DLL. The writer adapter does the same in `RustCaptureWriter::create()`. The Rust test `version_is_two` fixes the number and the C++ test `versionIsTwo` (`tests/tst_rustffi.cpp`) checks the generated side **[observed]**.

## Shared types

All of them are declared once, in the bridge (`rust/crates/ost-ffi/src/lib.rs:41-183`), and CXX generates the C++ structs. The adapter converts them to the Qt types of `common/capture/capturetypes.h`; nothing outside the adapter sees a `rust::` type.

**Enums** (`#[repr(u32)]`, numbers fixed by the contract):

| Enum | Values | Bridge | Qt type |
|---|---|---|---|
| `CaptureFormat` | `Unknown` 0, `Pcap` 1, `PcapNg` 2 | `lib.rs:43-48` | `capturetypes.h:35` |
| `ErrorCode` | `NoError` 0, `Io` 1, `NoMagic` 2, `TruncatedFileHeader` 3, `NotACapture` 4, `UnsupportedVersion` 5, `TruncatedPacketHeader` 6, `TruncatedPacketData` 7, `PacketTooLarge` 8, `CapturedAboveSnapLen` 9, `MalformedBlock` 10, `DecompressedLimit` 11, `CorruptCompressed` 12, `Internal` 13, `OutOfMemory` 14, `InvalidExportPacket` 15 (new in version 2) | `lib.rs:50-70` | `capturetypes.h:37-54` |
| `BatchStatus` | `More` 0, `Eof` 1, `Failed` 2 | `lib.rs:72-77` | `capturetypes.h:56` |

The variant is called `NoError` and not `None` because the X11 headers define a macro `None` (`lib.rs:42`). `Internal` (13) is never produced by Rust: `map_code()` has no arm for it (`lib.rs:255-272`); C++ makes it (see "Errors").

**Structs** (field order is the bridge's):

| Struct | Fields | Bridge |
|---|---|---|
| `CaptureError` | `code: ErrorCode`, `message: String`, `packet_index: u64` (valid packets read before the error), `byte_offset: u64` (start of the record or block, in the decompressed stream) | `lib.rs:79-84`; meaning at `rust/crates/ost-capture/src/error.rs:39-47` |
| `OpenOptions` | `max_packet_bytes: u32`, `max_decompressed_bytes: u64` | `lib.rs:86-89` |
| `CaptureInfo` | `api_version: u32`, `format`, `gzip: bool`, `file_size: u64`, `has_header: bool`, `version_major: u16`, `version_minor: u16`, `big_endian: bool`, `section_count: u32`, `interface_count: u32`, `packet_count: u64`, `error: CaptureError` | `lib.rs:91-104` |
| `InterfaceInfo` | `section_index: u32`, `interface_id: u32`, `link_type: u32` (raw), `snaplen: u32`, `ts_base: u8`, `ts_exponent: u8`, `ts_offset_seconds: i64`, `fcs_len: i16` (-1 when the file does not declare it), `name: String` | `lib.rs:106-117`; the `-1` is made at `lib.rs:301` |
| `PacketMeta` | `packet_index: u64`, `section_index: u32`, `interface_id: u32`, `captured_len: u32`, `original_len: u32`, `timestamp_present: bool`, `ts_ticks: u64`, `ts_seconds: i64`, `ts_nanos: u32`, `data_offset: u32` (where the packet starts in `PacketBatch::data`); the three `ts_*` are 0 when `timestamp_present` is false (a Simple Packet Block) | `lib.rs:119-132`; filled at `lib.rs:306-322` |
| `WriterOptions` (v2) | `format: CaptureFormat` (`Pcap` or `PcapNg`), `link_type: u32`, `snaplen: u32` (0: no limit) | `lib.rs`, next to `OpenOptions` |
| `ExportPacket` (v2) | `ts_seconds: i64`, `ts_nanos: u32`, `captured_len: u32`, `original_len: u32`, `data_offset: u32` (the packet is `data[data_offset..data_offset + captured_len]` of the batch) | `lib.rs` |
| `PacketBatch` | `status: BatchStatus`, `error: CaptureError`, `data: Vec<u8>`, `packets: Vec<PacketMeta>`, `new_interfaces: Vec<InterfaceInfo>`, `file_offset: u64` (bytes of the file consumed: the compressed ones for gzip) | `lib.rs:134-141`; `file_offset` from `rust/crates/ost-capture/src/source.rs:187-192` |

`CaptureInfo::api_version` is always `CAPTURE_FFI_VERSION` (`lib.rs:326`); the adapter does not copy it (it checks `ffi_version()` instead). `PacketBatch::error` is `NoError` unless `status` is `Failed` (`lib.rs:368-373`).

**Functions** (`lib.rs:160-182`):

```
fn ffi_version() -> u32;
fn open(path_utf8: &str, options: &OpenOptions) -> Result<Box<CaptureReader>>;
fn info(reader: &CaptureReader) -> Result<CaptureInfo>;
fn next_batch(reader: &mut CaptureReader, max_packets: u32, max_bytes: u32) -> Result<PacketBatch>;
```

`CaptureReader` is an opaque Rust type: C++ never sees its fields.

Version 2 adds:

```
fn create_writer(path_utf8: &str, options: &WriterOptions) -> Result<Box<CaptureWriter>>;
fn writer_error(writer: &CaptureWriter) -> Result<CaptureError>;
fn write_batch(writer: &mut CaptureWriter, data: &[u8], packets: &[ExportPacket]) -> Result<CaptureError>;
fn finish_writer(writer: &mut CaptureWriter) -> Result<CaptureError>;
```

## The writer (version 2)

`ost-capture` has `CaptureWriter<W: Write>` (`rust/crates/ost-capture/src/writer.rs`): PCAP (nanosecond magic `0xA1B23C4D`, version 2.4) or PCAPNG (one SHB, one IDB with `if_tsresol` 9, one EPB per packet), always big endian, one interface. The bridge (`rust/crates/ost-ffi/src/lib.rs:425-565`: `WriterState`, `create_writer()`, `writer_error()`, `write_batch()`, `finish_writer()`; the declarations are at `:160-182`) wraps the one that writes to a `BufWriter<File>`; C++ holds it as a `rust::Box<CaptureWriter>` inside `RustCaptureWriter` (`common/capture/rustcapturewriter.{h,cpp}`), the other file that includes the generated header. The bridge still has no raw pointers and no callbacks: the packets cross as a `&[u8]` plus a `&[ExportPacket]` (CXX accepted a slice of a shared struct, so plan B, parallel slices, was not needed).

- **`create_writer()` always returns a writer.** If the file cannot be created, `writer_error()` gives `Io` with the system text, and the writer is in the `Failed` state. An unknown format is `InvalidExportPacket` ("Unknown export format"). A name that is not valid UTF-8 is rejected by the adapter before the call (as for the reader).
- **`write_batch()` and `finish_writer()` return `NoError` or the first error, and then that same error every time** (sticky). A packet that does not lie inside `data` (`data_offset + captured_len` out of range, checked arithmetic) is `InvalidExportPacket` and `packet_index` is its index in the batch. `finish_writer()` flushes and closes the file; calling it again gives `NoError` (or the error there was). A `write_batch()` after a successful finish is `InvalidExportPacket`. Errors of the capture are values; the file is closed on the first error.
- **What is refused (`InvalidExportPacket`, with an English text):** more than 262 144 bytes (`DEFAULT_MAX_PACKET_BYTES`) or more than `snaplen` when it is not 0; negative seconds; nanoseconds of 10^9 or more; in PCAP, seconds above `u32::MAX`; in PCAPNG, `seconds * 10^9 + nanos` above `u64::MAX`. `original_len` is not checked. A write error of the operating system is `Io`.
- **`Err` (`rust::Error`) only means a caught panic**, as for the reader. It goes through `guarded()`; the writer is poisoned (`poison_guarded()`, shared with `with_reader()`) and every later call returns `Err`. The C++ adapter turns it into `ErrorCode::Internal`.
- **Batches.** `RustCaptureWriter::write()` buffers the packet and sends a batch every 1024 packets or 4 MiB; `finish()` sends the rest. If the object is destroyed without `finish()`, what is buffered is lost; `PcapFileFormat::save()` always calls `finish()` and deletes the file after a failure.
- **Threads and ownership:** as the reader; `save()` creates, uses and destroys the writer in one function (the worker thread of `StreamFileFormat::run()`).
- Not checked: the close of the file reports no error beyond the flush (`File` is dropped).
- Tests: `rust/crates/ost-capture/tests/writer.rs`, the tests of `ost-ffi` (`writer_round_trip`, `writer_panic_poisons`, `create_in_missing_dir_reports_io`, `write_batch_rejects_offset_out_of_data`, `error_codes_keep_their_numbers`), `tests/tst_pcapexport.cpp` and the fuzz target `write_roundtrip` ([FUZZING_REPORT.md](FUZZING_REPORT.md)).

## Ownership

- **The reader.** Rust owns the reader; C++ holds it as a `rust::Box<ostinato::capture::CaptureReader>` inside a `std::optional` in the adapter's private `Impl`, because `rust::Box` has no default constructor (`common/capture/rustcapturereader.cpp:135-138`). `Impl` is behind a `std::unique_ptr` (`common/capture/rustcapturereader.h:52`, `d_`), so the generated header never reaches the callers (`common/capture/rustcapturereader.h:25-27` says so). Destroying the `RustCaptureReader` drops the `Box`, which runs the Rust destructor and closes the file. The class is not copyable (`common/capture/rustcapturereader.h:38-39`). **[observed]**
- **Data that crosses.** Every return value is a Rust value that C++ receives by value and owns through CXX's types (`rust::String`, `rust::Vec`). The adapter copies what it needs into Qt types before the `ffi::PacketBatch` goes out of scope: the packet bytes into a `QByteArray` (`common/capture/rustcapturereader.cpp:244-245`), each `PacketMeta` and `InterfaceInfo` into the Qt structs (`:246-251`), strings with `QString::fromUtf8` (`:66-69`). No pointer into Rust memory outlives the call. So a batch exists twice for a moment (the Rust `Vec` and the `QByteArray`), which at the importer's batch size is at most 4 MiB twice plus one packet (`common/capture/captureimport.h:32-33`, `rust/crates/ost-capture/src/reader.rs:153-155`). **[observed]**
- **Paths and options in.** `path_utf8` is a `&str` borrowed for the call: the adapter keeps the `QByteArray` alive until `ffi::open` returns (`common/capture/rustcapturereader.cpp:180-184`). `OpenOptions` is passed by reference and copied field by field on the Rust side (`lib.rs:388-391`).
- **No `unsafe` of ours.** The crate `ost-capture` has `#![forbid(unsafe_code)]` (`rust/crates/ost-capture/src/lib.rs:22`). `ost-ffi` allows `unsafe_code` for one item only, the code that `#[cxx::bridge]` generates (`rust/crates/ost-ffi/src/lib.rs:36-39`); the workspace denies it everywhere else (`rust/Cargo.toml:20-21`). **[observed]**

## Threads

- The Rust reader is not meant to be shared: it keeps its state in a `RefCell` and a `Cell` (`rust/crates/ost-ffi/src/lib.rs:216-220`), so it is not `Sync`, and nothing in the adapter takes a lock. **One thread at a time, and in practice one thread for the life of the object.**
- In the application the reader is created, used and destroyed by one function, `OstCapture::importCapture()`, which declares it as a local (`common/capture/captureimport.cpp:138`). That function runs from `PcapFileFormat::openWithRust()` (`common/pcapfileformat.cpp:144-152`), called by `PcapFileFormat::open()` (`:398-399`). When the GUI opens a file, `open()` runs in the worker thread of `StreamFileFormat::run()` (`common/streamfileformat.cpp:137-141`, started by `openAsync()`, `:68-78`). The comparison with the current importer (`common/pcapfileformat.cpp:163-169`) runs on the same thread. **[observed]**
- Cancelling: the importer reads a `const bool *stop` after every packet and returns with the streams built so far (`common/capture/captureimport.cpp:201-202`, `:216-217`); the bridge has no cancel call, because a batch is bounded (see "Limits"). **[observed]**
- The tool `tests/captureimporttool.cpp` and the tests call the same function on the main thread of a `QCoreApplication`; that is fine because only one thread touches the reader. **[observed]**

## Errors

There are three kinds, and they never mix:

1. **Errors of the data are values.** A file that is not a capture, a truncated record, a limit that was exceeded: they come back as a `CaptureError` (in `CaptureInfo::error`, or in `PacketBatch` with `status = Failed`), never as an `Err`. A file that cannot be opened is also a value: `open()` returns a reader in the `Failed` state, and `info()` and `next_batch()` report its `Io` error (`rust/crates/ost-ffi/src/lib.rs:384-401` and `:414-421`). After a failure the reader stays failed: later batches repeat the same error (`rust/crates/ost-capture/src/reader.rs:171-173`, `fill()`).
2. **`Err` (`rust::Error` in C++) only means a panic that was caught.** Every function runs inside `catch_unwind` (`lib.rs:198-207`, `guarded()`); the message is `internal error in the capture library: <what>` (`lib.rs:205`). The workspace builds with `panic = "unwind"` so that the catch works (`rust/Cargo.toml:30-36`), and denies `unwrap`, `expect`, indexing, unchecked arithmetic and `panic!` in the code of the crates (`rust/Cargo.toml:23-28`), so a panic is a defect, not a path.
3. **A panic poisons the reader.** `with_reader()` sets `poisoned` when a call panics, and every later call on that reader returns an `Err` with `the reader had panicked` without touching its state (`lib.rs:241-247`). Tests: `guard_turns_panic_into_error` (`lib.rs:595`) and `panic_poisons_the_reader` (`lib.rs:603`).

On the C++ side, `rust::Error` derives from `std::exception` (`cxx-1.0.206/include/cxx.h:420`, in the crate's registry source). The adapter wraps every bridge call in `try { ... } catch (const std::exception &e)`; the handler sets `bridgeFailed`, stores an `ErrorCode::Internal` with `e.what()` and, from then on, does not call the bridge again: `nextBatch()` keeps returning that failed batch, and `info()` that error (`common/capture/rustcapturereader.cpp:143-148`, `:192-195`, `:201-204`, `:223-226`, `:232-233`, `:254-256`). The same code is used when the version does not match, when the file name is not valid UTF-8 (see "Paths") and when the reader is used before `open()` (`not open`, `:206`, `:234-235`).

A code the C++ side does not know (a Rust build newer than the adapter) becomes `Internal` in `toError()` (`common/capture/rustcapturereader.cpp:82-84`). The enums are compared at compile time with `OST_SAME_VALUE`, so a number that differs on one side only does not build (`:33-60`). **[observed]**

What the user reads for each code is in [CAPTURE_FORMAT_SUPPORT.md](CAPTURE_FORMAT_SUPPORT.md).

## Limits

| Limit | Value | Where | What happens |
|---|---|---|---|
| `max_packet_bytes` | default 262 144 (`kMaxImportSnapLen` of the current importer); the adapter passes 262 144 | `rust/crates/ost-capture/src/model.rs:19`, `common/capture/capturetypes.h:90-94`; clamped to `MAX_BLOCK_BYTES` at `rust/crates/ost-capture/src/reader.rs:112` | a packet over it: `PacketTooLarge`, checked before reading its data (`reader.rs:282-291`) |
| `MAX_BLOCK_BYTES` | 16 MiB | `model.rs:23` | a PCAPNG block over it: `MalformedBlock` (`reader.rs:481-486`) |
| `max_decompressed_bytes` | default 4 GiB; gzip only | `model.rs:21`, `capturetypes.h:90-94`, `source.rs:89-105` | the read fails at the first byte over the limit with `DecompressedLimit`; a plain file has no limit of this kind (it is as large as the file) |
| `max_packets` of a batch | clamped to 1..=`MAX_BATCH_PACKETS` (65 536) | `model.rs:29`, `reader.rs:153` | a value of 0 reads one packet |
| `max_bytes` of a batch | clamped to `max_packet_bytes`..=`MAX_BATCH_BYTES` (64 MiB), so one packet always fits | `model.rs:31`, `reader.rs:154-155` | a batch stops before the packet that would pass the limit, unless it is the first one (`reader.rs:192-195`) |
| interfaces | 65 536 in the whole file | `model.rs:25`, `reader.rs:579-584` | `MalformedBlock` |
| interface name | 256 bytes kept | `model.rs:27`, `pcapng.rs:95-99` | the rest is dropped; a cut character becomes U+FFFD |

The importer asks for 1024 packets and 4 MiB per batch (`common/capture/captureimport.h:32-33`). Memory therefore depends on the batch and on the largest packet, not on the file: see the 4.4 GB measurement in [IMPORT_COMPATIBILITY_REPORT.md](IMPORT_COMPATIBILITY_REPORT.md). An allocation that fails is `OutOfMemory`, a value (`reader.rs:197-199`, `:250`, `:261`, `:589-595`). **[observed]**

## Paths

- C++ passes the file name as UTF-8: `fileName.toUtf8()` and `rust::Str(path.constData(), path.size())` (`common/capture/rustcapturereader.cpp:172-184`). Rust turns it into a `Path` (`rust/crates/ost-ffi/src/lib.rs:392`), so on Windows the file is opened by its wide-character name and any Unicode name works. The test `unicodePath` covers a name with non-ASCII characters (`tests/tst_rustcapturereader.cpp:216`). **[observed]**
- **A name that cannot be encoded.** `rust::Str(const char *, size_t)` checks that the bytes are UTF-8 and throws `std::invalid_argument` ("data for rust::Str is not utf-8") if they are not (`cxx-1.0.206/src/cxx.cc:331-337`); the adapter would turn that into `Internal`. But the bytes come from `QString::toUtf8()`, which does not produce invalid UTF-8: with Qt 6.12.1 (MSVC) it **drops** an unpaired surrogate. A throwaway probe (not part of the repository) that encoded the three UTF-16 units `a`, U+D800, `b` got the two bytes `61 62` **[observed]**. So the exception cannot happen, and a file name with an unpaired surrogate (NTFS allows it) is not reported as an error: the reader opens the name without that character, which is a different file, or fails with `Io`. This is an edge case of the Preview path that nothing tests. **[observed]**, consequence **[not verified]** (no such file was created).

## Changing the contract

1. Any change that a C++ build compiled against the old bridge could misread (a field added, removed or reordered, an enum number changed or reused, a different meaning, a new rule for who owns what) raises `CAPTURE_FFI_VERSION` in `rust/crates/ost-ffi/src/lib.rs` **and** `kCaptureFfiVersion` in `common/capture/capturetypes.h`, and the Rust test `version_is_two` and the C++ test `versionIsTwo` with them.
2. A new `ErrorCode` needs an arm in `map_code()` (an exhaustive `match`: a code added to `ost-capture` does not build until it has a number, `lib.rs:253-272`), an entry in the Qt enum and in `errorCodeName()` (`common/capture/capturetypes.h`), an `OST_SAME_VALUE` line (`common/capture/rustcapturereader.cpp`) and the `static_assert` of `common/capture/rustcapturewriter.cpp`. The brief of this document expected these compile-time checks in `capturetypes.h`; they are in `rustcapturereader.cpp`, which sees both sides. The numbers already given are never changed: the test `error_codes_keep_their_numbers` (`lib.rs:685`) checks them.
3. A new function or a new optional field is a compatible change only if the adapter does not need it to be correct; when in doubt, raise the version.
4. Keep the generated header out of every file but `rustcapturereader.cpp` and `rustcapturewriter.cpp`, and keep the types that cross in `capturetypes.h` free of CXX.
5. Update this document, `common/capture/capturetypes.h`, `tests/tst_rustcapturereader.cpp` and the fuzz targets of [FUZZING_REPORT.md](FUZZING_REPORT.md) in the same commit.
