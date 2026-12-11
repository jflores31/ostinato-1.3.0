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

//! Bounded batches, the size limits, gzip and the sticky ends.
#![allow(
    clippy::unwrap_used,
    clippy::expect_used,
    clippy::indexing_slicing,
    clippy::arithmetic_side_effects,
    clippy::panic
)]

mod support;

use ost_capture::{BatchEnd, CaptureReader, ErrorCode, OpenOptions};
use support::*;

fn opts(max_packet_bytes: u32) -> OpenOptions {
    OpenOptions {
        max_packet_bytes,
        ..OpenOptions::default()
    }
}

fn pcap_of(sizes: &[usize]) -> (Vec<u8>, Vec<Vec<u8>>) {
    let mut p = Pcap::new();
    let mut frames = Vec::new();
    for (i, n) in sizes.iter().enumerate() {
        let f = frame(*n, i);
        p.packet(1_700_000_000, i as u32, &f);
        frames.push(f);
    }
    (p.bytes(), frames)
}

#[test]
fn batch_respects_limits() {
    let (bytes, frames) = pcap_of(&[1500; 10_000]);
    let mut r = CaptureReader::from_bytes(bytes, opts(2000));
    let mut all: Vec<u8> = Vec::new();
    let mut batches = 0;
    loop {
        let b = r.next_batch(100, 65_536);
        assert!(b.packets.len() <= 100);
        assert!(b.data.len() <= 65_536);
        all.extend(&b.data);
        batches += 1;
        if b.end != BatchEnd::More {
            assert_eq!(b.end, BatchEnd::Eof);
            break;
        }
    }
    assert!(batches >= 100);
    assert_eq!(all, frames.concat());
}

#[test]
fn max_bytes_is_raised_to_max_packet_bytes() {
    let (bytes, _) = pcap_of(&[1500; 5]);
    let mut r = CaptureReader::from_bytes(bytes, opts(2000));
    let o = read_all(&mut r, 100, 100);
    assert_eq!(o.end, BatchEnd::Eof);
    assert_eq!(o.packets.len(), 5);
    let with_packets: Vec<_> = o.batches.iter().filter(|b| !b.packets.is_empty()).collect();
    assert_eq!(with_packets.len(), 5);
    assert!(with_packets.iter().all(|b| b.packets.len() == 1));
}

#[test]
fn pending_packet_is_not_lost() {
    let (bytes, frames) = pcap_of(&[1000, 1000, 1000]);
    let mut r = CaptureReader::from_bytes(bytes, opts(1500));
    let b1 = r.next_batch(100, 2500);
    assert_eq!(b1.packets.len(), 2);
    assert_eq!(b1.end, BatchEnd::More);
    let b2 = r.next_batch(100, 2500);
    assert_eq!(b2.packets.len(), 1);
    assert_eq!(b2.packets[0].packet_index, 2);
    assert_eq!(b2.packets[0].data_offset, 0);
    assert_eq!(b2.data, frames[2]);
    assert_eq!(b2.end, BatchEnd::Eof);
}

#[test]
fn packet_above_max_packet_bytes_fails() {
    let mut p = Pcap::new();
    p.snaplen = 0;
    p.packet(1, 0, &vec![0u8; 262_145]);
    let o = read_bytes(p.bytes(), 10, 1 << 20);
    let e = failure(&o);
    assert_eq!(e.code, ErrorCode::PacketTooLarge);
    assert_eq!(e.packet_index, 0);
    assert!(o.packets.is_empty());
}

#[test]
fn gzip_multi_member_reads_all_members() {
    let (bytes, frames) = pcap_of(&[60, 70, 80, 90, 100, 110]);
    let cut = 24 + 3 * 16 + 60 + 70 + 80 + 20; // inside the fourth packet's data
    let mut gz = gzip(&bytes[..cut]);
    gz.extend(gzip(&bytes[cut..]));
    let o = read_bytes(gz, 100, 1 << 20);
    assert_eq!(o.end, BatchEnd::Eof);
    assert_eq!(o.packets.len(), 6);
    assert_eq!(o.data, frames.concat());
}

#[test]
fn gzip_bomb_stops_at_limit() {
    let mut p = Pcap::new();
    let zeros = vec![0u8; 60_000];
    let total = 64usize << 20;
    let mut written = 0;
    while written < total {
        p.packet(1, 0, &zeros);
        written += zeros.len() + 16;
    }
    let gz = gzip(&p.bytes());
    assert!(gz.len() < (1 << 20), "the zeros must compress well");
    let options = OpenOptions {
        max_decompressed_bytes: 1 << 20,
        ..OpenOptions::default()
    };
    let mut r = CaptureReader::from_bytes(gz, options);
    let o = read_all(&mut r, 100, 1 << 20);
    assert_eq!(failure(&o).code, ErrorCode::DecompressedLimit);
    let sum: u64 = o.packets.iter().map(|m| u64::from(m.captured_len)).sum();
    assert!(sum <= 1 << 20, "read {sum} bytes of packets");
    assert!(!o.packets.is_empty());
}

#[test]
fn gzip_truncated_is_corrupt() {
    let (bytes, _) = pcap_of(&[60, 70, 80]);
    let mut gz = gzip(&bytes);
    gz.truncate(gz.len() - 4);
    let o = read_bytes(gz, 100, 1 << 20);
    assert_eq!(failure(&o).code, ErrorCode::CorruptCompressed);
    assert_eq!(failure(&o).packet_index, 3);
}

#[test]
fn gzip_bad_crc_is_corrupt() {
    let (bytes, _) = pcap_of(&[60, 70, 80]);
    let mut gz = gzip(&bytes);
    let at = gz.len() - 8;
    gz[at] ^= 0xFF;
    let o = read_bytes(gz, 100, 1 << 20);
    assert_eq!(failure(&o).code, ErrorCode::CorruptCompressed);
    assert_eq!(o.packets.len(), 3);
}

#[test]
fn huge_block_is_rejected_without_allocating() {
    let mut ng = Ng::new(false);
    ng.shb();
    ng.idb(1, 0, &[]);
    let mut raw = 6u32.to_le_bytes().to_vec();
    raw.extend(0xFFFF_FFF0u32.to_le_bytes());
    ng.raw(&raw);
    let o = read_bytes(ng.out, 10, 1 << 20);
    assert_eq!(failure(&o).code, ErrorCode::MalformedBlock);
    assert_eq!(failure(&o).packet_index, 0);
}

#[test]
fn failed_is_sticky() {
    let mut p = Pcap::new();
    p.record(1, 0, 100, 100, &[0u8; 40]);
    let mut r = CaptureReader::from_bytes(p.bytes(), OpenOptions::default());
    let first = r.next_batch(10, 1 << 20);
    let BatchEnd::Failed(err) = first.end else {
        panic!("expected Failed")
    };
    assert_eq!(r.error(), Some(&err));
    for _ in 0..3 {
        let b = r.next_batch(10, 1 << 20);
        assert_eq!(b.end, BatchEnd::Failed(err.clone()));
        assert!(b.data.is_empty() && b.packets.is_empty() && b.new_interfaces.is_empty());
    }
}

#[test]
fn eof_is_sticky() {
    let (bytes, _) = pcap_of(&[60]);
    let mut r = CaptureReader::from_bytes(bytes, OpenOptions::default());
    let first = r.next_batch(10, 1 << 20);
    assert_eq!(first.end, BatchEnd::Eof);
    assert_eq!(first.packets.len(), 1);
    for _ in 0..3 {
        let b = r.next_batch(10, 1 << 20);
        assert_eq!(b.end, BatchEnd::Eof);
        assert!(b.data.is_empty() && b.packets.is_empty() && b.new_interfaces.is_empty());
    }
}

#[test]
fn reader_is_send() {
    fn assert_send<T: Send>() {}
    assert_send::<CaptureReader>();
}
