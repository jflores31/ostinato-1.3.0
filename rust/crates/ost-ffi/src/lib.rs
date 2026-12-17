// This file is part of "Ostinato"
//
// This is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <http://www.gnu.org/licenses/>

//! Bridge between `ost-capture` and C++ (CXX), contract version 2.
//!
//! `Err` (`rust::Error` in C++) only ever means a panic that was caught: errors
//! of the capture travel as values (`CaptureError`, `BatchStatus::Failed`). After
//! a panic the reader or the writer is poisoned and every later call on it fails.
//! Version 2 adds the writer (`create_writer()` and the three functions after it)
//! and the error code `InvalidExportPacket`.

use std::cell::{Cell, RefCell};
use std::fmt;
use std::fs::File;
use std::io::BufWriter;
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::path::Path;

use ost_capture as oc;

/// Version of the bridge contract; C++ checks it before using the reader.
pub const CAPTURE_FFI_VERSION: u32 = 2;

// The code #[cxx::bridge] generates uses #[unsafe(export_name)] and raw
// pointers, which the workspace's unsafe_code = "deny" rejects. Allowed only
// here: none of the code written by hand in this crate is unsafe.
#[allow(unsafe_code)]
#[cxx::bridge(namespace = "ostinato::capture")]
mod ffi {
    // NoError and not None: the X11 headers define a macro called None.
    #[repr(u32)]
    enum CaptureFormat {
        Unknown = 0,
        Pcap = 1,
        PcapNg = 2,
    }

    // The numbers are part of the contract; 13 (Internal) is only produced on
    // the C++ side. 15 is new in version 2.
    #[repr(u32)]
    enum ErrorCode {
        NoError = 0,
        Io = 1,
        NoMagic = 2,
        TruncatedFileHeader = 3,
        NotACapture = 4,
        UnsupportedVersion = 5,
        TruncatedPacketHeader = 6,
        TruncatedPacketData = 7,
        PacketTooLarge = 8,
        CapturedAboveSnapLen = 9,
        MalformedBlock = 10,
        DecompressedLimit = 11,
        CorruptCompressed = 12,
        Internal = 13,
        OutOfMemory = 14,
        InvalidExportPacket = 15,
    }

    #[repr(u32)]
    enum BatchStatus {
        More = 0,
        Eof = 1,
        Failed = 2,
    }

    struct CaptureError {
        code: ErrorCode,
        message: String,
        packet_index: u64,
        byte_offset: u64,
    }

    struct OpenOptions {
        max_packet_bytes: u32,
        max_decompressed_bytes: u64,
    }

    struct CaptureInfo {
        api_version: u32,
        format: CaptureFormat,
        gzip: bool,
        file_size: u64,
        has_header: bool,
        version_major: u16,
        version_minor: u16,
        big_endian: bool,
        section_count: u32,
        interface_count: u32,
        packet_count: u64,
        error: CaptureError,
    }

    struct InterfaceInfo {
        section_index: u32,
        interface_id: u32,
        link_type: u32,
        snaplen: u32,
        ts_base: u8,
        ts_exponent: u8,
        ts_offset_seconds: i64,
        /// -1 when the file does not declare it.
        fcs_len: i16,
        name: String,
    }

    struct PacketMeta {
        packet_index: u64,
        section_index: u32,
        interface_id: u32,
        captured_len: u32,
        original_len: u32,
        /// false for a Simple Packet Block; the three fields below are 0 then.
        timestamp_present: bool,
        ts_ticks: u64,
        ts_seconds: i64,
        ts_nanos: u32,
        /// Where the packet starts in `PacketBatch::data`.
        data_offset: u32,
    }

    struct PacketBatch {
        status: BatchStatus,
        error: CaptureError,
        data: Vec<u8>,
        packets: Vec<PacketMeta>,
        new_interfaces: Vec<InterfaceInfo>,
        file_offset: u64,
    }

    struct WriterOptions {
        format: CaptureFormat,
        link_type: u32,
        /// 0: no limit.
        snaplen: u32,
    }

    /// One packet of `write_batch()`: its bytes are
    /// `data[data_offset..data_offset + captured_len]`.
    struct ExportPacket {
        ts_seconds: i64,
        ts_nanos: u32,
        captured_len: u32,
        original_len: u32,
        data_offset: u32,
    }

    extern "Rust" {
        type CaptureReader;

        fn ffi_version() -> u32;
        fn open(path_utf8: &str, options: &OpenOptions) -> Result<Box<CaptureReader>>;
        fn info(reader: &CaptureReader) -> Result<CaptureInfo>;
        fn next_batch(
            reader: &mut CaptureReader,
            max_packets: u32,
            max_bytes: u32,
        ) -> Result<PacketBatch>;

        type CaptureWriter;

        fn create_writer(path_utf8: &str, options: &WriterOptions) -> Result<Box<CaptureWriter>>;
        fn writer_error(writer: &CaptureWriter) -> Result<CaptureError>;
        fn write_batch(
            writer: &mut CaptureWriter,
            data: &[u8],
            packets: &[ExportPacket],
        ) -> Result<CaptureError>;
        fn finish_writer(writer: &mut CaptureWriter) -> Result<CaptureError>;
    }
}

/// A caught panic; C++ receives it as `rust::Error`.
#[derive(Debug)]
struct InternalError(String);

impl fmt::Display for InternalError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.0)
    }
}

impl std::error::Error for InternalError {}

/// Runs `f`, turning a panic into an `InternalError`.
fn guarded<T>(f: impl FnOnce() -> T) -> Result<T, InternalError> {
    catch_unwind(AssertUnwindSafe(f)).map_err(|payload| {
        let what = payload
            .downcast_ref::<&str>()
            .map(|s| (*s).to_string())
            .or_else(|| payload.downcast_ref::<String>().cloned())
            .unwrap_or_else(|| "unknown panic".to_string());
        InternalError(format!("internal error in the capture library: {what}"))
    })
}

enum State {
    Open(Box<oc::CaptureReader>),
    /// The file could not be opened: every call reports this error.
    Failed(oc::CaptureError),
}

/// The opaque type C++ holds through a `rust::Box`.
pub struct CaptureReader {
    state: RefCell<State>,
    /// Set after a panic: the reader may be half updated.
    poisoned: Cell<bool>,
}

/// Runs `f` unless `poisoned` is set; a panic sets it (the object may be half
/// updated) and every later call fails.
fn poison_guarded<T>(
    poisoned: &Cell<bool>,
    what: &str,
    f: impl FnOnce() -> T,
) -> Result<T, InternalError> {
    if poisoned.get() {
        return Err(InternalError(format!(
            "internal error in the capture library: the {what} had panicked"
        )));
    }
    let result = guarded(f);
    if result.is_err() {
        poisoned.set(true);
    }
    result
}

/// Runs `f` on a reader that has not panicked before; a panic poisons it.
fn with_reader<T>(
    r: &CaptureReader,
    f: impl FnOnce(&CaptureReader) -> T,
) -> Result<T, InternalError> {
    poison_guarded(&r.poisoned, "reader", || f(r))
}

fn ffi_version() -> u32 {
    CAPTURE_FFI_VERSION
}

// An exhaustive match, with no `_`: a code added to ost-capture breaks the build
// until it has a number here.
fn map_code(code: oc::ErrorCode) -> ffi::ErrorCode {
    match code {
        oc::ErrorCode::Io => ffi::ErrorCode::Io,
        oc::ErrorCode::NoMagic => ffi::ErrorCode::NoMagic,
        oc::ErrorCode::TruncatedFileHeader => ffi::ErrorCode::TruncatedFileHeader,
        oc::ErrorCode::NotACapture => ffi::ErrorCode::NotACapture,
        oc::ErrorCode::UnsupportedVersion => ffi::ErrorCode::UnsupportedVersion,
        oc::ErrorCode::TruncatedPacketHeader => ffi::ErrorCode::TruncatedPacketHeader,
        oc::ErrorCode::TruncatedPacketData => ffi::ErrorCode::TruncatedPacketData,
        oc::ErrorCode::PacketTooLarge => ffi::ErrorCode::PacketTooLarge,
        oc::ErrorCode::CapturedAboveSnapLen => ffi::ErrorCode::CapturedAboveSnapLen,
        oc::ErrorCode::MalformedBlock => ffi::ErrorCode::MalformedBlock,
        oc::ErrorCode::DecompressedLimit => ffi::ErrorCode::DecompressedLimit,
        oc::ErrorCode::CorruptCompressed => ffi::ErrorCode::CorruptCompressed,
        oc::ErrorCode::OutOfMemory => ffi::ErrorCode::OutOfMemory,
        oc::ErrorCode::InvalidExportPacket => ffi::ErrorCode::InvalidExportPacket,
    }
}

fn map_error(e: &oc::CaptureError) -> ffi::CaptureError {
    ffi::CaptureError {
        code: map_code(e.code),
        message: e.message.clone(),
        packet_index: e.packet_index,
        byte_offset: e.byte_offset,
    }
}

fn no_error() -> ffi::CaptureError {
    ffi::CaptureError {
        code: ffi::ErrorCode::NoError,
        message: String::new(),
        packet_index: 0,
        byte_offset: 0,
    }
}

fn map_interface(i: oc::Interface) -> ffi::InterfaceInfo {
    ffi::InterfaceInfo {
        section_index: i.section_index,
        interface_id: i.interface_id,
        link_type: i.link_type,
        snaplen: i.snaplen,
        ts_base: i.ts_base,
        ts_exponent: i.ts_exponent,
        ts_offset_seconds: i.ts_offset_seconds,
        fcs_len: i.fcs_len.map_or(-1, i16::from),
        name: i.name,
    }
}

fn map_packet(p: &oc::PacketMeta) -> ffi::PacketMeta {
    let (ts_ticks, ts_seconds, ts_nanos) = p
        .timestamp
        .map_or((0, 0, 0), |t| (t.ticks, t.seconds, t.nanos));
    ffi::PacketMeta {
        packet_index: p.packet_index,
        section_index: p.section_index,
        interface_id: p.interface_id,
        captured_len: p.captured_len,
        original_len: p.original_len,
        timestamp_present: p.timestamp.is_some(),
        ts_ticks,
        ts_seconds,
        ts_nanos,
        data_offset: p.data_offset,
    }
}

fn map_info(state: &State) -> ffi::CaptureInfo {
    let mut out = ffi::CaptureInfo {
        api_version: CAPTURE_FFI_VERSION,
        format: ffi::CaptureFormat::Unknown,
        gzip: false,
        file_size: 0,
        has_header: false,
        version_major: 0,
        version_minor: 0,
        big_endian: false,
        section_count: 0,
        interface_count: 0,
        packet_count: 0,
        error: no_error(),
    };
    match state {
        State::Failed(e) => out.error = map_error(e),
        State::Open(r) => {
            let info = r.info();
            let counts = r.counts();
            out.format = match info.format {
                oc::Format::Unknown => ffi::CaptureFormat::Unknown,
                oc::Format::Pcap => ffi::CaptureFormat::Pcap,
                oc::Format::PcapNg => ffi::CaptureFormat::PcapNg,
            };
            out.gzip = info.gzip;
            out.file_size = info.file_size;
            if let Some(h) = &info.header {
                out.has_header = true;
                out.version_major = h.version_major;
                out.version_minor = h.version_minor;
                out.big_endian = h.big_endian;
            }
            out.section_count = counts.sections;
            out.interface_count = counts.interfaces;
            out.packet_count = counts.packets;
            if let Some(e) = r.error() {
                out.error = map_error(e);
            }
        }
    }
    out
}

fn map_batch(b: oc::Batch) -> ffi::PacketBatch {
    let (status, error) = match &b.end {
        oc::BatchEnd::More => (ffi::BatchStatus::More, no_error()),
        oc::BatchEnd::Eof => (ffi::BatchStatus::Eof, no_error()),
        oc::BatchEnd::Failed(e) => (ffi::BatchStatus::Failed, map_error(e)),
    };
    ffi::PacketBatch {
        status,
        error,
        packets: b.packets.iter().map(map_packet).collect(),
        new_interfaces: b.new_interfaces.into_iter().map(map_interface).collect(),
        data: b.data,
        file_offset: b.file_offset,
    }
}

/// Opens `path_utf8`. A file that cannot be opened is not an `Err`: the reader
/// comes back in the `Failed` state, with the `Io` error in `info()`.
fn open(path_utf8: &str, options: &ffi::OpenOptions) -> Result<Box<CaptureReader>, InternalError> {
    guarded(|| {
        let opts = oc::OpenOptions {
            max_packet_bytes: options.max_packet_bytes,
            max_decompressed_bytes: options.max_decompressed_bytes,
        };
        let state = match oc::CaptureReader::open(Path::new(path_utf8), opts) {
            Ok(r) => State::Open(Box::new(r)),
            Err(e) => State::Failed(e),
        };
        Box::new(CaptureReader {
            state: RefCell::new(state),
            poisoned: Cell::new(false),
        })
    })
}

fn info(reader: &CaptureReader) -> Result<ffi::CaptureInfo, InternalError> {
    with_reader(reader, |r| map_info(&r.state.borrow()))
}

fn next_batch(
    reader: &mut CaptureReader,
    max_packets: u32,
    max_bytes: u32,
) -> Result<ffi::PacketBatch, InternalError> {
    with_reader(reader, |r| match &mut *r.state.borrow_mut() {
        State::Open(reader) => map_batch(reader.next_batch(max_packets, max_bytes)),
        State::Failed(e) => ffi::PacketBatch {
            status: ffi::BatchStatus::Failed,
            error: map_error(e),
            data: Vec::new(),
            packets: Vec::new(),
            new_interfaces: Vec::new(),
            file_offset: 0,
        },
    })
}

enum WriterState {
    Open(Box<oc::CaptureWriter<BufWriter<File>>>),
    /// The file could not be created or a write failed: every call reports this
    /// error. The file is closed.
    Failed(oc::CaptureError),
    Finished,
}

/// The opaque type C++ holds through a `rust::Box`.
pub struct CaptureWriter {
    state: RefCell<WriterState>,
    /// Set after a panic: the writer may be half updated.
    poisoned: Cell<bool>,
}

fn with_writer<T>(
    w: &CaptureWriter,
    f: impl FnOnce(&CaptureWriter) -> T,
) -> Result<T, InternalError> {
    poison_guarded(&w.poisoned, "writer", || f(w))
}

fn writer_failure(code: oc::ErrorCode, message: &str) -> oc::CaptureError {
    oc::CaptureError {
        code,
        message: message.to_string(),
        packet_index: 0,
        byte_offset: 0,
    }
}

/// Creates `path_utf8`. A file that cannot be created is not an `Err`: the
/// writer comes back in the `Failed` state, and `writer_error()` gives the error.
fn create_writer(
    path_utf8: &str,
    options: &ffi::WriterOptions,
) -> Result<Box<CaptureWriter>, InternalError> {
    guarded(|| {
        let format = match options.format {
            ffi::CaptureFormat::Pcap => oc::Format::Pcap,
            ffi::CaptureFormat::PcapNg => oc::Format::PcapNg,
            _ => oc::Format::Unknown,
        };
        let opts = oc::WriterOptions {
            format,
            link_type: options.link_type,
            snaplen: options.snaplen,
        };
        let state = match oc::CaptureWriter::create(Path::new(path_utf8), opts) {
            Ok(w) => WriterState::Open(Box::new(w)),
            Err(e) => WriterState::Failed(e),
        };
        Box::new(CaptureWriter {
            state: RefCell::new(state),
            poisoned: Cell::new(false),
        })
    })
}

fn writer_error(writer: &CaptureWriter) -> Result<ffi::CaptureError, InternalError> {
    with_writer(writer, |w| match &*w.state.borrow() {
        WriterState::Failed(e) => map_error(e),
        WriterState::Open(_) | WriterState::Finished => no_error(),
    })
}

/// Writes the packets of a batch; the first one that cannot be is the error.
fn write_packets(
    writer: &mut oc::CaptureWriter<BufWriter<File>>,
    data: &[u8],
    packets: &[ffi::ExportPacket],
) -> Result<(), oc::CaptureError> {
    for (index, p) in packets.iter().enumerate() {
        let bytes = usize::try_from(p.data_offset)
            .ok()
            .zip(usize::try_from(p.captured_len).ok())
            .and_then(|(start, len)| data.get(start..start.checked_add(len)?));
        let Some(bytes) = bytes else {
            return Err(oc::CaptureError {
                packet_index: u64::try_from(index).unwrap_or(u64::MAX),
                ..writer_failure(
                    oc::ErrorCode::InvalidExportPacket,
                    "The packet is not inside the data of the batch",
                )
            });
        };
        writer.write_packet(p.ts_seconds, p.ts_nanos, p.original_len, bytes)?;
    }
    Ok(())
}

fn write_batch(
    writer: &mut CaptureWriter,
    data: &[u8],
    packets: &[ffi::ExportPacket],
) -> Result<ffi::CaptureError, InternalError> {
    with_writer(writer, |w| {
        let mut state = w.state.borrow_mut();
        let outcome = match &mut *state {
            WriterState::Open(out) => write_packets(out, data, packets),
            WriterState::Failed(e) => return map_error(e),
            WriterState::Finished => {
                return map_error(&writer_failure(
                    oc::ErrorCode::InvalidExportPacket,
                    "The writer has been finished",
                ));
            }
        };
        match outcome {
            Ok(()) => no_error(),
            Err(e) => fail_writer(&mut state, e),
        }
    })
}

/// Flushes and closes the file. Calling it again gives the same result.
fn finish_writer(writer: &mut CaptureWriter) -> Result<ffi::CaptureError, InternalError> {
    with_writer(writer, |w| {
        let mut state = w.state.borrow_mut();
        match std::mem::replace(&mut *state, WriterState::Finished) {
            WriterState::Open(out) => match out.finish().map(BufWriter::into_inner) {
                // the file is closed when it goes out of scope here
                Ok(Ok(_file)) => no_error(),
                Ok(Err(e)) => fail_writer(
                    &mut state,
                    writer_failure(oc::ErrorCode::Io, &format!("Cannot write the file: {e}")),
                ),
                Err(e) => fail_writer(&mut state, e),
            },
            WriterState::Failed(e) => fail_writer(&mut state, e),
            WriterState::Finished => no_error(),
        }
    })
}

/// Keeps `e` as the error of the writer (the file is closed) and maps it.
fn fail_writer(state: &mut WriterState, e: oc::CaptureError) -> ffi::CaptureError {
    let mapped = map_error(&e);
    *state = WriterState::Failed(e);
    mapped
}

#[cfg(test)]
mod tests {
    use super::*;

    fn corpus(name: &str) -> String {
        format!(
            "{}/../../../tests/corpus/{name}",
            env!("CARGO_MANIFEST_DIR")
        )
    }

    fn options() -> ffi::OpenOptions {
        ffi::OpenOptions {
            max_packet_bytes: 262_144,
            max_decompressed_bytes: 4 << 30,
        }
    }

    fn open_corpus(name: &str) -> Box<CaptureReader> {
        open(&corpus(name), &options()).unwrap()
    }

    #[test]
    fn version_is_two() {
        assert_eq!(ffi_version(), 2);
    }

    #[test]
    fn guard_turns_panic_into_error() {
        let err = guarded(|| -> u32 { panic!("boom") }).unwrap_err();
        let text = err.to_string();
        assert!(text.contains("internal error"), "{text}");
        assert!(text.contains("boom"), "{text}");
    }

    #[test]
    fn panic_poisons_the_reader() {
        let mut r = open_corpus("pcap-le-usec.pcap");
        assert!(info(&r).is_ok());
        assert!(with_reader(&r, |_| -> u32 { panic!("boom") }).is_err());
        assert!(info(&r).is_err());
        assert!(next_batch(&mut r, 10, 0).is_err());
    }

    #[test]
    fn open_missing_file_reports_io() {
        let mut r = open_corpus("does-not-exist.pcap");
        let i = info(&r).unwrap();
        assert!(i.error.code == ffi::ErrorCode::Io);
        assert!(i.format == ffi::CaptureFormat::Unknown);
        assert_eq!(i.file_size, 0);
        for _ in 0..2 {
            let b = next_batch(&mut r, 10, 0).unwrap();
            assert!(b.status == ffi::BatchStatus::Failed);
            assert!(b.error.code == ffi::ErrorCode::Io);
            assert!(b.packets.is_empty());
        }
    }

    #[test]
    fn maps_a_pcap() {
        let mut r = open_corpus("pcap-le-usec.pcap");
        let i = info(&r).unwrap();
        assert_eq!(i.api_version, CAPTURE_FFI_VERSION);
        assert!(i.format == ffi::CaptureFormat::Pcap);
        assert!(i.has_header);
        assert_eq!((i.version_major, i.version_minor), (2, 4));
        assert!(i.error.code == ffi::ErrorCode::NoError);
        assert!(i.error.message.is_empty());

        let b = next_batch(&mut r, 2, 0).unwrap();
        assert!(b.status == ffi::BatchStatus::More);
        assert_eq!(b.packets.len(), 2);
        assert_eq!(b.new_interfaces.len(), 1);
        let iface = &b.new_interfaces[0];
        assert_eq!(iface.link_type, 1);
        assert_eq!((iface.ts_base, iface.ts_exponent), (10, 6));
        assert_eq!(iface.fcs_len, -1);
        let p = &b.packets[0];
        assert!(p.timestamp_present);
        assert_eq!(p.ts_ticks, 1_700_000_000_000_000);
        assert_eq!(p.ts_seconds, 1_700_000_000);
        assert_eq!(p.ts_nanos, 0);
        assert_eq!(p.data_offset, 0);

        let b = next_batch(&mut r, 2, 0).unwrap();
        assert_eq!(b.packets.len(), 1);
        assert!(b.status == ffi::BatchStatus::Eof);
        assert_eq!(info(&r).unwrap().packet_count, 3);
    }

    #[test]
    fn spb_has_no_timestamp() {
        let mut r = open_corpus("pcapng-spb.pcapng");
        let b = next_batch(&mut r, 10, 0).unwrap();
        assert!(!b.packets.is_empty());
        let p = &b.packets[0];
        assert!(!p.timestamp_present);
        assert_eq!((p.ts_ticks, p.ts_seconds, p.ts_nanos), (0, 0, 0));
    }

    #[test]
    fn failed_reader_stays_failed() {
        let mut r = open_corpus("pcap-trunc-packet-data.pcap");
        let b = next_batch(&mut r, 10, 0).unwrap();
        assert!(b.status == ffi::BatchStatus::Failed);
        assert_eq!(b.packets.len(), 1);
        assert!(b.error.code == ffi::ErrorCode::TruncatedPacketData);
        assert_eq!(b.error.packet_index, 1);

        let b = next_batch(&mut r, 10, 0).unwrap();
        assert!(b.status == ffi::BatchStatus::Failed);
        assert!(b.packets.is_empty());
        assert!(b.error.code == ffi::ErrorCode::TruncatedPacketData);
        assert_eq!(b.error.packet_index, 1);
    }

    #[test]
    fn error_codes_keep_their_numbers() {
        use ost_capture::ErrorCode as E;
        let all = [
            (E::Io, 1),
            (E::NoMagic, 2),
            (E::TruncatedFileHeader, 3),
            (E::NotACapture, 4),
            (E::UnsupportedVersion, 5),
            (E::TruncatedPacketHeader, 6),
            (E::TruncatedPacketData, 7),
            (E::PacketTooLarge, 8),
            (E::CapturedAboveSnapLen, 9),
            (E::MalformedBlock, 10),
            (E::DecompressedLimit, 11),
            (E::CorruptCompressed, 12),
            (E::OutOfMemory, 14),
            (E::InvalidExportPacket, 15),
        ];
        let mut seen = std::collections::HashSet::new();
        for (code, number) in all {
            assert_eq!(map_code(code).repr, number);
            assert!(seen.insert(number));
        }
        assert_eq!(seen.len(), 14);
    }

    fn writer_options(format: ffi::CaptureFormat) -> ffi::WriterOptions {
        ffi::WriterOptions {
            format,
            link_type: 1,
            snaplen: 262_144,
        }
    }

    fn temp_path(name: &str) -> std::path::PathBuf {
        let dir = std::env::temp_dir().join(format!("ost-ffi-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        dir.join(name)
    }

    fn packet(offset: u32, len: u32) -> ffi::ExportPacket {
        ffi::ExportPacket {
            ts_seconds: 1_700_000_000,
            ts_nanos: 5,
            captured_len: len,
            original_len: len,
            data_offset: offset,
        }
    }

    #[test]
    fn writer_round_trip() {
        let path = temp_path("bridge.pcapng");
        let path_str = path.to_str().unwrap();
        let mut w = create_writer(path_str, &writer_options(ffi::CaptureFormat::PcapNg)).unwrap();
        assert!(writer_error(&w).unwrap().code == ffi::ErrorCode::NoError);
        let data = [7u8; 100];
        let e = write_batch(&mut w, &data, &[packet(0, 60), packet(60, 40)]).unwrap();
        assert!(e.code == ffi::ErrorCode::NoError);
        assert!(finish_writer(&mut w).unwrap().code == ffi::ErrorCode::NoError);
        // a second finish is not an error
        assert!(finish_writer(&mut w).unwrap().code == ffi::ErrorCode::NoError);
        // but a write after it is
        let e = write_batch(&mut w, &data, &[packet(0, 60)]).unwrap();
        assert!(e.code == ffi::ErrorCode::InvalidExportPacket);

        let mut r = open(path_str, &options()).unwrap();
        let b = next_batch(&mut r, 10, 0).unwrap();
        assert!(b.status == ffi::BatchStatus::Eof);
        assert_eq!(b.packets.len(), 2);
        assert_eq!(b.data.len(), 100);
        assert_eq!(b.packets[0].ts_nanos, 5);
        std::fs::remove_file(&path).unwrap();
    }

    #[test]
    fn writer_panic_poisons() {
        let path = temp_path("poison.pcap");
        let mut w = create_writer(
            path.to_str().unwrap(),
            &writer_options(ffi::CaptureFormat::Pcap),
        )
        .unwrap();
        assert!(writer_error(&w).is_ok());
        assert!(with_writer(&w, |_| -> u32 { panic!("boom") }).is_err());
        assert!(writer_error(&w).is_err());
        assert!(write_batch(&mut w, &[], &[]).is_err());
        assert!(finish_writer(&mut w).is_err());
        std::fs::remove_file(&path).unwrap();
    }

    #[test]
    fn create_in_missing_dir_reports_io() {
        let path = temp_path("missing").join("deeper").join("out.pcap");
        let mut w = create_writer(
            path.to_str().unwrap(),
            &writer_options(ffi::CaptureFormat::Pcap),
        )
        .unwrap();
        for _ in 0..2 {
            let e = writer_error(&w).unwrap();
            assert!(e.code == ffi::ErrorCode::Io);
            assert!(!e.message.is_empty());
        }
        let e = write_batch(&mut w, &[0; 60], &[packet(0, 60)]).unwrap();
        assert!(e.code == ffi::ErrorCode::Io);
        let e = finish_writer(&mut w).unwrap();
        assert!(e.code == ffi::ErrorCode::Io);
    }

    #[test]
    fn write_batch_rejects_offset_out_of_data() {
        let path = temp_path("offset.pcap");
        let path_str = path.to_str().unwrap();
        for bad in [packet(50, 60), packet(u32::MAX, 10), packet(10, u32::MAX)] {
            let mut w = create_writer(path_str, &writer_options(ffi::CaptureFormat::Pcap)).unwrap();
            let e = write_batch(&mut w, &[0; 100], &[packet(0, 10), bad]).unwrap();
            assert!(e.code == ffi::ErrorCode::InvalidExportPacket);
            assert_eq!(e.packet_index, 1);
            // sticky
            let e = write_batch(&mut w, &[0; 100], &[packet(0, 10)]).unwrap();
            assert!(e.code == ffi::ErrorCode::InvalidExportPacket);
            let e = finish_writer(&mut w).unwrap();
            assert!(e.code == ffi::ErrorCode::InvalidExportPacket);
        }
        std::fs::remove_file(&path).unwrap();
    }

    #[test]
    fn unknown_format_is_reported_by_the_writer() {
        let path = temp_path("unknown.pcap");
        let w = create_writer(
            path.to_str().unwrap(),
            &writer_options(ffi::CaptureFormat::Unknown),
        )
        .unwrap();
        let e = writer_error(&w).unwrap();
        assert!(e.code == ffi::ErrorCode::InvalidExportPacket);
        assert!(!path.exists());
    }
}
