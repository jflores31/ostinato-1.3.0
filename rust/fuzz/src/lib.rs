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

//! The checker shared by the fuzz targets of `ost-capture`. A broken invariant
//! panics, and a panic is a finding. (This crate is not in the workspace, so
//! the workspace lints against `panic` and `unwrap` do not apply.)

use std::collections::{HashMap, HashSet};

use ost_capture::{
    Batch, BatchEnd, CaptureReader, Interface, MAX_BATCH_BYTES, MAX_BATCH_PACKETS,
    MAX_BLOCK_BYTES, MAX_INTERFACE_NAME_BYTES, MAX_INTERFACES, OpenOptions, PacketMeta,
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
