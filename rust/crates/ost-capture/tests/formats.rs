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

//! Format rules the corpus does not pin down: error categories and messages,
//! snap length, padding, Simple Packet Blocks, interface tables and options.
#![allow(
    clippy::unwrap_used,
    clippy::expect_used,
    clippy::indexing_slicing,
    clippy::arithmetic_side_effects,
    clippy::panic
)]

mod support;

use ost_capture::{
    BatchEnd, CaptureReader, ErrorCode, Format, Header, MAX_INTERFACE_NAME_BYTES, MAX_INTERFACES,
    OpenOptions,
};
use support::*;

fn reader(bytes: Vec<u8>) -> CaptureReader {
    CaptureReader::from_bytes(bytes, OpenOptions::default())
}

#[test]
fn too_many_interfaces_is_malformed() {
    let mut ng = Ng::new(false);
    ng.shb();
    for _ in 0..MAX_INTERFACES {
        ng.idb(1, 0, &[]);
    }
    ng.epb(MAX_INTERFACES - 1, 1, &frame(60, 0));
    let mut r = reader(ng.out.clone());
    let o = read_all(&mut r, 10, 1 << 20);
    assert_eq!(o.end, BatchEnd::Eof);
    assert_eq!(o.packets.len(), 1);
    assert_eq!(o.packets[0].interface_id, MAX_INTERFACES - 1);
    assert_eq!(r.counts().interfaces, MAX_INTERFACES);

    let mut ng = Ng::new(false);
    ng.shb();
    for _ in 0..=MAX_INTERFACES {
        ng.idb(1, 0, &[]);
    }
    let mut r = reader(ng.out);
    let o = read_all(&mut r, 10, 1 << 20);
    let e = failure(&o);
    assert_eq!(e.code, ErrorCode::MalformedBlock);
    assert_eq!(e.packet_index, 0);
    assert_eq!(e.message, "Too many interfaces (limit 65536)");
    assert_eq!(o.interfaces.len(), MAX_INTERFACES as usize);
}

#[test]
fn interface_name_is_capped() {
    let mut ng = Ng::new(false);
    ng.shb();
    let name = ng.opt(2, &[b'a'; 1000]);
    ng.idb(1, 0, &[name]);
    let o = read_bytes(ng.out, 10, 1 << 20);
    assert_eq!(o.end, BatchEnd::Eof);
    assert_eq!(o.interfaces[0].name.len(), MAX_INTERFACE_NAME_BYTES);
    assert_eq!(MAX_INTERFACE_NAME_BYTES, 256);
}

#[test]
fn truncated_first_shb_message() {
    let mut ng = Ng::new(false);
    ng.shb();
    // Cut after the byte-order magic.
    let o = read_bytes(ng.out[..16].to_vec(), 10, 1 << 20);
    let e = failure(&o);
    assert_eq!(e.code, ErrorCode::TruncatedFileHeader);
    assert_eq!(e.message, "Truncated file header");
}

#[test]
fn truncation_errors_match_legacy_categories() {
    let o = read_bytes(vec![0xD4], 10, 1 << 20);
    assert_eq!(failure(&o).code, ErrorCode::NoMagic);

    let mut r = reader(vec![0xD4, 0xC3, 0xB2]);
    assert_eq!(r.info().format, Format::Unknown);
    let o = read_all(&mut r, 10, 1 << 20);
    assert_eq!(failure(&o).code, ErrorCode::TruncatedFileHeader);

    let header = Pcap::new().header();
    let mut r = reader(header[..10].to_vec());
    assert_eq!(r.info().format, Format::Pcap);
    assert_eq!(r.info().header, None);
    let o = read_all(&mut r, 10, 1 << 20);
    assert_eq!(failure(&o).code, ErrorCode::TruncatedFileHeader);

    let mut bytes = header.clone();
    bytes.extend([0u8; 8]);
    let o = read_bytes(bytes, 10, 1 << 20);
    assert_eq!(failure(&o).code, ErrorCode::TruncatedPacketHeader);
    assert_eq!(failure(&o).message, "Truncated packet header");

    let mut p = Pcap::new();
    p.record(1, 0, 100, 100, &[0u8; 40]);
    let o = read_bytes(p.bytes(), 10, 1 << 20);
    assert_eq!(failure(&o).code, ErrorCode::TruncatedPacketData);
    assert_eq!(
        failure(&o).message,
        "Truncated packet data (40 of 100 bytes)"
    );
}

#[test]
fn unsupported_pcap_version() {
    let mut p = Pcap::new();
    p.minor = 3;
    p.packet(1, 0, &[0u8; 60]);
    let mut r = reader(p.bytes());
    assert_eq!(
        r.info().header,
        Some(Header {
            version_major: 2,
            version_minor: 3,
            big_endian: false
        })
    );
    let o = read_all(&mut r, 10, 1 << 20);
    assert_eq!(failure(&o).code, ErrorCode::UnsupportedVersion);
    assert!(o.interfaces.is_empty() && o.packets.is_empty());
}

#[test]
fn captured_above_snaplen() {
    let mut p = Pcap::new();
    p.snaplen = 64;
    p.packet(1, 0, &[0u8; 70]);
    let o = read_bytes(p.bytes(), 10, 1 << 20);
    assert_eq!(failure(&o).code, ErrorCode::CapturedAboveSnapLen);
    assert_eq!(
        failure(&o).message,
        "captured length 70 exceeds the snapshot length 64"
    );
    p.snaplen = 0;
    let o = read_bytes(p.bytes(), 10, 1 << 20);
    assert_eq!(o.end, BatchEnd::Eof);
    assert_eq!(o.packets.len(), 1);
}

#[test]
fn pcapng_padding_not_in_data() {
    let mut ng = Ng::new(false);
    ng.shb();
    ng.idb(1, 0, &[]);
    let f = frame(61, 1);
    ng.epb(0, 1_000_000, &f);
    ng.epb(0, 2_000_000, &frame(60, 2));
    let o = read_bytes(ng.out, 10, 1 << 20);
    assert_eq!(o.end, BatchEnd::Eof);
    assert_eq!(o.packets[0].captured_len, 61);
    assert_eq!(&o.data[..61], f.as_slice());
    assert_eq!(o.data.len(), 121);
    assert_eq!(o.packets[1].data_offset, 61);
}

#[test]
fn spb_has_no_timestamp() {
    let mut ng = Ng::new(true);
    ng.shb();
    ng.idb(1, 64, &[]);
    ng.spb(60, &frame(60, 0));
    ng.spb(100, &frame(64, 1));
    ng.spb(1000, &frame(64, 2));
    let o = read_bytes(ng.out, 10, 1 << 20);
    assert_eq!(o.end, BatchEnd::Eof);
    let lens: Vec<_> = o
        .packets
        .iter()
        .map(|m| (m.captured_len, m.original_len, m.timestamp, m.interface_id))
        .collect();
    assert_eq!(
        lens,
        vec![(60, 60, None, 0), (64, 100, None, 0), (64, 1000, None, 0)]
    );
}

#[test]
fn spb_without_interface_is_malformed() {
    let mut ng = Ng::new(false);
    ng.shb();
    ng.spb(60, &frame(60, 0));
    let o = read_bytes(ng.out, 10, 1 << 20);
    assert_eq!(failure(&o).code, ErrorCode::MalformedBlock);
}

#[test]
fn interface_ids_are_per_section() {
    let mut ng = Ng::new(false);
    ng.shb();
    ng.idb(1, 0, &[]);
    ng.idb(105, 0, &[]);
    ng.epb(1, 1, &frame(60, 0));
    ng.shb();
    ng.idb(1, 0, &[]);
    ng.epb(0, 2, &frame(60, 1));
    ng.epb(1, 3, &frame(60, 2)); // section 1 has only interface 0
    let o = read_bytes(ng.out, 10, 1 << 20);
    let ids: Vec<_> = o
        .interfaces
        .iter()
        .map(|i| (i.section_index, i.interface_id, i.link_type))
        .collect();
    assert_eq!(ids, vec![(0, 0, 1), (0, 1, 105), (1, 0, 1)]);
    assert_eq!(o.packets.len(), 2);
    assert_eq!(o.packets[1].section_index, 1);
    assert_eq!(failure(&o).code, ErrorCode::MalformedBlock);
    assert_eq!(failure(&o).packet_index, 2);
}

#[test]
fn unknown_interface_is_malformed() {
    let mut ng = Ng::new(false);
    ng.shb();
    ng.idb(1, 0, &[]);
    ng.epb(3, 1, &frame(60, 0));
    let o = read_bytes(ng.out, 10, 1 << 20);
    assert_eq!(failure(&o).code, ErrorCode::MalformedBlock);
}

#[test]
fn option_past_block_is_malformed() {
    let ng = Ng::new(false);
    let mut body = ng.idb_body(1, 0, &[]);
    body.extend(2u16.to_le_bytes()); // if_name
    body.extend(100u16.to_le_bytes()); // longer than the block
    body.extend(*b"eth0");
    let mut file = Ng::new(false);
    file.shb();
    let blk = file.block(1, &body);
    file.raw(&blk);
    let o = read_bytes(file.out, 10, 1 << 20);
    assert_eq!(failure(&o).code, ErrorCode::MalformedBlock);
}

#[test]
fn interface_name_from_if_name() {
    let mut ng = Ng::new(false);
    ng.shb();
    let name = ng.opt(2, b"Ethernet 7");
    let fcs = ng.opt(13, &[4]);
    ng.idb(1, 0, &[name, fcs]);
    let o = read_bytes(ng.out, 10, 1 << 20);
    assert_eq!(o.end, BatchEnd::Eof);
    assert_eq!(o.interfaces[0].name, "Ethernet 7");
    assert_eq!(o.interfaces[0].fcs_len, Some(4));
}

#[test]
fn unicode_path() {
    let src = std::path::Path::new(CORPUS).join("pcap-le-usec.pcap");
    let dst = std::env::temp_dir().join(format!(
        "ost-capture-{}-captura \u{f1} \u{65e5}\u{672c}.pcap",
        std::process::id()
    ));
    std::fs::copy(&src, &dst).unwrap();
    let result = CaptureReader::open(&dst, OpenOptions::default()).map(|mut r| {
        let o = read_all(&mut r, 10, 1 << 20);
        (o.packets.len(), o.end)
    });
    std::fs::remove_file(&dst).unwrap();
    assert_eq!(result.unwrap(), (3, BatchEnd::Eof));
}

#[test]
fn open_missing_file_is_io_error() {
    let path = std::env::temp_dir().join("ost-capture-does-not-exist.pcap");
    let e = CaptureReader::open(&path, OpenOptions::default())
        .err()
        .unwrap();
    assert_eq!(e.code, ErrorCode::Io);
}

#[test]
fn from_bytes_matches_open() {
    for name in [
        "pcap-be-nsec.pcap",
        "pcapng-multi-section.pcapng",
        "trunc.pcap.gz",
    ] {
        let path = std::path::Path::new(CORPUS).join(name);
        let mut a = CaptureReader::open(&path, OpenOptions::default()).unwrap();
        let mut b = reader(std::fs::read(&path).unwrap());
        assert_eq!(a.info(), b.info(), "{name}");
        let (oa, ob) = (read_all(&mut a, 2, 4000), read_all(&mut b, 2, 4000));
        assert_eq!(oa.batches.len(), ob.batches.len(), "{name}");
        assert_eq!(oa.data, ob.data, "{name}");
        assert_eq!(oa.end, ob.end, "{name}");
    }
}

#[test]
fn same_input_same_output() {
    for name in [
        "pcapng-unknown-blocks.pcapng",
        "multi-member.pcap.gz",
        "pcap-over-max.pcap",
    ] {
        let bytes = std::fs::read(std::path::Path::new(CORPUS).join(name)).unwrap();
        let a = read_bytes(bytes.clone(), 3, 5000).batches;
        let b = read_bytes(bytes, 3, 5000).batches;
        assert_eq!(a, b, "{name}");
    }
}
