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

//! The classic PCAP file header and record header.

use crate::model::Interface;
use crate::source::{get_u16, get_u32};

pub(crate) const FILE_HEADER_LEN: usize = 24;
pub(crate) const RECORD_HEADER_LEN: usize = 16;

const MAGIC_USEC: u32 = 0xA1B2_C3D4;
const MAGIC_NSEC: u32 = 0xA1B2_3C4D;
/// `network` bit that says the FCS length is in bits 29-31.
const FCS_PRESENT: u32 = 0x1000_0000;

/// `(big_endian, nanoseconds)` of a magic number, in either byte order.
pub(crate) fn magic(m: [u8; 4]) -> Option<(bool, bool)> {
    match (u32::from_le_bytes(m), u32::from_be_bytes(m)) {
        (MAGIC_USEC, _) => Some((false, false)),
        (MAGIC_NSEC, _) => Some((false, true)),
        (_, MAGIC_USEC) => Some((true, false)),
        (_, MAGIC_NSEC) => Some((true, true)),
        _ => None,
    }
}

#[derive(Clone, Copy)]
pub(crate) struct FileHeader {
    pub big: bool,
    pub nsec: bool,
    pub major: u16,
    pub minor: u16,
    pub snaplen: u32,
    pub network: u32,
}

impl FileHeader {
    /// `bytes` is the whole 24-byte header; `None` if it is shorter.
    pub(crate) fn parse(bytes: &[u8], big: bool, nsec: bool) -> Option<FileHeader> {
        Some(FileHeader {
            big,
            nsec,
            major: get_u16(bytes, 4, big)?,
            minor: get_u16(bytes, 6, big)?,
            snaplen: get_u32(bytes, 16, big)?,
            network: get_u32(bytes, 20, big)?,
        })
    }

    pub(crate) fn supported(&self) -> bool {
        self.major == 2 && self.minor == 4
    }

    /// Ticks per second.
    pub(crate) fn units(&self) -> u64 {
        if self.nsec { 1_000_000_000 } else { 1_000_000 }
    }

    /// PCAP has one interface; this is it (section 0, id 0).
    pub(crate) fn interface(&self) -> Interface {
        let fcs_len = (self.network & FCS_PRESENT != 0).then(|| {
            u8::try_from(self.network >> 29)
                .unwrap_or(0)
                .saturating_mul(2)
        });
        Interface {
            section_index: 0,
            interface_id: 0,
            link_type: self.network,
            snaplen: self.snaplen,
            ts_base: 10,
            ts_exponent: if self.nsec { 9 } else { 6 },
            ts_offset_seconds: 0,
            fcs_len,
            name: String::new(),
        }
    }
}

pub(crate) struct RecordHeader {
    pub ts_sec: u32,
    pub ts_frac: u32,
    pub caplen: u32,
    pub origlen: u32,
}

impl RecordHeader {
    pub(crate) fn parse(bytes: &[u8], big: bool) -> Option<RecordHeader> {
        Some(RecordHeader {
            ts_sec: get_u32(bytes, 0, big)?,
            ts_frac: get_u32(bytes, 4, big)?,
            caplen: get_u32(bytes, 8, big)?,
            origlen: get_u32(bytes, 12, big)?,
        })
    }
}
