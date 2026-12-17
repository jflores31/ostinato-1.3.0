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

//! The checkers shared by the fuzz targets of `ost-capture`: `check()` reads
//! any bytes as a capture, `check_write()` writes packets made from the input
//! and reads them back. A broken invariant panics, and a panic is a finding. (This crate is not in the workspace, so
//! the workspace lints against `panic` and `unwrap` do not apply.)

use std::collections::{HashMap, HashSet};

use ost_capture::{
    Batch, BatchEnd, CaptureReader, CaptureWriter, ErrorCode, Format,
    Interface, MAX_BATCH_BYTES, MAX_BATCH_PACKETS, MAX_BLOCK_BYTES, MAX_INTERFACE_NAME_BYTES,
    MAX_INTERFACES, OpenOptions, PacketMeta, WriterOptions,
};

/// With 65 536 bytes `PacketTooLarge` and the `max_bytes` clamp are reached by
/// inputs of 1 MiB at most.
pub const OPTIONS: OpenOptions = OpenOptions {
    max_packet_bytes: 65_536,
    max_decompressed_bytes: 8 << 20,
};

/// What a whole reading delivered, to compare two readings of the same bytes.
struct Reading {
    interfaces: Vec<Interface>,
    /// With `data_offset` zeroed: it depends on how the batches were cut.
    packets: Vec<PacketMeta>,
    data: Vec<u8>,
    end: BatchEnd,
}

/// Reads `bytes` twice, with batches (1, 0) and (65_536, u32::MAX), checks the
/// invariants of every batch and that both readings give the same result.
/// Panics on any violation.
pub fn check(bytes: &[u8], options: OpenOptions) {
    let small = read_all(bytes, options, 1, 0);
    let large = read_all(bytes, options, 65_536, u32::MAX);
    assert!(
        small.interfaces == large.interfaces,
        "differential: the interfaces depend on the batch size"
    );
    assert!(
        small.packets == large.packets,
        "differential: the packets depend on the batch size"
    );
    assert!(
        small.data == large.data,
        "differential: the data depends on the batch size"
    );
    assert!(
        small.end == large.end,
        "differential: the final state depends on the batch size: {:?} / {:?}",
        small.end,
        large.end
    );
}

fn read_all(bytes: &[u8], options: OpenOptions, max_packets: u32, max_bytes: u32) -> Reading {
    // the clamps of CaptureReader::next_batch
    let packet_cap = usize::try_from(max_packets.clamp(1, MAX_BATCH_PACKETS)).unwrap();
    let max_packet = options.max_packet_bytes.min(MAX_BLOCK_BYTES);
    let byte_cap = usize::try_from(max_bytes.max(max_packet).min(MAX_BATCH_BYTES)).unwrap();

    let mut reader = CaptureReader::from_bytes(bytes.to_vec(), options);
    let mut interfaces: Vec<Interface> = Vec::new();
    let mut next_id: HashMap<u32, u32> = HashMap::new();
    let mut announced: HashSet<(u32, u32)> = HashSet::new();
    let mut packets: Vec<PacketMeta> = Vec::new();
    let mut data: Vec<u8> = Vec::new();

    let end = loop {
        let batch = reader.next_batch(max_packets, max_bytes);

        // 1. batch limits
        assert!(
            batch.packets.len() <= packet_cap,
            "batch limits: {} packets, at most {packet_cap}",
            batch.packets.len()
        );
        assert!(
            batch.data.len() <= byte_cap,
            "batch limits: {} bytes, at most {byte_cap}",
            batch.data.len()
        );

        // 6. new interfaces (before the packets: they may use them)
        for i in &batch.new_interfaces {
            let next = next_id.entry(i.section_index).or_insert(0);
            assert_eq!(
                i.interface_id, *next,
                "new interfaces: interface_id must grow from 0 in each section"
            );
            *next += 1;
            announced.insert((i.section_index, i.interface_id));
            assert!(
                i.name.len() <= 3 * MAX_INTERFACE_NAME_BYTES,
                "new interfaces: a name of {} bytes",
                i.name.len()
            );
            interfaces.push(i.clone());
        }
        assert!(
            interfaces.len() <= usize::try_from(MAX_INTERFACES).unwrap(),
            "new interfaces: {} interfaces, at most {MAX_INTERFACES}",
            interfaces.len()
        );

        let mut offset = 0usize;
        for p in &batch.packets {
            // 2. the packets cover `data` exactly
            assert_eq!(
                usize::try_from(p.data_offset).unwrap(),
                offset,
                "coverage: data_offset is not the sum of the previous captured_len"
            );
            assert!(
                p.captured_len <= max_packet,
                "coverage: captured_len {} above max_packet_bytes {max_packet}",
                p.captured_len
            );
            offset += usize::try_from(p.captured_len).unwrap();
            // 3. numbering
            assert_eq!(
                p.packet_index,
                u64::try_from(packets.len()).unwrap(),
                "numbering: packet_index must count 0, 1, 2... without gaps"
            );
            // 4. time
            if let Some(t) = p.timestamp {
                assert!(t.nanos < 1_000_000_000, "time: nanos {}", t.nanos);
            }
            // 5. announced interfaces
            assert!(
                announced.contains(&(p.section_index, p.interface_id)),
                "interfaces: packet {} uses ({}, {}), never announced",
                p.packet_index,
                p.section_index,
                p.interface_id
            );
            packets.push(PacketMeta {
                data_offset: 0,
                ..p.clone()
            });
        }
        assert_eq!(
            offset,
            batch.data.len(),
            "coverage: the packets do not add up to data.len()"
        );
        data.extend_from_slice(&batch.data);

        match &batch.end {
            // 7. progress
            BatchEnd::More => assert!(
                !batch.packets.is_empty(),
                "progress: More with no packets in the batch"
            ),
            // 8. sticky ends
            BatchEnd::Failed(e) => {
                assert!(
                    reader.error() == Some(e),
                    "sticky end: error() is not the error of Failed"
                );
                for _ in 0..2 {
                    let again = reader.next_batch(max_packets, max_bytes);
                    assert!(
                        matches!(&again.end, BatchEnd::Failed(x) if x == e),
                        "sticky end: Failed changed after Failed"
                    );
                    assert_empty(&again);
                }
                break batch.end;
            }
            BatchEnd::Eof => {
                assert!(reader.error().is_none(), "sticky end: error() after Eof");
                for _ in 0..2 {
                    let again = reader.next_batch(max_packets, max_bytes);
                    assert!(
                        again.end == BatchEnd::Eof,
                        "sticky end: Eof changed after Eof"
                    );
                    assert_empty(&again);
                }
                break batch.end;
            }
        }
    };

    // 9. counts
    let counts = reader.counts();
    assert_eq!(
        counts.packets,
        u64::try_from(packets.len()).unwrap(),
        "counts: packets"
    );
    assert_eq!(
        usize::try_from(counts.interfaces).unwrap(),
        interfaces.len(),
        "counts: interfaces"
    );

    Reading {
        interfaces,
        packets,
        data,
        end,
    }
}

fn assert_empty(batch: &Batch) {
    assert!(
        batch.data.is_empty() && batch.packets.is_empty() && batch.new_interfaces.is_empty(),
        "sticky end: a batch after the end is not empty"
    );
}

/// The snaplens `check_write()` picks from: none, small, usual and the limits.
const SNAPLENS: [u32; 6] = [0, 60, 1514, 65_535, 100_000, 262_144];

/// Most packets and most bytes of data one input makes.
const MAX_WRITE_PACKETS: usize = 16;
const MAX_WRITE_BYTES: usize = 2 << 20;

/// One packet to write, made from the input.
struct Wanted {
    seconds: i64,
    nanos: u32,
    original_len: u32,
    data: Vec<u8>,
}

/// What the writer must accept, from the rules of the brief and not from its code.
fn model_accepts(format: Format, snaplen: u32, p: &Wanted) -> bool {
    let len = p.data.len();
    // the limit of the brief, written out and not imported from the writer
    if len > 262_144 {
        return false;
    }
    if snaplen != 0 && len > usize::try_from(snaplen).unwrap() {
        return false;
    }
    if p.seconds < 0 || p.nanos >= 1_000_000_000 {
        return false;
    }
    match format {
        Format::Pcap => p.seconds <= i64::from(u32::MAX),
        _ => (u128::try_from(p.seconds).unwrap() * 1_000_000_000 + u128::from(p.nanos))
            <= u128::from(u64::MAX),
    }
}

/// The input as a format, a snaplen and a list of packets: two bytes, then 15
/// bytes per packet (a selector, seconds, nanoseconds, original length and
/// length), with the data cycled from the input itself.
fn wanted_packets(bytes: &[u8]) -> (Format, u32, Vec<Wanted>) {
    let format = if bytes.first().is_some_and(|b| b & 1 == 1) {
        Format::PcapNg
    } else {
        Format::Pcap
    };
    let snaplen = SNAPLENS[usize::from(bytes.get(1).copied().unwrap_or(0)) % SNAPLENS.len()];
    let word = |at: usize| -> u32 {
        let b = |i: usize| bytes.get(at + i).copied().unwrap_or(0);
        u32::from_be_bytes([b(0), b(1), b(2), b(3)])
    };

    let mut packets = Vec::new();
    let mut total = 0usize;
    let mut at = 2usize;
    while at + 15 <= bytes.len() && packets.len() < MAX_WRITE_PACKETS {
        let selector = bytes[at];
        let s = word(at + 1);
        let seconds = match selector % 5 {
            0 => i64::from(s),
            // around the limit of PCAP
            1 => i64::from(u32::MAX) + i64::from(s % 3) - 1,
            // around the limit of PCAPNG: the last whole second in 64 bits of ns
            2 => 18_446_744_073 + i64::from(s % 3) - 1,
            3 => -i64::from(s % 3),
            _ => i64::from(s) << 29,
        };
        let n = word(at + 5);
        let nanos = if selector & 8 != 0 { n % 1_000_000_000 } else { n };
        let original_len = word(at + 9);
        let scale = if selector & 16 != 0 { 5 } else { 1 };
        let len = usize::from(u16::from_be_bytes([bytes[at + 13], bytes[at + 14]])) * scale;
        at += 15;
        total += len;
        if total > MAX_WRITE_BYTES {
            break;
        }
        let data = bytes.iter().cycle().skip(at).take(len).copied().collect();
        packets.push(Wanted {
            seconds,
            nanos,
            original_len,
            data,
        });
    }
    (format, snaplen, packets)
}

/// Writes the packets of `bytes` to memory and reads them back: what the writer
/// accepts the reader returns the same (data, `caplen`, `origlen`, seconds and
/// nanoseconds), what it refuses is `InvalidExportPacket` and sticks, and the
/// bytes written before a refusal still read as a capture. Panics on any
/// violation.
pub fn check_write(bytes: &[u8]) {
    let (format, snaplen, wanted) = wanted_packets(bytes);
    let options = WriterOptions {
        format,
        link_type: 1,
        snaplen,
    };
    let mut out: Vec<u8> = Vec::new();
    let mut writer = CaptureWriter::new(&mut out, options).expect("the header is written");

    let mut accepted: Vec<&Wanted> = Vec::new();
    let mut refused = None;
    for p in &wanted {
        let result = writer.write_packet(p.seconds, p.nanos, p.original_len, &p.data);
        match (&refused, result) {
            (None, Ok(())) => {
                assert!(
                    model_accepts(format, snaplen, p),
                    "the writer accepted a packet the rules refuse: {} s, {} ns, {} bytes",
                    p.seconds,
                    p.nanos,
                    p.data.len()
                );
                accepted.push(p);
            }
            (None, Err(e)) => {
                assert!(
                    !model_accepts(format, snaplen, p),
                    "the writer refused a packet the rules accept: {} s, {} ns, {} bytes: {e}",
                    p.seconds,
                    p.nanos,
                    p.data.len()
                );
                assert_eq!(e.code, ErrorCode::InvalidExportPacket, "{e}");
                refused = Some(e);
            }
            (Some(first), Err(e)) => assert_eq!(first, &e, "the error is not sticky"),
            (Some(_), Ok(())) => panic!("a packet was accepted after an error"),
        }
    }
    match (writer.finish(), refused) {
        (Ok(_), None) => {}
        (Err(e), Some(first)) => assert_eq!(e, first, "finish() lost the first error"),
        (Ok(_), Some(_)) => panic!("finish() succeeded after an error"),
        (Err(e), None) => panic!("finish() failed on a memory buffer: {e}"),
    }

    let mut reader = CaptureReader::from_bytes(out, OpenOptions::default());
    let mut read: Vec<PacketMeta> = Vec::new();
    let mut data: Vec<u8> = Vec::new();
    let mut interfaces = 0usize;
    loop {
        let batch = reader.next_batch(65_536, u32::MAX);
        interfaces += batch.new_interfaces.len();
        for i in &batch.new_interfaces {
            assert_eq!((i.link_type, i.snaplen), (1, snaplen), "interface");
        }
        let base = data.len();
        data.extend_from_slice(&batch.data);
        for p in &batch.packets {
            read.push(PacketMeta {
                data_offset: u32::try_from(base).unwrap() + p.data_offset,
                ..p.clone()
            });
        }
        match batch.end {
            BatchEnd::More => {}
            BatchEnd::Eof => break,
            BatchEnd::Failed(e) => panic!("the reader failed on what the writer wrote: {e}"),
        }
    }
    assert_eq!(interfaces, 1, "one interface");
    assert_eq!(read.len(), accepted.len(), "number of packets");
    for (got, want) in read.iter().zip(&accepted) {
        let start = usize::try_from(got.data_offset).unwrap();
        let end = start + usize::try_from(got.captured_len).unwrap();
        assert_eq!(&data[start..end], &want.data[..], "data");
        assert_eq!(got.captured_len as usize, want.data.len(), "caplen");
        assert_eq!(got.original_len, want.original_len, "origlen");
        let t = got.timestamp.expect("a timestamp");
        assert_eq!((t.seconds, t.nanos), (want.seconds, want.nanos), "time");
    }
}
