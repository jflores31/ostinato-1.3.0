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

//! `CaptureWriter`: what it writes is what `CaptureReader` reads back, what it
//! refuses, and its sticky errors.
#![allow(
    clippy::unwrap_used,
    clippy::expect_used,
    clippy::indexing_slicing,
    clippy::arithmetic_side_effects,
    clippy::panic
)]

use std::io::{self, Write};

use ost_capture::{
    BatchEnd, CaptureReader, CaptureWriter, ErrorCode, Format, OpenOptions, WriterOptions,
};

fn options(format: Format) -> WriterOptions {
    WriterOptions {
        format,
        link_type: 1,
        snaplen: 262_144,
    }
}

/// `(seconds, nanos, original_len, data)`: 60, 61 and 1514 bytes.
fn packets() -> Vec<(i64, u32, u32, Vec<u8>)> {
    [(60usize, 0u32), (61, 1_000_000), (1514, 1_500_000)]
        .iter()
        .enumerate()
        .map(|(k, (len, nanos))| {
            let data = (0..*len).map(|j| (j * 7 + k) as u8).collect();
            (1_700_000_000 + k as i64, *nanos, *len as u32 + 4, data)
        })
        .collect()
}

fn write_all(format: Format) -> Vec<u8> {
    let mut w = CaptureWriter::new(Vec::new(), options(format)).unwrap();
    for (s, n, o, d) in packets() {
        w.write_packet(s, n, o, &d).unwrap();
    }
    w.finish().unwrap()
}

fn round_trip(format: Format) {
    let bytes = write_all(format);
    let mut reader = CaptureReader::from_bytes(bytes, OpenOptions::default());
    let batch = reader.next_batch(100, 0);
    assert_eq!(batch.end, BatchEnd::Eof);
    assert_eq!(batch.new_interfaces.len(), 1);
    let iface = &batch.new_interfaces[0];
    assert_eq!(iface.link_type, 1);
    assert_eq!(iface.snaplen, 262_144);
    if format == Format::PcapNg {
        assert_eq!((iface.ts_base, iface.ts_exponent), (10, 9));
    }

    let expected = packets();
    assert_eq!(batch.packets.len(), expected.len());
    for (p, (seconds, nanos, original_len, data)) in batch.packets.iter().zip(&expected) {
        let t = p.timestamp.unwrap();
        assert_eq!((t.seconds, t.nanos), (*seconds, *nanos));
        assert_eq!(p.original_len, *original_len);
        assert_eq!(p.captured_len as usize, data.len());
        let start = p.data_offset as usize;
        assert_eq!(&batch.data[start..start + data.len()], &data[..]);
    }
}

#[test]
fn pcap_round_trip() {
    round_trip(Format::Pcap);
}

#[test]
fn pcapng_round_trip() {
    round_trip(Format::PcapNg);
}

#[test]
fn pcap_is_big_endian_nanoseconds() {
    let bytes = write_all(Format::Pcap);
    assert_eq!(&bytes[..4], &[0xa1, 0xb2, 0x3c, 0x4d]);
    assert_eq!(&bytes[4..8], &[0, 2, 0, 4]);
    assert_eq!(&bytes[16..20], &262_144u32.to_be_bytes());
    assert_eq!(bytes.len(), 24 + 3 * 16 + 60 + 61 + 1514);
}

#[test]
fn pcapng_padding_is_zero() {
    let bytes = write_all(Format::PcapNg);
    // SHB 28 + IDB 32, then EPBs of 32 + data padded to 4 bytes
    let mut offset = 60;
    for (_, _, _, data) in packets() {
        let padded = data.len().div_ceil(4) * 4;
        let total = 32 + padded;
        assert_eq!(&bytes[offset..offset + 4], &6u32.to_be_bytes());
        assert_eq!(
            &bytes[offset + 4..offset + 8],
            &(total as u32).to_be_bytes()
        );
        let tail = &bytes[offset + 28 + data.len()..offset + total - 4];
        assert_eq!(tail.len(), padded - data.len());
        assert!(tail.iter().all(|b| *b == 0));
        assert_eq!(
            &bytes[offset + total - 4..offset + total],
            &(total as u32).to_be_bytes()
        );
        offset += total;
    }
    assert_eq!(offset, bytes.len());
}

#[test]
fn negative_timestamp_is_rejected() {
    for format in [Format::Pcap, Format::PcapNg] {
        let mut w = CaptureWriter::new(Vec::new(), options(format)).unwrap();
        let e = w.write_packet(-1, 0, 60, &[0; 60]).unwrap_err();
        assert_eq!(e.code, ErrorCode::InvalidExportPacket);
        assert!(e.message.contains("Negative"), "{}", e.message);
    }
}

#[test]
fn nanos_above_a_second_are_rejected() {
    let mut w = CaptureWriter::new(Vec::new(), options(Format::Pcap)).unwrap();
    let e = w.write_packet(0, 1_000_000_000, 60, &[0; 60]).unwrap_err();
    assert_eq!(e.code, ErrorCode::InvalidExportPacket);
}

#[test]
fn oversized_packet_is_rejected() {
    for format in [Format::Pcap, Format::PcapNg] {
        let mut w = CaptureWriter::new(Vec::new(), options(format)).unwrap();
        let e = w
            .write_packet(0, 0, 262_145, &vec![0; 262_145])
            .unwrap_err();
        assert_eq!(e.code, ErrorCode::InvalidExportPacket);
        // 262 144 is the limit and is accepted
        let mut w = CaptureWriter::new(Vec::new(), options(format)).unwrap();
        w.write_packet(0, 0, 262_144, &vec![0; 262_144]).unwrap();
    }
}

#[test]
fn packet_above_the_snaplen_is_rejected() {
    let small = WriterOptions {
        snaplen: 100,
        ..options(Format::Pcap)
    };
    let mut w = CaptureWriter::new(Vec::new(), small).unwrap();
    w.write_packet(0, 0, 100, &[0; 100]).unwrap();
    let e = w.write_packet(0, 0, 101, &[0; 101]).unwrap_err();
    assert_eq!(e.code, ErrorCode::InvalidExportPacket);
    // a snaplen of 0 is no limit
    let none = WriterOptions {
        snaplen: 0,
        ..options(Format::Pcap)
    };
    let mut w = CaptureWriter::new(Vec::new(), none).unwrap();
    w.write_packet(0, 0, 1514, &[0; 1514]).unwrap();
}

#[test]
fn pcap_seconds_above_u32_are_rejected() {
    let mut w = CaptureWriter::new(Vec::new(), options(Format::Pcap)).unwrap();
    w.write_packet(i64::from(u32::MAX), 0, 60, &[0; 60])
        .unwrap();
    let mut w = CaptureWriter::new(Vec::new(), options(Format::Pcap)).unwrap();
    let e = w
        .write_packet(i64::from(u32::MAX) + 1, 0, 60, &[0; 60])
        .unwrap_err();
    assert_eq!(e.code, ErrorCode::InvalidExportPacket);
}

#[test]
fn pcapng_time_that_overflows_u64_is_rejected() {
    // 18 446 744 073 s is the last whole second in 64 bits of nanoseconds
    let mut w = CaptureWriter::new(Vec::new(), options(Format::PcapNg)).unwrap();
    w.write_packet(18_446_744_073, 0, 60, &[0; 60]).unwrap();
    let mut w = CaptureWriter::new(Vec::new(), options(Format::PcapNg)).unwrap();
    let e = w.write_packet(18_446_744_074, 0, 60, &[0; 60]).unwrap_err();
    assert_eq!(e.code, ErrorCode::InvalidExportPacket);
    // PCAP is not limited that way
    let mut w = CaptureWriter::new(Vec::new(), options(Format::Pcap)).unwrap();
    w.write_packet(4_000_000_000, 0, 60, &[0; 60]).unwrap();
}

#[test]
fn unknown_format_is_rejected() {
    let e = CaptureWriter::new(Vec::new(), options(Format::Unknown))
        .err()
        .unwrap();
    assert_eq!(e.code, ErrorCode::InvalidExportPacket);
    assert_eq!(e.message, "Unknown export format");
}

#[test]
fn invalid_packet_error_is_sticky() {
    let mut w = CaptureWriter::new(Vec::new(), options(Format::Pcap)).unwrap();
    let first = w.write_packet(-1, 0, 60, &[0; 60]).unwrap_err();
    // a valid packet now gets the same error
    let again = w.write_packet(1, 0, 60, &[0; 60]).unwrap_err();
    assert_eq!(first, again);
    assert_eq!(w.finish().unwrap_err(), first);
}

/// A `Write` that accepts `limit` bytes and then fails.
struct Failing {
    limit: usize,
}

impl Write for Failing {
    fn write(&mut self, buf: &[u8]) -> io::Result<usize> {
        if self.limit == 0 {
            return Err(io::Error::other("disk full"));
        }
        let n = buf.len().min(self.limit);
        self.limit -= n;
        Ok(n)
    }

    fn flush(&mut self) -> io::Result<()> {
        Ok(())
    }
}

#[test]
fn failed_writer_stays_failed() {
    // the file header goes through; the first packet does not
    let mut w = CaptureWriter::new(Failing { limit: 24 }, options(Format::Pcap)).unwrap();
    let first = w.write_packet(0, 0, 60, &[0; 60]).unwrap_err();
    assert_eq!(first.code, ErrorCode::Io);
    assert!(first.message.contains("disk full"), "{}", first.message);
    let again = w.write_packet(0, 0, 60, &[0; 60]).unwrap_err();
    assert_eq!(again, first);
    assert_eq!(w.finish().err(), Some(first));
}

#[test]
fn failing_header_is_an_error() {
    let e = CaptureWriter::new(Failing { limit: 10 }, options(Format::PcapNg))
        .err()
        .unwrap();
    assert_eq!(e.code, ErrorCode::Io);
}

#[test]
fn failing_flush_is_an_error() {
    struct FlushFails;
    impl Write for FlushFails {
        fn write(&mut self, buf: &[u8]) -> io::Result<usize> {
            Ok(buf.len())
        }
        fn flush(&mut self) -> io::Result<()> {
            Err(io::Error::other("cannot flush"))
        }
    }
    let w = CaptureWriter::new(FlushFails, options(Format::Pcap)).unwrap();
    let e = w.finish().err().unwrap();
    assert_eq!(e.code, ErrorCode::Io);
    assert!(e.message.contains("cannot flush"), "{}", e.message);
}

#[test]
fn empty_capture_is_valid() {
    for format in [Format::Pcap, Format::PcapNg] {
        let w = CaptureWriter::new(Vec::new(), options(format)).unwrap();
        let bytes = w.finish().unwrap();
        let mut reader = CaptureReader::from_bytes(bytes, OpenOptions::default());
        let batch = reader.next_batch(10, 0);
        assert_eq!(batch.end, BatchEnd::Eof);
        assert!(batch.packets.is_empty());
        assert_eq!(reader.counts().packets, 0);
    }
}

#[test]
fn create_writes_a_file() {
    let dir = std::env::temp_dir().join(format!("ost-writer-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let path = dir.join("out.pcapng");
    let mut w = CaptureWriter::create(&path, options(Format::PcapNg)).unwrap();
    w.write_packet(5, 6, 60, &[7; 60]).unwrap();
    w.finish().unwrap();
    let mut reader = CaptureReader::open(&path, OpenOptions::default()).unwrap();
    let batch = reader.next_batch(10, 0);
    assert_eq!(batch.end, BatchEnd::Eof);
    assert_eq!(batch.packets.len(), 1);
    std::fs::remove_dir_all(&dir).unwrap();

    let e = CaptureWriter::create(&dir.join("missing").join("x.pcap"), options(Format::Pcap))
        .err()
        .unwrap();
    assert_eq!(e.code, ErrorCode::Io);
}

#[test]
fn header_bytes_are_exact() {
    let pcap = CaptureWriter::new(Vec::new(), options(Format::Pcap))
        .unwrap()
        .finish()
        .unwrap();
    assert_eq!(
        pcap,
        [
            0xa1, 0xb2, 0x3c, 0x4d, // nanosecond magic
            0, 2, 0, 4, // version 2.4
            0, 0, 0, 0, // thiszone
            0, 0, 0, 0, // sigfigs
            0, 4, 0, 0, // snaplen 262144
            0, 0, 0, 1, // Ethernet
        ]
    );

    let pcapng = CaptureWriter::new(Vec::new(), options(Format::PcapNg))
        .unwrap()
        .finish()
        .unwrap();
    assert_eq!(
        pcapng,
        [
            // SHB: type, length 28, byte-order magic, version 1.0, section length -1, length
            0x0a, 0x0d, 0x0d, 0x0a, 0, 0, 0, 28, 0x1a, 0x2b, 0x3c, 0x4d, 0, 1, 0, 0, 0xff, 0xff,
            0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0, 0, 0, 28,
            // IDB: type, length 32, link type 1, reserved, snaplen 262144,
            // if_tsresol (9) = 9 padded, opt_endofopt, length
            0, 0, 0, 1, 0, 0, 0, 32, 0, 1, 0, 0, 0, 4, 0, 0, 0, 9, 0, 1, 9, 0, 0, 0, 0, 0, 0, 0, 0,
            0, 0, 32,
        ]
    );
}

#[test]
fn invalid_options_do_not_touch_an_existing_file() {
    let dir = std::env::temp_dir().join(format!("ost-writer-opts-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let path = dir.join("keep.pcapng");
    std::fs::write(&path, b"keep me").unwrap();

    let too_big = WriterOptions {
        link_type: 0x1_0000,
        ..options(Format::PcapNg)
    };
    let e = CaptureWriter::create(&path, too_big).err().unwrap();
    assert_eq!(e.code, ErrorCode::InvalidExportPacket);
    assert_eq!(std::fs::read(&path).unwrap(), b"keep me");
    // new() refuses it too; PCAP takes any link type
    let e = CaptureWriter::new(Vec::new(), too_big).err().unwrap();
    assert_eq!(e.code, ErrorCode::InvalidExportPacket);
    let pcap_big = WriterOptions {
        format: Format::Pcap,
        ..too_big
    };
    CaptureWriter::new(Vec::new(), pcap_big).unwrap();

    let e = CaptureWriter::create(&path, options(Format::Unknown))
        .err()
        .unwrap();
    assert_eq!(e.code, ErrorCode::InvalidExportPacket);
    assert_eq!(std::fs::read(&path).unwrap(), b"keep me");
    std::fs::remove_dir_all(&dir).unwrap();
}
