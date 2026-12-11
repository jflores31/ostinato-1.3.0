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

//! The byte stream under the reader: a file or memory, optionally gzip,
//! with the decompression limit, short-read handling and a small push-back.

use std::fmt;
use std::io::{self, BufRead, BufReader, Read};

use flate2::bufread::MultiGzDecoder;

use crate::error::{CaptureError, ErrorCode};

fn array<const N: usize>(b: &[u8], off: usize) -> Option<[u8; N]> {
    b.get(off..off.checked_add(N)?)?.try_into().ok()
}

pub(crate) fn get_u16(b: &[u8], off: usize, big: bool) -> Option<u16> {
    let a = array::<2>(b, off)?;
    Some(if big {
        u16::from_be_bytes(a)
    } else {
        u16::from_le_bytes(a)
    })
}

pub(crate) fn get_u32(b: &[u8], off: usize, big: bool) -> Option<u32> {
    let a = array::<4>(b, off)?;
    Some(if big {
        u32::from_be_bytes(a)
    } else {
        u32::from_le_bytes(a)
    })
}

pub(crate) fn get_i64(b: &[u8], off: usize, big: bool) -> Option<i64> {
    let a = array::<8>(b, off)?;
    Some(if big {
        i64::from_be_bytes(a)
    } else {
        i64::from_le_bytes(a)
    })
}

/// Counts the bytes read from what is under it.
struct Counting<R> {
    inner: R,
    count: u64,
}

impl<R: Read> Read for Counting<R> {
    fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        let n = self.inner.read(buf)?;
        self.count = self.count.saturating_add(n as u64);
        Ok(n)
    }
}

#[derive(Debug)]
struct LimitExceeded;

impl fmt::Display for LimitExceeded {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str("decompressed data over the limit")
    }
}

impl std::error::Error for LimitExceeded {}

/// Fails with `LimitExceeded` as soon as it delivers one byte over `max`.
struct Limited<R> {
    inner: R,
    read: u64,
    max: u64,
}

impl<R: Read> Read for Limited<R> {
    fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        // Never asks for more than one byte past the limit.
        let allowed = self.max.saturating_sub(self.read).saturating_add(1);
        let take = usize::try_from(allowed)
            .unwrap_or(usize::MAX)
            .min(buf.len());
        let Some(window) = buf.get_mut(..take) else {
            return Ok(0);
        };
        let n = self.inner.read(window)?;
        self.read = self.read.saturating_add(n as u64);
        if self.read > self.max {
            return Err(io::Error::other(LimitExceeded));
        }
        Ok(n)
    }
}

type Raw = BufReader<Counting<Box<dyn Read + Send>>>;

enum Stream {
    Plain(Raw),
    Gzip(Limited<MultiGzDecoder<Raw>>),
}

/// A failed read, before it knows where in the capture it happened.
pub(crate) enum ReadError {
    Limit(u64),
    Corrupt(String),
    Io(String),
}

impl ReadError {
    pub(crate) fn into_error(self, packet_index: u64, byte_offset: u64) -> CaptureError {
        let (code, message) = match self {
            ReadError::Limit(max) => (
                ErrorCode::DecompressedLimit,
                format!("Decompressed data exceeds the limit of {max} bytes"),
            ),
            ReadError::Corrupt(e) => (
                ErrorCode::CorruptCompressed,
                format!("Corrupt gzip data: {e}"),
            ),
            ReadError::Io(e) => (ErrorCode::Io, format!("Read error: {e}")),
        };
        CaptureError::new(code, message, packet_index, byte_offset)
    }
}

pub(crate) struct Source {
    stream: Stream,
    max_decompressed: u64,
    /// Bytes delivered so far (decompressed ones for gzip).
    pos: u64,
    /// Bytes given back by `unread`, delivered before the stream.
    front: Vec<u8>,
    front_pos: usize,
}

impl Source {
    /// Looks at the first two bytes to decide whether it is gzip.
    pub(crate) fn new(raw: Box<dyn Read + Send>, max_decompressed: u64) -> (Source, bool) {
        let mut buffered = BufReader::with_capacity(
            64 * 1024,
            Counting {
                inner: raw,
                count: 0,
            },
        );
        let gzip = buffered
            .fill_buf()
            .is_ok_and(|b| b.starts_with(&[0x1f, 0x8b]));
        let stream = if gzip {
            Stream::Gzip(Limited {
                inner: MultiGzDecoder::new(buffered),
                read: 0,
                max: max_decompressed,
            })
        } else {
            Stream::Plain(buffered)
        };
        let source = Source {
            stream,
            max_decompressed,
            pos: 0,
            front: Vec::new(),
            front_pos: 0,
        };
        (source, gzip)
    }

    /// Position in the (decompressed) stream.
    pub(crate) fn position(&self) -> u64 {
        self.pos
    }

    /// Bytes consumed from the file: the compressed ones for gzip.
    pub(crate) fn file_offset(&self) -> u64 {
        match &self.stream {
            Stream::Plain(_) => self.pos,
            Stream::Gzip(g) => g.inner.get_ref().get_ref().count,
        }
    }

    /// Gives back bytes just read; the next reads deliver them first.
    pub(crate) fn unread(&mut self, bytes: &[u8]) {
        self.pos = self.pos.saturating_sub(bytes.len() as u64);
        self.front = bytes.to_vec();
        self.front_pos = 0;
    }

    fn raw_read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        if let Some(rest) = self.front.get(self.front_pos..).filter(|r| !r.is_empty()) {
            let n = rest.len().min(buf.len());
            if let (Some(dst), Some(src)) = (buf.get_mut(..n), rest.get(..n)) {
                dst.copy_from_slice(src);
            }
            self.front_pos = self.front_pos.saturating_add(n);
            return Ok(n);
        }
        match &mut self.stream {
            Stream::Plain(r) => r.read(buf),
            Stream::Gzip(g) => g.read(buf),
        }
    }

    fn classify(&self, e: &io::Error) -> ReadError {
        match self.stream {
            Stream::Plain(_) => ReadError::Io(e.to_string()),
            Stream::Gzip(_) if e.get_ref().is_some_and(|i| i.is::<LimitExceeded>()) => {
                ReadError::Limit(self.max_decompressed)
            }
            Stream::Gzip(_) => ReadError::Corrupt(e.to_string()),
        }
    }

    /// Reads until `buf` is full or the stream ends; returns how many bytes it
    /// got. A short read from the decoder is not the end.
    pub(crate) fn read_full(&mut self, buf: &mut [u8]) -> Result<usize, ReadError> {
        let mut done = 0usize;
        while done < buf.len() {
            let Some(rest) = buf.get_mut(done..) else {
                break;
            };
            match self.raw_read(rest) {
                Ok(0) => break,
                Ok(n) => done = done.saturating_add(n),
                Err(e) if e.kind() == io::ErrorKind::Interrupted => {}
                Err(e) => return Err(self.classify(&e)),
            }
        }
        self.pos = self.pos.saturating_add(done as u64);
        Ok(done)
    }

    /// Discards up to `n` bytes; returns how many it discarded.
    pub(crate) fn skip(&mut self, n: u64) -> Result<u64, ReadError> {
        let mut scratch = [0u8; 8192];
        let mut done = 0u64;
        while done < n {
            let want = usize::try_from(n.saturating_sub(done))
                .unwrap_or(usize::MAX)
                .min(scratch.len());
            let Some(window) = scratch.get_mut(..want) else {
                break;
            };
            let got = self.read_full(window)?;
            done = done.saturating_add(got as u64);
            if got < want {
                break;
            }
        }
        Ok(done)
    }
}
