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

use std::fmt;

/// Why a read or a write stopped. The names are the ones of the corpus `.expect` files.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ErrorCode {
    Io,
    NoMagic,
    TruncatedFileHeader,
    NotACapture,
    UnsupportedVersion,
    TruncatedPacketHeader,
    TruncatedPacketData,
    PacketTooLarge,
    CapturedAboveSnapLen,
    MalformedBlock,
    DecompressedLimit,
    CorruptCompressed,
    OutOfMemory,
    /// A packet given to the writer that cannot be written, or an unknown format.
    InvalidExportPacket,
}

/// An error of the capture, with where it happened.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct CaptureError {
    pub code: ErrorCode,
    pub message: String,
    /// Valid packets read before the error.
    pub packet_index: u64,
    /// Start of the record or block, in the decompressed stream.
    pub byte_offset: u64,
}

impl CaptureError {
    pub(crate) fn new(
        code: ErrorCode,
        message: impl Into<String>,
        packet_index: u64,
        byte_offset: u64,
    ) -> CaptureError {
        CaptureError {
            code,
            message: message.into(),
            packet_index,
            byte_offset,
        }
    }
}

impl fmt::Display for CaptureError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.message)
    }
}

impl std::error::Error for CaptureError {}
