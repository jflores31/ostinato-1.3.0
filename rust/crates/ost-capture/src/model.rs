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

use crate::error::CaptureError;

/// Default `OpenOptions::max_packet_bytes`: `kMaxImportSnapLen` of the C++ importer.
pub const DEFAULT_MAX_PACKET_BYTES: u32 = 262_144;
/// Default `OpenOptions::max_decompressed_bytes`.
pub const DEFAULT_MAX_DECOMPRESSED_BYTES: u64 = 4 << 30;
/// Largest PCAPNG block accepted (and the ceiling of `max_packet_bytes`).
pub const MAX_BLOCK_BYTES: u32 = 16 << 20;
/// Most interfaces in a whole file (all its sections together).
pub const MAX_INTERFACES: u32 = 65_536;
/// Longest `Interface::name` kept, in bytes; the rest of `if_name` is dropped.
pub const MAX_INTERFACE_NAME_BYTES: usize = 256;
/// Most packets in a batch.
pub const MAX_BATCH_PACKETS: u32 = 65_536;
/// Most packet bytes in a batch.
pub const MAX_BATCH_BYTES: u32 = 64 << 20;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct OpenOptions {
    /// Largest captured length of a packet; clamped to `MAX_BLOCK_BYTES`.
    pub max_packet_bytes: u32,
    /// Most bytes a gzip file may expand to (not applied to plain files).
    pub max_decompressed_bytes: u64,
}

impl Default for OpenOptions {
    fn default() -> OpenOptions {
        OpenOptions {
            max_packet_bytes: DEFAULT_MAX_PACKET_BYTES,
            max_decompressed_bytes: DEFAULT_MAX_DECOMPRESSED_BYTES,
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Format {
    Unknown,
    Pcap,
    PcapNg,
}

/// Version and byte order of the PCAP file header or of the first PCAPNG section.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Header {
    pub version_major: u16,
    pub version_minor: u16,
    pub big_endian: bool,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct FileInfo {
    pub format: Format,
    pub gzip: bool,
    /// Size on disk (the length with `from_bytes`).
    pub file_size: u64,
    pub header: Option<Header>,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Interface {
    pub section_index: u32,
    pub interface_id: u32,
    /// Raw link type (in PCAP the whole `network` field).
    pub link_type: u32,
    pub snaplen: u32,
    /// One tick is `ts_base ^ -ts_exponent` seconds: base 10 or 2.
    pub ts_base: u8,
    pub ts_exponent: u8,
    pub ts_offset_seconds: i64,
    /// FCS length in bytes, if declared.
    pub fcs_len: Option<u8>,
    pub name: String,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Timestamp {
    /// The raw tick count.
    pub ticks: u64,
    /// `ticks / units + offset`.
    pub seconds: i64,
    /// `(ticks % units) * 10^9 / units`, truncated; always below 10^9.
    pub nanos: u32,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct PacketMeta {
    /// Counts from 0 in the whole file.
    pub packet_index: u64,
    pub section_index: u32,
    pub interface_id: u32,
    pub captured_len: u32,
    pub original_len: u32,
    /// `None` for a Simple Packet Block.
    pub timestamp: Option<Timestamp>,
    /// Where the packet starts in `Batch::data`.
    pub data_offset: u32,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum BatchEnd {
    /// There is more to read.
    More,
    Eof,
    Failed(CaptureError),
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Batch {
    /// The packets' bytes, one after the other.
    pub data: Vec<u8>,
    pub packets: Vec<PacketMeta>,
    /// Interfaces read while producing this batch, in order.
    pub new_interfaces: Vec<Interface>,
    /// Bytes of the file (the compressed ones for gzip) consumed so far.
    pub file_offset: u64,
    pub end: BatchEnd,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Counts {
    pub sections: u32,
    pub interfaces: u32,
    pub packets: u64,
}
