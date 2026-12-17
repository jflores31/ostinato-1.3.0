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

//! `CaptureReader`: opens a capture, detects its format and hands out the
//! packets in bounded batches.

use std::fs::File;
use std::io::{Cursor, Read};
use std::path::Path;

use crate::error::{CaptureError, ErrorCode};
use crate::model::{
    Batch, BatchEnd, Counts, FileInfo, Format, Header, Interface, MAX_BATCH_BYTES,
    MAX_BATCH_PACKETS, MAX_BLOCK_BYTES, MAX_INTERFACES, OpenOptions, PacketMeta, Timestamp,
};
use crate::pcap::{self, FileHeader, RecordHeader};
use crate::pcapng::{self, BLOCK_EPB, BLOCK_IDB, BLOCK_SHB, BLOCK_SPB};
use crate::source::{Source, get_u32};
use crate::time;

/// The most a block's buffer grows by before the bytes have arrived.
const BLOCK_READ_STEP: usize = 1 << 20;

/// A packet that has been read: its data is `buf[start..start + caplen]`.
struct Rec {
    section: u32,
    interface: u32,
    caplen: u32,
    origlen: u32,
    timestamp: Option<Timestamp>,
    start: usize,
}

/// A PCAPNG block that has been read into `buf` (without its framing).
enum Blk {
    Shb,
    Idb,
    Epb,
    Spb,
    Other,
}

struct NgState {
    big: bool,
    /// Interfaces of the current section.
    interfaces: Vec<Interface>,
}

enum Fmt {
    /// The header could not be read: `error` is set.
    None,
    Pcap(FileHeader),
    Ng(NgState),
}

pub struct CaptureReader {
    src: Source,
    info: FileInfo,
    max_packet: u32,
    fmt: Fmt,
    error: Option<CaptureError>,
    eof: bool,
    counts: Counts,
    /// A packet read that did not fit in the batch; it goes in the next one.
    pending: Option<Rec>,
    new_interfaces: Vec<Interface>,
    /// Start of the record or block being read, for errors.
    rec_start: u64,
    /// The record data (PCAP) or block body (PCAPNG) of the packet being read.
    buf: Vec<u8>,
}

impl CaptureReader {
    /// Opens a capture file. Fails only with `ErrorCode::Io`, when the file
    /// cannot be opened; a bad header is in `error()` and in the first batch.
    pub fn open(path: &Path, options: OpenOptions) -> Result<CaptureReader, CaptureError> {
        let io = |e: std::io::Error| {
            CaptureError::new(ErrorCode::Io, format!("Cannot open the file: {e}"), 0, 0)
        };
        let file = File::open(path).map_err(io)?;
        let size = file.metadata().map_err(io)?.len();
        Ok(CaptureReader::new(Box::new(file), size, options))
    }

    pub fn from_bytes(bytes: Vec<u8>, options: OpenOptions) -> CaptureReader {
        let size = bytes.len() as u64;
        CaptureReader::new(Box::new(Cursor::new(bytes)), size, options)
    }

    fn new(raw: Box<dyn Read + Send>, file_size: u64, options: OpenOptions) -> CaptureReader {
        let (src, gzip) = Source::new(raw, options.max_decompressed_bytes);
        let mut reader = CaptureReader {
            src,
            info: FileInfo {
                format: Format::Unknown,
                gzip,
                file_size,
                header: None,
            },
            max_packet: options.max_packet_bytes.min(MAX_BLOCK_BYTES),
            fmt: Fmt::None,
            error: None,
            eof: false,
            counts: Counts {
                sections: 0,
                interfaces: 0,
                packets: 0,
            },
            pending: None,
            new_interfaces: Vec::new(),
            rec_start: 0,
            buf: Vec::new(),
        };
        if let Err(e) = reader.read_file_header() {
            if e.code == ErrorCode::NotACapture {
                reader.info.format = Format::Unknown;
            }
            reader.error = Some(e);
        }
        reader
    }

    pub fn info(&self) -> &FileInfo {
        &self.info
    }

    /// The error that stopped the reader, if one did.
    pub fn error(&self) -> Option<&CaptureError> {
        self.error.as_ref()
    }

    pub fn counts(&self) -> Counts {
        self.counts
    }

    /// The next batch: at most `max_packets` packets and, unless a single
    /// packet is larger, `max_bytes` of data. `max_packets` is clamped to
    /// `1..=MAX_BATCH_PACKETS` and `max_bytes` to `max_packet_bytes..=MAX_BATCH_BYTES`,
    /// so a packet always fits in a batch.
    pub fn next_batch(&mut self, max_packets: u32, max_bytes: u32) -> Batch {
        let packets = usize::try_from(max_packets.clamp(1, MAX_BATCH_PACKETS)).unwrap_or(1);
        let bytes = usize::try_from(max_bytes.max(self.max_packet).min(MAX_BATCH_BYTES))
            .unwrap_or(usize::MAX);
        let mut batch = Batch {
            data: Vec::new(),
            packets: Vec::new(),
            new_interfaces: Vec::new(),
            file_offset: 0,
            end: BatchEnd::More,
        };
        batch.end = self.fill(&mut batch, packets, bytes);
        batch.new_interfaces = std::mem::take(&mut self.new_interfaces);
        batch.file_offset = self.src.file_offset();
        batch
    }

    fn fill(&mut self, batch: &mut Batch, max_packets: usize, max_bytes: usize) -> BatchEnd {
        loop {
            if let Some(e) = &self.error {
                return BatchEnd::Failed(e.clone());
            }
            if self.eof {
                return BatchEnd::Eof;
            }
            if batch.packets.len() >= max_packets {
                return BatchEnd::More;
            }
            let rec = match self.pending.take() {
                Some(r) => r,
                None => match self.read_record() {
                    Ok(Some(r)) => r,
                    Ok(None) => {
                        self.eof = true;
                        return BatchEnd::Eof;
                    }
                    Err(e) => return self.fail(e),
                },
            };
            let len = usize::try_from(rec.caplen).unwrap_or(usize::MAX);
            if !batch.packets.is_empty() && batch.data.len().saturating_add(len) > max_bytes {
                self.pending = Some(rec);
                return BatchEnd::More;
            }
            if batch.data.try_reserve(len).is_err() {
                let e = self.err(ErrorCode::OutOfMemory, "Out of memory building a batch");
                return self.fail(e);
            }
            let Some(bytes) = rec
                .start
                .checked_add(len)
                .and_then(|end| self.buf.get(rec.start..end))
            else {
                let e = self.err(ErrorCode::MalformedBlock, "Packet data outside its block");
                return self.fail(e);
            };
            let data_offset = u32::try_from(batch.data.len()).unwrap_or(u32::MAX);
            batch.data.extend_from_slice(bytes);
            batch.packets.push(PacketMeta {
                packet_index: self.counts.packets,
                section_index: rec.section,
                interface_id: rec.interface,
                captured_len: rec.caplen,
                original_len: rec.origlen,
                timestamp: rec.timestamp,
                data_offset,
            });
            self.counts.packets = self.counts.packets.saturating_add(1);
        }
    }

    fn fail(&mut self, e: CaptureError) -> BatchEnd {
        self.error = Some(e.clone());
        BatchEnd::Failed(e)
    }

    /// An error at the record or block being read.
    fn err(&self, code: ErrorCode, message: impl Into<String>) -> CaptureError {
        CaptureError::new(code, message, self.counts.packets, self.rec_start)
    }

    /// Reads into `buf` until it is full or the stream ends.
    fn read(&mut self, buf: &mut [u8]) -> Result<usize, CaptureError> {
        let (index, offset) = (self.counts.packets, self.rec_start);
        self.src
            .read_full(buf)
            .map_err(|e| e.into_error(index, offset))
    }

    /// Fills `self.buf` with `prefix` and then up to `total - prefix.len()` bytes
    /// from the stream, growing it one `BLOCK_READ_STEP` at a time: a length
    /// that the file does not have costs what arrives, not what was declared.
    /// Returns the bytes read after the prefix; fewer than asked means the
    /// stream ended. A failed allocation is an error.
    fn fill_buf(&mut self, prefix: &[u8], total: usize) -> Result<usize, CaptureError> {
        let (index, offset) = (self.counts.packets, self.rec_start);
        self.buf.clear();
        if self.buf.try_reserve(prefix.len()).is_err() {
            return Err(self.err(ErrorCode::OutOfMemory, "Out of memory reading a block"));
        }
        self.buf.extend_from_slice(prefix);
        let mut got = 0usize;
        while self.buf.len() < total {
            let have = self.buf.len();
            // the next multiple of BLOCK_READ_STEP above `have`, or `total`
            let target = (have | BLOCK_READ_STEP.saturating_sub(1))
                .saturating_add(1)
                .min(total);
            if self.buf.try_reserve(target.saturating_sub(have)).is_err() {
                return Err(self.err(ErrorCode::OutOfMemory, "Out of memory reading a block"));
            }
            self.buf.resize(target, 0);
            let Some(tail) = self.buf.get_mut(have..) else {
                break;
            };
            let asked = tail.len();
            let n = self
                .src
                .read_full(tail)
                .map_err(|e| e.into_error(index, offset))?;
            got = got.saturating_add(n);
            if n < asked {
                self.buf.truncate(have.saturating_add(n));
                break;
            }
        }
        Ok(got)
    }

    /// The packet limits shared by PCAP and PCAPNG.
    fn check_len(&self, caplen: u32, snaplen: u32) -> Result<(), CaptureError> {
        if caplen > self.max_packet {
            return Err(self.err(
                ErrorCode::PacketTooLarge,
                format!(
                    "Captured length {caplen} exceeds the maximum of {} bytes",
                    self.max_packet
                ),
            ));
        }
        if snaplen != 0 && caplen > snaplen {
            return Err(self.err(
                ErrorCode::CapturedAboveSnapLen,
                format!("captured length {caplen} exceeds the snapshot length {snaplen}"),
            ));
        }
        Ok(())
    }

    // ----------------------------------------------------------- file header

    fn read_file_header(&mut self) -> Result<(), CaptureError> {
        let mut magic = [0u8; 4];
        let got = self.read(&mut magic)?;
        if got < 2 {
            return Err(self.err(ErrorCode::NoMagic, "Not a capture file: no magic number"));
        }
        if got < 4 {
            return Err(self.err(ErrorCode::TruncatedFileHeader, "Truncated file header"));
        }
        // The headers are read whole, magic included.
        self.src.unread(&magic);
        if let Some((big, nsec)) = pcap::magic(magic) {
            self.info.format = Format::Pcap;
            return self.read_pcap_header(big, nsec);
        }
        if u32::from_le_bytes(magic) == BLOCK_SHB {
            self.info.format = Format::PcapNg;
            self.fmt = Fmt::Ng(NgState {
                big: false,
                interfaces: Vec::new(),
            });
            return match self.read_block(true)? {
                Some(Blk::Shb) => self.apply_shb(true),
                _ => Err(self.err(ErrorCode::MalformedBlock, "Expected a section header block")),
            };
        }
        Err(self.err(ErrorCode::NotACapture, "Not a PCAP or PCAPNG capture file"))
    }

    fn read_pcap_header(&mut self, big: bool, nsec: bool) -> Result<(), CaptureError> {
        let mut bytes = [0u8; pcap::FILE_HEADER_LEN];
        let got = self.read(&mut bytes)?;
        let header = (got == bytes.len())
            .then(|| FileHeader::parse(&bytes, big, nsec))
            .flatten()
            .ok_or_else(|| self.err(ErrorCode::TruncatedFileHeader, "Truncated file header"))?;
        self.info.header = Some(Header {
            version_major: header.major,
            version_minor: header.minor,
            big_endian: big,
        });
        if !header.supported() {
            return Err(self.err(
                ErrorCode::UnsupportedVersion,
                format!("Unsupported PCAP version {}.{}", header.major, header.minor),
            ));
        }
        self.new_interfaces.push(header.interface());
        self.counts.sections = 1;
        self.counts.interfaces = 1;
        self.fmt = Fmt::Pcap(header);
        Ok(())
    }

    // --------------------------------------------------------------- records

    /// The next packet, or `None` at the end of the file.
    fn read_record(&mut self) -> Result<Option<Rec>, CaptureError> {
        match &self.fmt {
            Fmt::Pcap(h) => {
                let h = *h;
                self.pcap_record(&h)
            }
            Fmt::Ng(_) => self.ng_record(),
            Fmt::None => Ok(None),
        }
    }

    fn pcap_record(&mut self, h: &FileHeader) -> Result<Option<Rec>, CaptureError> {
        self.rec_start = self.src.position();
        let mut bytes = [0u8; pcap::RECORD_HEADER_LEN];
        let got = self.read(&mut bytes)?;
        if got == 0 {
            return Ok(None);
        }
        let Some(r) = (got == bytes.len())
            .then(|| RecordHeader::parse(&bytes, h.big))
            .flatten()
        else {
            return Err(self.err(ErrorCode::TruncatedPacketHeader, "Truncated packet header"));
        };
        self.check_len(r.caplen, h.snaplen)?;
        let want = usize::try_from(r.caplen).unwrap_or(usize::MAX);
        let got = self.fill_buf(&[], want)?;
        if got < want {
            return Err(self.err(
                ErrorCode::TruncatedPacketData,
                format!("Truncated packet data ({got} of {want} bytes)"),
            ));
        }
        let units = h.units();
        let timestamp = u64::from(r.ts_sec)
            .checked_mul(units)
            .and_then(|t| t.checked_add(u64::from(r.ts_frac)))
            .and_then(|ticks| time::timestamp(ticks, units, 0))
            .ok_or_else(|| self.err(ErrorCode::MalformedBlock, "Timestamp out of range"))?;
        Ok(Some(Rec {
            section: 0,
            interface: 0,
            caplen: r.caplen,
            origlen: r.origlen,
            timestamp: Some(timestamp),
            start: 0,
        }))
    }

    fn ng_record(&mut self) -> Result<Option<Rec>, CaptureError> {
        loop {
            let Some(block) = self.read_block(false)? else {
                return Ok(None);
            };
            match block {
                Blk::Other => {}
                Blk::Shb => self.apply_shb(false)?,
                Blk::Idb => self.apply_idb()?,
                Blk::Epb => return self.epb().map(Some),
                Blk::Spb => return self.spb().map(Some),
            }
        }
    }

    /// Reads the next PCAPNG block. The SHB, IDB, EPB and SPB bodies are left in
    /// `buf`; any other block is skipped. `first` is the section header that
    /// starts the file, whose errors are file header errors.
    fn read_block(&mut self, first: bool) -> Result<Option<Blk>, CaptureError> {
        self.rec_start = self.src.position();
        let mut big = matches!(&self.fmt, Fmt::Ng(s) if s.big);
        let mut head = [0u8; 8];
        let got = self.read(&mut head)?;
        if got == 0 && !first {
            return Ok(None);
        }
        if got < head.len() {
            let code = if first {
                ErrorCode::TruncatedFileHeader
            } else {
                ErrorCode::TruncatedPacketHeader
            };
            let msg = if first {
                "Truncated file header"
            } else {
                "Truncated packet header"
            };
            return Err(self.err(code, msg));
        }
        let is_shb = get_u32(&head, 0, false) == Some(BLOCK_SHB);
        // A section header says its own byte order, after its length.
        let mut bom = [0u8; 4];
        let mut bom_len = 0usize;
        if is_shb {
            if self.read(&mut bom)? < bom.len() {
                return Err(if first {
                    self.err(ErrorCode::TruncatedFileHeader, "Truncated file header")
                } else {
                    self.err(
                        ErrorCode::TruncatedPacketData,
                        "Truncated section header block",
                    )
                });
            }
            big = pcapng::byte_order(bom).ok_or_else(|| {
                if first {
                    self.err(ErrorCode::NotACapture, "Not a PCAPNG capture file")
                } else {
                    self.err(ErrorCode::MalformedBlock, "Invalid byte-order magic")
                }
            })?;
            if let Fmt::Ng(s) = &mut self.fmt {
                s.big = big;
            }
            bom_len = bom.len();
        }
        let btype = if is_shb {
            BLOCK_SHB
        } else {
            get_u32(&head, 0, big).unwrap_or(0)
        };
        let len = get_u32(&head, 4, big).unwrap_or(0);
        if len < 12 || len.checked_rem(4) != Some(0) || len > MAX_BLOCK_BYTES {
            return Err(self.err(
                ErrorCode::MalformedBlock,
                format!("Invalid block length {len}"),
            ));
        }
        // Bytes after the 8 of the head: what is left of the body and the
        // trailing length, minus the byte-order magic already read.
        let total = usize::try_from(len).unwrap_or(0).saturating_sub(8);
        let truncated = |me: &CaptureReader, read: usize| {
            let code = if first {
                ErrorCode::TruncatedFileHeader
            } else {
                ErrorCode::TruncatedPacketData
            };
            let so_far = read.saturating_add(8).saturating_add(bom_len);
            if first {
                return me.err(code, "Truncated file header");
            }
            me.err(
                code,
                format!("Truncated packet data ({so_far} of {len} bytes)"),
            )
        };
        let mismatch = |me: &CaptureReader| {
            me.err(
                ErrorCode::MalformedBlock,
                "Block length differs from its trailing length",
            )
        };
        let kind = match btype {
            BLOCK_SHB => Some(Blk::Shb),
            BLOCK_IDB => Some(Blk::Idb),
            BLOCK_EPB => Some(Blk::Epb),
            BLOCK_SPB => Some(Blk::Spb),
            _ => None,
        };
        let Some(kind) = kind else {
            // Skipped without keeping it, but its trailing length is checked.
            let body = u64::try_from(total.saturating_sub(4)).unwrap_or(0);
            let (index, offset) = (self.counts.packets, self.rec_start);
            let skipped = self
                .src
                .skip(body)
                .map_err(|e| e.into_error(index, offset))?;
            let mut trailer = [0u8; 4];
            let got = self.read(&mut trailer)?;
            if skipped < body || got < trailer.len() {
                let read = usize::try_from(skipped).unwrap_or(0).saturating_add(got);
                return Err(truncated(self, read));
            }
            if get_u32(&trailer, 0, big) != Some(len) {
                return Err(mismatch(self));
            }
            return Ok(Some(Blk::Other));
        };
        let got = self.fill_buf(bom.get(..bom_len).unwrap_or(&[]), total)?;
        if got < total.saturating_sub(bom_len) {
            return Err(truncated(self, got));
        }
        let body_len = total.saturating_sub(4);
        if get_u32(&self.buf, body_len, big) != Some(len) {
            return Err(mismatch(self));
        }
        self.buf.truncate(body_len);
        Ok(Some(kind))
    }

    /// A section header block is in `buf`: check it and start the section.
    fn apply_shb(&mut self, first: bool) -> Result<(), CaptureError> {
        let big = matches!(&self.fmt, Fmt::Ng(s) if s.big);
        let (major, minor) = pcapng::parse_shb(&self.buf, big)
            .ok_or_else(|| self.err(ErrorCode::MalformedBlock, "Section header block too short"))?;
        if first {
            self.info.header = Some(Header {
                version_major: major,
                version_minor: minor,
                big_endian: big,
            });
        }
        if major != 1 {
            return Err(self.err(
                ErrorCode::UnsupportedVersion,
                format!("Unsupported PCAPNG version {major}.{minor}"),
            ));
        }
        if let Fmt::Ng(s) = &mut self.fmt {
            s.interfaces.clear();
        }
        self.counts.sections = self.counts.sections.saturating_add(1);
        Ok(())
    }

    /// An interface description block is in `buf`: add the interface.
    fn apply_idb(&mut self) -> Result<(), CaptureError> {
        let Fmt::Ng(state) = &self.fmt else {
            return Ok(());
        };
        if self.counts.interfaces >= MAX_INTERFACES {
            return Err(self.err(
                ErrorCode::MalformedBlock,
                format!("Too many interfaces (limit {MAX_INTERFACES})"),
            ));
        }
        let section = self.counts.sections.saturating_sub(1);
        let id = u32::try_from(state.interfaces.len()).unwrap_or(u32::MAX);
        let iface = pcapng::parse_idb(&self.buf, state.big, section, id)
            .map_err(|m| self.err(ErrorCode::MalformedBlock, m))?;
        if self.new_interfaces.try_reserve(1).is_err() {
            return Err(self.err(ErrorCode::OutOfMemory, "Out of memory adding an interface"));
        }
        if let Fmt::Ng(state) = &mut self.fmt {
            if state.interfaces.try_reserve(1).is_err() {
                let e = self.err(ErrorCode::OutOfMemory, "Out of memory adding an interface");
                return Err(e);
            }
            state.interfaces.push(iface.clone());
        }
        self.new_interfaces.push(iface);
        self.counts.interfaces = self.counts.interfaces.saturating_add(1);
        Ok(())
    }

    /// An enhanced packet block is in `buf`.
    fn epb(&self) -> Result<Rec, CaptureError> {
        let Fmt::Ng(state) = &self.fmt else {
            return Err(self.err(ErrorCode::MalformedBlock, "Not a PCAPNG capture"));
        };
        let malformed = |m: &str| self.err(ErrorCode::MalformedBlock, m);
        let b = pcapng::parse_epb(&self.buf, state.big)
            .ok_or_else(|| malformed("Enhanced packet block too short"))?;
        let iface = usize::try_from(b.interface_id)
            .ok()
            .and_then(|i| state.interfaces.get(i))
            .ok_or_else(|| {
                self.err(
                    ErrorCode::MalformedBlock,
                    format!("Unknown interface {}", b.interface_id),
                )
            })?;
        let room = self.buf.len().saturating_sub(pcapng::EPB_FIXED_LEN);
        if usize::try_from(b.caplen).map_or(true, |c| c > room) {
            return Err(malformed("Captured length exceeds the block"));
        }
        self.check_len(b.caplen, iface.snaplen)?;
        let timestamp = time::units(iface.ts_base, iface.ts_exponent)
            .and_then(|u| time::timestamp(b.ticks, u, iface.ts_offset_seconds))
            .ok_or_else(|| malformed("Timestamp out of range"))?;
        Ok(Rec {
            section: self.counts.sections.saturating_sub(1),
            interface: b.interface_id,
            caplen: b.caplen,
            origlen: b.origlen,
            timestamp: Some(timestamp),
            start: pcapng::EPB_FIXED_LEN,
        })
    }

    /// A simple packet block is in `buf`; it belongs to interface 0.
    fn spb(&self) -> Result<Rec, CaptureError> {
        let Fmt::Ng(state) = &self.fmt else {
            return Err(self.err(ErrorCode::MalformedBlock, "Not a PCAPNG capture"));
        };
        let malformed = |m: &str| self.err(ErrorCode::MalformedBlock, m);
        let iface = state
            .interfaces
            .first()
            .ok_or_else(|| malformed("Simple packet block without an interface"))?;
        let origlen = get_u32(&self.buf, 0, state.big)
            .ok_or_else(|| malformed("Simple packet block too short"))?;
        let room = self.buf.len().saturating_sub(pcapng::SPB_FIXED_LEN);
        let mut caplen = origlen.min(u32::try_from(room).unwrap_or(u32::MAX));
        if iface.snaplen != 0 {
            caplen = caplen.min(iface.snaplen);
        }
        self.check_len(caplen, 0)?;
        Ok(Rec {
            section: self.counts.sections.saturating_sub(1),
            interface: 0,
            caplen,
            origlen,
            timestamp: None,
            start: pcapng::SPB_FIXED_LEN,
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A section header block, then a block that declares 16 121 876 bytes of
    /// which the file has 28: the shape of the slowest input the fuzzer found.
    fn huge_declared_block() -> Vec<u8> {
        let mut bytes = Vec::new();
        bytes.extend_from_slice(&0x0A0D_0D0Au32.to_le_bytes());
        bytes.extend_from_slice(&28u32.to_le_bytes());
        bytes.extend_from_slice(&0x1A2B_3C4Du32.to_le_bytes());
        bytes.extend_from_slice(&1u16.to_le_bytes());
        bytes.extend_from_slice(&0u16.to_le_bytes());
        bytes.extend_from_slice(&(-1i64).to_le_bytes());
        bytes.extend_from_slice(&28u32.to_le_bytes());
        bytes.extend_from_slice(&6u32.to_le_bytes());
        bytes.extend_from_slice(&16_121_876u32.to_le_bytes());
        bytes.extend_from_slice(&[0u8; 28]);
        bytes
    }

    #[test]
    fn short_file_with_huge_declared_block_allocates_little() {
        let bytes = huge_declared_block();
        assert_eq!(bytes.len(), 64);
        let mut reader = CaptureReader::from_bytes(bytes, OpenOptions::default());
        let batch = reader.next_batch(10, 0);
        let BatchEnd::Failed(e) = &batch.end else {
            panic!("expected a failure, got {:?}", batch.end);
        };
        assert_eq!(e.code, ErrorCode::TruncatedPacketData);
        assert_eq!(e.message, "Truncated packet data (36 of 16121876 bytes)");
        assert_eq!((e.packet_index, e.byte_offset), (0, 28));
        assert!(
            reader.buf.capacity() <= 1 << 20,
            "reserved {} bytes for a 64-byte file",
            reader.buf.capacity()
        );
    }
}
