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

//! Timestamp resolution, offsets and their limits.
#![allow(
    clippy::unwrap_used,
    clippy::expect_used,
    clippy::indexing_slicing,
    clippy::arithmetic_side_effects,
    clippy::panic
)]

mod support;

use ost_capture::{BatchEnd, ErrorCode};
use support::*;

/// One IDB with the given options and one EPB with `ticks`.
fn one_packet(big: bool, options: impl Fn(&Ng) -> Vec<Vec<u8>>, ticks: u64) -> Outcome {
    let mut ng = Ng::new(big);
    ng.shb();
    let opts = options(&ng);
    ng.idb(1, 0, &opts);
    ng.epb(0, ticks, &frame(60, 0));
    read_bytes(ng.out, 10, 1 << 20)
}

fn first_time(o: &Outcome) -> (i64, u32) {
    let t = o.packets[0].timestamp.unwrap();
    (t.seconds, t.nanos)
}

const TICKS_2_20: u64 = 3 * (1 << 20) + (1 << 19);

#[test]
fn tsresol_binary_and_offset() {
    let o = one_packet(
        false,
        |ng| vec![ng.opt_tsresol(0x94), ng.opt_tsoffset(100)],
        TICKS_2_20,
    );
    assert_eq!(o.end, BatchEnd::Eof);
    assert_eq!(first_time(&o), (103, 500_000_000));
    assert_eq!(o.interfaces[0].ts_base, 2);
    assert_eq!(o.interfaces[0].ts_exponent, 20);
    assert_eq!(o.interfaces[0].ts_offset_seconds, 100);
    assert_eq!(o.packets[0].timestamp.unwrap().ticks, TICKS_2_20);
}

#[test]
fn big_endian_tsoffset() {
    let o = one_packet(
        true,
        |ng| vec![ng.opt_tsresol(0x94), ng.opt_tsoffset(100)],
        TICKS_2_20,
    );
    assert_eq!(o.end, BatchEnd::Eof);
    assert_eq!(first_time(&o), (103, 500_000_000));
}

#[test]
fn negative_tsoffset() {
    let o = one_packet(false, |ng| vec![ng.opt_tsoffset(-10)], 5_250_000);
    assert_eq!(first_time(&o), (-5, 250_000_000));
}

#[test]
fn decimal_resolution_limits() {
    let o = one_packet(false, |ng| vec![ng.opt_tsresol(19)], 10_u64.pow(19) / 2);
    assert_eq!(o.end, BatchEnd::Eof);
    assert_eq!(first_time(&o), (0, 500_000_000));
    let o = one_packet(false, |ng| vec![ng.opt_tsresol(20)], 1);
    assert_eq!(failure(&o).code, ErrorCode::MalformedBlock);
}

#[test]
fn binary_resolution_limits() {
    let o = one_packet(false, |ng| vec![ng.opt_tsresol(0x80 | 63)], 1 << 62);
    assert_eq!(o.end, BatchEnd::Eof);
    assert_eq!(first_time(&o), (0, 500_000_000));
    let o = one_packet(false, |ng| vec![ng.opt_tsresol(0x80 | 64)], 1);
    assert_eq!(failure(&o).code, ErrorCode::MalformedBlock);
}

#[test]
fn seconds_overflow_is_malformed() {
    let o = one_packet(false, |ng| vec![ng.opt_tsresol(0)], u64::MAX);
    let e = failure(&o);
    assert_eq!(e.code, ErrorCode::MalformedBlock);
    assert_eq!(e.packet_index, 0);
    // The same ticks at the default resolution are fine.
    let o = one_packet(false, |_| vec![], u64::MAX);
    assert_eq!(o.end, BatchEnd::Eof);
}

#[test]
fn pcap_nsec_ticks() {
    let mut p = Pcap::new();
    p.nsec = true;
    p.packet(5, 123_456_789, &frame(60, 0));
    let o = read_bytes(p.bytes(), 10, 1 << 20);
    let t = o.packets[0].timestamp.unwrap();
    assert_eq!(t.ticks, 5_123_456_789);
    assert_eq!((t.seconds, t.nanos), (5, 123_456_789));
    assert_eq!(
        (o.interfaces[0].ts_base, o.interfaces[0].ts_exponent),
        (10, 9)
    );
}
