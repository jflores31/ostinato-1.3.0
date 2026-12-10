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

//! The fixed fields of the PCAPNG blocks the reader uses, and the options of
//! the Interface Description Block.

use crate::model::{Interface, MAX_INTERFACE_NAME_BYTES};
use crate::source::{get_i64, get_u16, get_u32};
use crate::time;

pub(crate) const BLOCK_SHB: u32 = 0x0A0D_0D0A;
pub(crate) const BLOCK_IDB: u32 = 1;
pub(crate) const BLOCK_SPB: u32 = 3;
pub(crate) const BLOCK_EPB: u32 = 6;

/// Fixed part of an Enhanced Packet Block body, before the data.
pub(crate) const EPB_FIXED_LEN: usize = 20;
/// Fixed part of a Simple Packet Block body, before the data.
pub(crate) const SPB_FIXED_LEN: usize = 4;

const BYTE_ORDER_MAGIC: u32 = 0x1A2B_3C4D;
const OPT_IF_NAME: u16 = 2;
const OPT_IF_TSRESOL: u16 = 9;
const OPT_IF_FCSLEN: u16 = 13;
const OPT_IF_TSOFFSET: u16 = 14;

const BAD_OPTION: &str = "Option runs past the end of the block";

/// Byte order of a section (`true` is big endian) from its byte-order magic.
pub(crate) fn byte_order(bom: [u8; 4]) -> Option<bool> {
    if u32::from_le_bytes(bom) == BYTE_ORDER_MAGIC {
        Some(false)
    } else if u32::from_be_bytes(bom) == BYTE_ORDER_MAGIC {
        Some(true)
    } else {
        None
    }
}

/// `(major, minor)` from a Section Header Block body (which starts with the
/// byte-order magic); `None` if the body is under 16 bytes.
pub(crate) fn parse_shb(body: &[u8], big: bool) -> Option<(u16, u16)> {
    if body.len() < 16 {
        return None;
    }
    Some((get_u16(body, 4, big)?, get_u16(body, 6, big)?))
}

/// Reads an Interface Description Block body: the fixed fields and the options
/// it knows (name, time resolution, FCS length, time offset).
pub(crate) fn parse_idb(
    body: &[u8],
    big: bool,
    section_index: u32,
    interface_id: u32,
) -> Result<Interface, &'static str> {
    let (Some(link), Some(snaplen)) = (get_u16(body, 0, big), get_u32(body, 4, big)) else {
        return Err("Interface description block too short");
    };
    let mut iface = Interface {
        section_index,
        interface_id,
        link_type: u32::from(link),
        snaplen,
        ts_base: 10,
        ts_exponent: 6,
        ts_offset_seconds: 0,
        fcs_len: None,
        name: String::new(),
    };
    let mut pos = 8usize;
    while pos < body.len() {
        let code = get_u16(body, pos, big).ok_or(BAD_OPTION)?;
        if code == 0 {
            break;
        }
        let len_at = pos.checked_add(2).ok_or(BAD_OPTION)?;
        let len = usize::from(get_u16(body, len_at, big).ok_or(BAD_OPTION)?);
        let start = pos.checked_add(4).ok_or(BAD_OPTION)?;
        let end = start.checked_add(len).ok_or(BAD_OPTION)?;
        let value = body.get(start..end).ok_or(BAD_OPTION)?;
        match code {
            OPT_IF_NAME => {
                // A cut character at the end becomes U+FFFD.
                let kept = value.get(..MAX_INTERFACE_NAME_BYTES).unwrap_or(value);
                iface.name = String::from_utf8_lossy(kept).into_owned();
            }
            OPT_IF_TSRESOL => {
                if let Some(&v) = value.first() {
                    let (base, exponent) =
                        time::resolution(v).ok_or("Unsupported if_tsresol value")?;
                    iface.ts_base = base;
                    iface.ts_exponent = exponent;
                }
            }
            OPT_IF_FCSLEN => iface.fcs_len = value.first().copied(),
            OPT_IF_TSOFFSET if value.len() == 8 => {
                iface.ts_offset_seconds = get_i64(value, 0, big).ok_or(BAD_OPTION)?;
            }
            _ => {}
        }
        // Values are padded to a multiple of 4 bytes.
        pos = end.checked_add(3).ok_or(BAD_OPTION)? & !3;
    }
    Ok(iface)
}

pub(crate) struct EpbHeader {
    pub interface_id: u32,
    pub ticks: u64,
    pub caplen: u32,
    pub origlen: u32,
}

/// The fixed fields of an Enhanced Packet Block body; `None` if it is under 20 bytes.
pub(crate) fn parse_epb(body: &[u8], big: bool) -> Option<EpbHeader> {
    let high = u64::from(get_u32(body, 4, big)?);
    let low = u64::from(get_u32(body, 8, big)?);
    Some(EpbHeader {
        interface_id: get_u32(body, 0, big)?,
        ticks: (high << 32) | low,
        caplen: get_u32(body, 12, big)?,
        origlen: get_u32(body, 16, big)?,
    })
}
