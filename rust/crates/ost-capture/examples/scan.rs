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

//! Reads a whole capture in batches and prints what it found, to measure the
//! memory of the reader on big files (docs/next/IMPORT_COMPATIBILITY_REPORT.md):
//!
//! `cargo run --release --example scan -- <file>`
//!
//! prints `packets=<n> bytes=<sum of captured_len> end=eof|<ErrorCode>`. The exit
//! code is 0 at the end of the file, 1 if the reader failed, 2 if the file cannot
//! be opened or the argument is missing.

use ost_capture::{BatchEnd, CaptureReader, OpenOptions};
use std::path::PathBuf;
use std::process::ExitCode;

const BATCH_PACKETS: u32 = 1024;
const BATCH_BYTES: u32 = 4 * 1024 * 1024;

fn main() -> ExitCode {
    let mut args = std::env::args_os().skip(1);
    let (Some(path), None) = (args.next(), args.next()) else {
        eprintln!("usage: scan <capture file>");
        return ExitCode::from(2);
    };
    let mut reader = match CaptureReader::open(&PathBuf::from(path), OpenOptions::default()) {
        Ok(reader) => reader,
        Err(e) => {
            eprintln!("{}", e.message);
            return ExitCode::from(2);
        }
    };

    let mut packets: u64 = 0;
    let mut bytes: u64 = 0;
    let (end, code) = loop {
        let batch = reader.next_batch(BATCH_PACKETS, BATCH_BYTES);
        for p in &batch.packets {
            packets = packets.saturating_add(1);
            bytes = bytes.saturating_add(u64::from(p.captured_len));
        }
        match batch.end {
            BatchEnd::More => {}
            BatchEnd::Eof => break ("eof".to_string(), 0),
            BatchEnd::Failed(e) => break (format!("{:?}", e.code), 1),
        }
    };
    println!("packets={packets} bytes={bytes} end={end}");
    ExitCode::from(code)
}
