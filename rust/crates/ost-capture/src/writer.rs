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

//! `CaptureWriter`: writes packets as a PCAP (nanosecond timestamps) or a
//! PCAPNG file, always in big endian, one interface, no comments or options
//! beyond `if_tsresol`. Every write is checked, and the first error is kept: it
//! is what every later call returns.

use std::fs::File;
use std::io::{BufWriter, Write};
use std::path::Path;

use crate::error::{CaptureError, ErrorCode};
use crate::model::{DEFAULT_MAX_PACKET_BYTES, Format};

/// Nanosecond PCAP, written big endian.
const PCAP_MAGIC_NSEC: u32 = 0xA1B2_3C4D;
const PCAP_VERSION: (u16, u16) = (2, 4);

const BLOCK_SHB: u32 = 0x0A0D_0D0A;
const BLOCK_IDB: u32 = 1;
const BLOCK_EPB: u32 = 6;
const BYTE_ORDER_MAGIC: u32 = 0x1A2B_3C4D;
const OPT_IF_TSRESOL: u16 = 9;
/// `if_tsresol`: ticks of 10^-9 s.
const TSRESOL_NANOS: u8 = 9;
/// Block bytes other than the packet data of an Enhanced Packet Block: type,
/// length, 5 fixed words and the trailing length.
const EPB_OVERHEAD: u32 = 32;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct WriterOptions {
    /// `Pcap` or `PcapNg`; `Unknown` is refused.
    pub format: Format,
    pub link_type: u32,
    /// Declared in the file header; 0 means no limit.
    pub snaplen: u32,
}

pub struct CaptureWriter<W: Write> {
    out: W,
    format: Format,
    snaplen: u32,
    packets: u64,
    /// Bytes handed to `out`.
    written: u64,
    /// The first error: every later call returns it.
    error: Option<CaptureError>,
    /// What goes before and after the data of a packet, reused.
    head: Vec<u8>,
    tail: Vec<u8>,
}

impl CaptureWriter<BufWriter<File>> {
    /// Creates (or truncates) `path` and writes the file header.
    pub fn create(path: &Path, options: WriterOptions) -> Result<Self, CaptureError> {
        // refuse bad options before the file is created (and truncated)
        file_header(options)?;
        let file = File::create(path).map_err(|e| {
            CaptureError::new(ErrorCode::Io, format!("Cannot create the file: {e}"), 0, 0)
        })?;
        CaptureWriter::new(BufWriter::with_capacity(1 << 16, file), options)
    }
}

impl<W: Write> CaptureWriter<W> {
    /// Writes the file header to `out`.
    pub fn new(out: W, options: WriterOptions) -> Result<Self, CaptureError> {
        let header = file_header(options)?;
        let mut writer = CaptureWriter {
            out,
            format: options.format,
            snaplen: options.snaplen,
            packets: 0,
            written: 0,
            error: None,
            head: Vec::with_capacity(32),
            tail: Vec::with_capacity(8),
        };
        writer.put(&header)?;
        Ok(writer)
    }

    /// Writes one packet. `original_len` is not checked.
    pub fn write_packet(
        &mut self,
        seconds: i64,
        nanos: u32,
        original_len: u32,
        data: &[u8],
    ) -> Result<(), CaptureError> {
        if let Some(e) = &self.error {
            return Err(e.clone());
        }
        let result = self.write_checked(seconds, nanos, original_len, data);
        if let Err(e) = &result {
            self.error = Some(e.clone());
        }
        result
    }

    /// Flushes and gives `out` back. Fails with the first error, if any.
    pub fn finish(mut self) -> Result<W, CaptureError> {
        if let Some(e) = self.error.take() {
            return Err(e);
        }
        self.out.flush().map_err(|e| self.io_error(&e))?;
        Ok(self.out)
    }

    fn write_checked(
        &mut self,
        seconds: i64,
        nanos: u32,
        original_len: u32,
        data: &[u8],
    ) -> Result<(), CaptureError> {
        let len = u32::try_from(data.len())
            .map_err(|_| self.invalid(format!("Packet of {} bytes is too large", data.len())))?;
        if len > DEFAULT_MAX_PACKET_BYTES {
            return Err(self.invalid(format!(
                "Packet of {len} bytes exceeds the maximum of {DEFAULT_MAX_PACKET_BYTES} bytes"
            )));
        }
        if self.snaplen != 0 && len > self.snaplen {
            return Err(self.invalid(format!(
                "Packet of {len} bytes exceeds the snapshot length {}",
                self.snaplen
            )));
        }
        if seconds < 0 {
            return Err(self.invalid(format!("Negative timestamp ({seconds} s)")));
        }
        if nanos >= 1_000_000_000 {
            return Err(self.invalid(format!("Timestamp nanoseconds {nanos} are not below 10^9")));
        }

        self.head.clear();
        self.tail.clear();
        match self.format {
            Format::PcapNg => self.epb(seconds, nanos, original_len, len)?,
            _ => self.record(seconds, nanos, original_len, len)?,
        }
        let head = std::mem::take(&mut self.head);
        let tail = std::mem::take(&mut self.tail);
        let result = self
            .put(&head)
            .and_then(|()| self.put(data))
            .and_then(|()| self.put(&tail));
        self.head = head;
        self.tail = tail;
        result?;
        self.packets = self.packets.saturating_add(1);
        Ok(())
    }

    /// The PCAP record header into `head`; nothing after the data.
    fn record(
        &mut self,
        seconds: i64,
        nanos: u32,
        original_len: u32,
        len: u32,
    ) -> Result<(), CaptureError> {
        let sec = u32::try_from(seconds).map_err(|_| {
            self.invalid(format!("Timestamp {seconds} s does not fit a PCAP record"))
        })?;
        for word in [sec, nanos, len, original_len] {
            self.head.extend_from_slice(&word.to_be_bytes());
        }
        Ok(())
    }

    /// The head of an Enhanced Packet Block into `head`; the padding of the data
    /// and the trailing length into `tail`.
    fn epb(
        &mut self,
        seconds: i64,
        nanos: u32,
        original_len: u32,
        len: u32,
    ) -> Result<(), CaptureError> {
        let ticks = u64::try_from(seconds)
            .ok()
            .and_then(|s| s.checked_mul(1_000_000_000))
            .and_then(|t| t.checked_add(u64::from(nanos)))
            .ok_or_else(|| {
                self.invalid(format!(
                    "Timestamp {seconds} s does not fit 64 bits of nanoseconds"
                ))
            })?;
        let padded = len.checked_add(3).map(|n| n & !3);
        let total = padded.and_then(|p| p.checked_add(EPB_OVERHEAD));
        let (Some(padded), Some(total)) = (padded, total) else {
            return Err(self.invalid("Packet length is too large".to_string()));
        };
        let high = u32::try_from(ticks >> 32).unwrap_or(u32::MAX);
        let low = u32::try_from(ticks & 0xFFFF_FFFF).unwrap_or(u32::MAX);
        for word in [BLOCK_EPB, total, 0, high, low, len, original_len] {
            self.head.extend_from_slice(&word.to_be_bytes());
        }
        let padding = usize::try_from(padded.saturating_sub(len)).unwrap_or(0);
        self.tail.resize(padding, 0);
        self.tail.extend_from_slice(&total.to_be_bytes());
        Ok(())
    }

    /// Hands `bytes` to `out`; a failure is kept as the writer's error.
    fn put(&mut self, bytes: &[u8]) -> Result<(), CaptureError> {
        match self.out.write_all(bytes) {
            Ok(()) => {
                self.written = self
                    .written
                    .saturating_add(u64::try_from(bytes.len()).unwrap_or(u64::MAX));
                Ok(())
            }
            Err(e) => {
                let error = self.io_error(&e);
                self.error = Some(error.clone());
                Err(error)
            }
        }
    }

    fn io_error(&self, e: &std::io::Error) -> CaptureError {
        CaptureError::new(
            ErrorCode::Io,
            format!("Cannot write the file: {e}"),
            self.packets,
            self.written,
        )
    }

    fn invalid(&self, message: String) -> CaptureError {
        CaptureError::new(
            ErrorCode::InvalidExportPacket,
            message,
            self.packets,
            self.written,
        )
    }
}

/// The bytes of the file header; the one place that validates the options.
fn file_header(options: WriterOptions) -> Result<Vec<u8>, CaptureError> {
    match options.format {
        Format::Pcap => Ok(pcap_header(options)),
        Format::PcapNg => pcapng_header(options),
        Format::Unknown => Err(CaptureError::new(
            ErrorCode::InvalidExportPacket,
            "Unknown export format",
            0,
            0,
        )),
    }
}

fn pcap_header(options: WriterOptions) -> Vec<u8> {
    let mut out = Vec::with_capacity(24);
    out.extend_from_slice(&PCAP_MAGIC_NSEC.to_be_bytes());
    out.extend_from_slice(&PCAP_VERSION.0.to_be_bytes());
    out.extend_from_slice(&PCAP_VERSION.1.to_be_bytes());
    // thisZone and sigfigs
    out.extend_from_slice(&[0u8; 8]);
    out.extend_from_slice(&options.snaplen.to_be_bytes());
    out.extend_from_slice(&options.link_type.to_be_bytes());
    out
}

/// The Section Header Block and the Interface Description Block.
fn pcapng_header(options: WriterOptions) -> Result<Vec<u8>, CaptureError> {
    let link_type = u16::try_from(options.link_type).map_err(|_| {
        CaptureError::new(
            ErrorCode::InvalidExportPacket,
            format!(
                "Link type {} does not fit a PCAPNG interface",
                options.link_type
            ),
            0,
            0,
        )
    })?;
    let mut out = Vec::with_capacity(60);
    // SHB: 28 bytes, version 1.0, section length -1 (not known), no options
    out.extend_from_slice(&BLOCK_SHB.to_be_bytes());
    out.extend_from_slice(&28u32.to_be_bytes());
    out.extend_from_slice(&BYTE_ORDER_MAGIC.to_be_bytes());
    out.extend_from_slice(&1u16.to_be_bytes());
    out.extend_from_slice(&0u16.to_be_bytes());
    out.extend_from_slice(&(-1i64).to_be_bytes());
    out.extend_from_slice(&28u32.to_be_bytes());
    // IDB: 32 bytes; if_tsresol (padded to 4) and opt_endofopt
    out.extend_from_slice(&BLOCK_IDB.to_be_bytes());
    out.extend_from_slice(&32u32.to_be_bytes());
    out.extend_from_slice(&link_type.to_be_bytes());
    out.extend_from_slice(&0u16.to_be_bytes());
    out.extend_from_slice(&options.snaplen.to_be_bytes());
    out.extend_from_slice(&OPT_IF_TSRESOL.to_be_bytes());
    out.extend_from_slice(&1u16.to_be_bytes());
    out.extend_from_slice(&[TSRESOL_NANOS, 0, 0, 0]);
    out.extend_from_slice(&[0u8; 4]);
    out.extend_from_slice(&32u32.to_be_bytes());
    Ok(out)
}
