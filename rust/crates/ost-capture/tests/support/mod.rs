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

//! Helpers shared by the integration tests: in-memory capture builders, gzip,
//! a batch collector and the renderer that turns what the reader returned into
//! the lines of a corpus `.expect` file.
#![allow(
    dead_code,
    clippy::unwrap_used,
    clippy::expect_used,
    clippy::indexing_slicing,
    clippy::arithmetic_side_effects,
    clippy::panic
)]

use std::io::Write;

use flate2::Compression;
use flate2::write::GzEncoder;
use ost_capture::{Batch, BatchEnd, CaptureReader, FileInfo, Format, Interface};

pub const CORPUS: &str = concat!(env!("CARGO_MANIFEST_DIR"), "/../../../tests/corpus");

pub fn fnv1a64(data: &[u8]) -> u64 {
    let mut h: u64 = 0xcbf2_9ce4_8422_2325;
    for b in data {
        h ^= u64::from(*b);
        h = h.wrapping_mul(0x0000_0100_0000_01b3);
    }
    h
}

fn w16(big: bool, v: u16) -> [u8; 2] {
    if big {
        v.to_be_bytes()
    } else {
        v.to_le_bytes()
    }
}

fn w32(big: bool, v: u32) -> [u8; 4] {
    if big {
        v.to_be_bytes()
    } else {
        v.to_le_bytes()
    }
}

fn w64(big: bool, v: u64) -> [u8; 8] {
    if big {
        v.to_be_bytes()
    } else {
        v.to_le_bytes()
    }
}

/// A frame of `n` bytes that differs from the next one (`seed`).
pub fn frame(n: usize, seed: usize) -> Vec<u8> {
    (0..n).map(|i| ((i + seed * 7) % 251) as u8).collect()
}

// ------------------------------------------------------------------ PCAP

#[derive(Clone)]
pub struct Pcap {
    pub big: bool,
    pub nsec: bool,
    pub major: u16,
    pub minor: u16,
    pub snaplen: u32,
    pub network: u32,
    pub body: Vec<u8>,
}

impl Pcap {
    pub fn new() -> Pcap {
        Pcap {
            big: false,
            nsec: false,
            major: 2,
            minor: 4,
            snaplen: 65535,
            network: 1,
            body: Vec::new(),
        }
    }

    pub fn header(&self) -> Vec<u8> {
        let b = self.big;
        let magic: u32 = if self.nsec { 0xA1B2_3C4D } else { 0xA1B2_C3D4 };
        let mut h = Vec::new();
        h.extend(w32(b, magic));
        h.extend(w16(b, self.major));
        h.extend(w16(b, self.minor));
        h.extend(w32(b, 0));
        h.extend(w32(b, 0));
        h.extend(w32(b, self.snaplen));
        h.extend(w32(b, self.network));
        h
    }

    /// A record whose length fields need not match `data`.
    pub fn record(&mut self, sec: u32, frac: u32, caplen: u32, origlen: u32, data: &[u8]) {
        let b = self.big;
        self.body.extend(w32(b, sec));
        self.body.extend(w32(b, frac));
        self.body.extend(w32(b, caplen));
        self.body.extend(w32(b, origlen));
        self.body.extend(data);
    }

    pub fn packet(&mut self, sec: u32, frac: u32, data: &[u8]) {
        let n = data.len() as u32;
        self.record(sec, frac, n, n, data);
    }

    pub fn bytes(&self) -> Vec<u8> {
        let mut v = self.header();
        v.extend(&self.body);
        v
    }
}

// ---------------------------------------------------------------- PCAPNG

pub struct Ng {
    pub big: bool,
    pub out: Vec<u8>,
}

impl Ng {
    pub fn new(big: bool) -> Ng {
        Ng {
            big,
            out: Vec::new(),
        }
    }

    pub fn block(&self, btype: u32, body: &[u8]) -> Vec<u8> {
        let mut body = body.to_vec();
        while !body.len().is_multiple_of(4) {
            body.push(0);
        }
        let total = 12 + body.len() as u32;
        let mut v = Vec::new();
        v.extend(w32(self.big, btype));
        v.extend(w32(self.big, total));
        v.extend(body);
        v.extend(w32(self.big, total));
        v
    }

    pub fn raw(&mut self, bytes: &[u8]) {
        self.out.extend(bytes);
    }

    pub fn shb(&mut self) {
        self.shb_version(1, 0);
    }

    pub fn shb_version(&mut self, major: u16, minor: u16) {
        let b = self.big;
        let mut body = Vec::new();
        body.extend(w32(b, 0x1A2B_3C4D));
        body.extend(w16(b, major));
        body.extend(w16(b, minor));
        body.extend(w64(b, u64::MAX));
        let blk = self.block(0x0A0D_0D0A, &body);
        self.out.extend(blk);
    }

    /// One option: code, length, value padded to 4 bytes.
    pub fn opt(&self, code: u16, value: &[u8]) -> Vec<u8> {
        let mut v = Vec::new();
        v.extend(w16(self.big, code));
        v.extend(w16(self.big, value.len() as u16));
        v.extend(value);
        while !v.len().is_multiple_of(4) {
            v.push(0);
        }
        v
    }

    pub fn opt_tsresol(&self, v: u8) -> Vec<u8> {
        self.opt(9, &[v])
    }

    pub fn opt_tsoffset(&self, v: i64) -> Vec<u8> {
        self.opt(14, &w64(self.big, v as u64))
    }

    pub fn idb_body(&self, link: u16, snaplen: u32, options: &[Vec<u8>]) -> Vec<u8> {
        let mut body = Vec::new();
        body.extend(w16(self.big, link));
        body.extend(w16(self.big, 0));
        body.extend(w32(self.big, snaplen));
        if !options.is_empty() {
            for o in options {
                body.extend(o);
            }
            body.extend(w16(self.big, 0));
            body.extend(w16(self.big, 0));
        }
        body
    }

    pub fn idb(&mut self, link: u16, snaplen: u32, options: &[Vec<u8>]) {
        let body = self.idb_body(link, snaplen, options);
        let blk = self.block(1, &body);
        self.out.extend(blk);
    }

    pub fn epb_block(&self, iface: u32, ticks: u64, data: &[u8]) -> Vec<u8> {
        let b = self.big;
        let mut body = Vec::new();
        body.extend(w32(b, iface));
        body.extend(w32(b, (ticks >> 32) as u32));
        body.extend(w32(b, ticks as u32));
        body.extend(w32(b, data.len() as u32));
        body.extend(w32(b, data.len() as u32));
        body.extend(data);
        self.block(6, &body)
    }

    pub fn epb(&mut self, iface: u32, ticks: u64, data: &[u8]) {
        let blk = self.epb_block(iface, ticks, data);
        self.out.extend(blk);
    }

    pub fn spb(&mut self, origlen: u32, data: &[u8]) {
        let mut body = Vec::new();
        body.extend(w32(self.big, origlen));
        body.extend(data);
        let blk = self.block(3, &body);
        self.out.extend(blk);
    }
}

// ------------------------------------------------------------------ gzip

pub fn gzip(data: &[u8]) -> Vec<u8> {
    let mut e = GzEncoder::new(Vec::new(), Compression::fast());
    e.write_all(data).unwrap();
    e.finish().unwrap()
}

// -------------------------------------------------------------- reading

pub struct Outcome {
    pub interfaces: Vec<Interface>,
    pub packets: Vec<ost_capture::PacketMeta>,
    pub fnvs: Vec<u64>,
    pub data: Vec<u8>,
    pub end: BatchEnd,
    pub batches: Vec<Batch>,
}

/// Reads to the end with the given batch limits.
pub fn read_all(r: &mut CaptureReader, max_packets: u32, max_bytes: u32) -> Outcome {
    let mut o = Outcome {
        interfaces: Vec::new(),
        packets: Vec::new(),
        fnvs: Vec::new(),
        data: Vec::new(),
        end: BatchEnd::More,
        batches: Vec::new(),
    };
    for _ in 0..10_000_000 {
        let b = r.next_batch(max_packets, max_bytes);
        o.interfaces.extend(b.new_interfaces.iter().cloned());
        for p in &b.packets {
            let start = p.data_offset as usize;
            let bytes = &b.data[start..start + p.captured_len as usize];
            o.fnvs.push(fnv1a64(bytes));
            o.packets.push(p.clone());
        }
        o.data.extend(&b.data);
        o.end = b.end.clone();
        o.batches.push(b);
        if o.end != BatchEnd::More {
            return o;
        }
    }
    panic!("the reader never ended");
}

pub fn read_bytes(bytes: Vec<u8>, max_packets: u32, max_bytes: u32) -> Outcome {
    let mut r = CaptureReader::from_bytes(bytes, ost_capture::OpenOptions::default());
    read_all(&mut r, max_packets, max_bytes)
}

/// The first failure of a read to the end, or panics if it ended in Eof.
pub fn failure(o: &Outcome) -> &ost_capture::CaptureError {
    match &o.end {
        BatchEnd::Failed(e) => e,
        other => panic!("expected a failure, got {other:?}"),
    }
}

// ------------------------------------------------------------- .expect

pub struct Parts {
    pub head: Vec<String>,
    pub interfaces: Vec<String>,
    pub packets: Vec<String>,
    pub end: Vec<String>,
}

pub fn parse_expect(text: &str) -> Parts {
    let mut p = Parts {
        head: Vec::new(),
        interfaces: Vec::new(),
        packets: Vec::new(),
        end: Vec::new(),
    };
    for line in text.lines() {
        let list = match line.split(' ').next().unwrap_or("") {
            "interface" => &mut p.interfaces,
            "packet" => &mut p.packets,
            "end" => &mut p.end,
            _ => &mut p.head,
        };
        list.push(line.to_string());
    }
    p
}

/// What the reader says about a file, as the lines a `.expect` would have.
pub fn render(info: &FileInfo, o: &Outcome) -> Parts {
    let mut p = Parts {
        head: Vec::new(),
        interfaces: Vec::new(),
        packets: Vec::new(),
        end: Vec::new(),
    };
    p.head.push(
        match info.format {
            Format::Unknown => "format unknown",
            Format::Pcap => "format pcap",
            Format::PcapNg => "format pcapng",
        }
        .to_string(),
    );
    p.head
        .push(format!("gzip {}", if info.gzip { "yes" } else { "no" }));
    if let Some(h) = &info.header {
        p.head.push(format!(
            "header version={}.{} endian={}",
            h.version_major,
            h.version_minor,
            if h.big_endian { "be" } else { "le" }
        ));
    }
    for i in &o.interfaces {
        p.interfaces.push(format!(
            "interface {} {} link={} snaplen={} ts={}^{} offset={} fcs={}",
            i.section_index,
            i.interface_id,
            i.link_type,
            i.snaplen,
            i.ts_base,
            i.ts_exponent,
            i.ts_offset_seconds,
            i.fcs_len.map_or(-1, i16::from)
        ));
    }
    for (m, fnv) in o.packets.iter().zip(&o.fnvs) {
        let (ts, sec, ns) = match m.timestamp {
            Some(t) => (t.ticks.to_string(), t.seconds, t.nanos),
            None => ("none".to_string(), 0, 0),
        };
        p.packets.push(format!(
            "packet {} {} {} caplen={} origlen={} ts={} sec={} ns={} fnv={:016x}",
            m.packet_index,
            m.section_index,
            m.interface_id,
            m.captured_len,
            m.original_len,
            ts,
            sec,
            ns,
            fnv
        ));
    }
    p.end.push(match &o.end {
        BatchEnd::Eof => "end eof".to_string(),
        BatchEnd::Failed(e) => format!("end error {:?} {}", e.code, e.packet_index),
        BatchEnd::More => "end more".to_string(),
    });
    p
}

fn first_diff(what: &str, want: &[String], got: &[String]) -> Option<String> {
    for i in 0..want.len().max(got.len()) {
        let (w, g) = (want.get(i), got.get(i));
        if w != g {
            return Some(format!(
                "{what} line {i}: expected {:?}, got {:?}",
                w.map(String::as_str).unwrap_or("<none>"),
                g.map(String::as_str).unwrap_or("<none>")
            ));
        }
    }
    None
}

/// The first difference between two sets of lines, part by part.
pub fn compare_parts(want: &Parts, got: &Parts) -> Option<String> {
    first_diff("header", &want.head, &got.head)
        .or_else(|| first_diff("interface", &want.interfaces, &got.interfaces))
        .or_else(|| first_diff("packet", &want.packets, &got.packets))
        .or_else(|| first_diff("end", &want.end, &got.end))
}

/// The `*.expect` files of the top level of the corpus, sorted.
pub fn corpus_expects() -> Vec<std::path::PathBuf> {
    let mut v: Vec<_> = std::fs::read_dir(CORPUS)
        .unwrap()
        .map(|e| e.unwrap().path())
        .filter(|p| p.extension().is_some_and(|x| x == "expect"))
        .collect();
    v.sort();
    v
}

/// The capture a `.expect` file describes: the same path without `.expect`.
pub fn capture_of(expect: &std::path::Path) -> std::path::PathBuf {
    expect.with_extension("")
}
