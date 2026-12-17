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

//! Reader of PCAP and PCAPNG captures, plain or gzip-compressed, that hands the
//! packets out in bounded batches. It never trusts the file: every length is
//! checked before it is used to allocate or to slice, and the size of a packet,
//! of a block, of a batch and of the decompressed data are all limited.
//! `CaptureWriter` writes PCAP and PCAPNG, checking every packet and every write.

#![forbid(unsafe_code)]

mod error;
mod model;
mod pcap;
mod pcapng;
mod reader;
mod source;
mod time;
mod writer;

pub use error::{CaptureError, ErrorCode};
pub use model::{
    Batch, BatchEnd, Counts, DEFAULT_MAX_DECOMPRESSED_BYTES, DEFAULT_MAX_PACKET_BYTES, FileInfo,
    Format, Header, Interface, MAX_BATCH_BYTES, MAX_BATCH_PACKETS, MAX_BLOCK_BYTES,
    MAX_INTERFACE_NAME_BYTES, MAX_INTERFACES, OpenOptions, PacketMeta, Timestamp,
};
pub use reader::CaptureReader;
pub use writer::{CaptureWriter, WriterOptions};
