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

/// Version of the bridge contract; C++ checks it before using the reader (OST-105).
pub const CAPTURE_FFI_VERSION: u32 = 1;

/// Most items `smoke_batch` returns, whatever the caller asks for.
const SMOKE_MAX_ITEMS: u32 = 1024;

// The code #[cxx::bridge] generates uses #[unsafe(export_name)] and raw
// pointers, which the workspace's unsafe_code = "deny" rejects. Allowed only
// here: none of the code written by hand in this crate is unsafe.
#[allow(unsafe_code)]
#[cxx::bridge(namespace = "ostinato::capture")]
mod ffi {
    // Smoke types of OST-101: OST-105 replaces them with the capture contract.
    struct SmokeItem {
        index: u32,
        value: u64,
    }

    struct SmokeBatch {
        items: Vec<SmokeItem>,
        data: Vec<u8>,
    }

    extern "Rust" {
        fn ffi_version() -> u32;
        fn smoke_batch(count: u32) -> SmokeBatch;
        fn smoke_checked(fail: bool) -> Result<u32>;
    }
}

use ffi::{SmokeBatch, SmokeItem};

/// Error of `smoke_checked`; C++ receives it as `rust::Error`.
#[derive(Debug)]
struct SmokeError;

impl fmt::Display for SmokeError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str("smoke failure")
    }
}

impl std::error::Error for SmokeError {}

fn ffi_version() -> u32 {
    CAPTURE_FFI_VERSION
}

/// A batch of `min(count, 1024)` items: `index` is `i`, `value` is `3 * i`,
/// and `data[i]` is `i mod 256`.
fn smoke_batch(count: u32) -> SmokeBatch {
    let n = count.min(SMOKE_MAX_ITEMS);
    let items = (0..n)
        .map(|i| SmokeItem {
            index: i,
            value: u64::from(i).saturating_mul(3),
        })
        .collect();
    let data = (0..n)
        .map(|i| u8::try_from(i % 256).unwrap_or_default())
        .collect();
    SmokeBatch { items, data }
}

fn smoke_checked(fail: bool) -> Result<u32, SmokeError> {
    if fail { Err(SmokeError) } else { Ok(42) }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn ffi_version_is_one() {
        assert_eq!(ffi_version(), 1);
    }

    #[test]
    fn smoke_batch_fills_items_and_data() {
        let batch = smoke_batch(3);
        assert_eq!(batch.items.len(), 3);
        assert_eq!(batch.items[2].index, 2);
        assert_eq!(batch.items[2].value, 6);
        assert_eq!(batch.data, vec![0, 1, 2]);
    }

    #[test]
    fn smoke_batch_clamps_to_1024() {
        let batch = smoke_batch(100_000);
        assert_eq!(batch.items.len(), 1024);
        assert_eq!(batch.data.len(), 1024);
        assert_eq!(batch.data[255], 255);
        assert_eq!(batch.data[256], 0);
    }

    #[test]
    fn smoke_checked_reports_error() {
        assert_eq!(smoke_checked(false).unwrap(), 42);
        let err = smoke_checked(true).unwrap_err();
        assert_eq!(err.to_string(), "smoke failure");
    }
}
