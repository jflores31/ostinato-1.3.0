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

//! The reader against the 44 captures of `tests/corpus` and their `.expect`.
#![allow(
    clippy::unwrap_used,
    clippy::expect_used,
    clippy::indexing_slicing,
    clippy::arithmetic_side_effects,
    clippy::panic
)]

mod support;

use ost_capture::{CaptureReader, OpenOptions};
use support::*;

#[test]
fn corpus_matches_expectations() {
    let expects = corpus_expects();
    assert_eq!(expects.len(), 44, "the corpus must have 44 captures");
    let mut failures = Vec::new();
    for exp in &expects {
        let name = exp.file_name().unwrap().to_string_lossy().to_string();
        let want = parse_expect(&std::fs::read_to_string(exp).unwrap());
        let mut r = CaptureReader::open(&capture_of(exp), OpenOptions::default()).unwrap();
        let o = read_all(&mut r, 7, 300_000);
        let got = render(r.info(), &o);
        if let Some(d) = compare_parts(&want, &got) {
            failures.push(format!("{name}: {d}"));
        }
    }
    assert!(failures.is_empty(), "{}", failures.join("\n"));
}

#[test]
fn batch_shape_does_not_change_the_result() {
    for exp in &corpus_expects() {
        let name = exp.file_name().unwrap().to_string_lossy().to_string();
        let mut results = Vec::new();
        for (p, b) in [(1, 0), (7, 300_000), (65_536, u32::MAX)] {
            let mut r = CaptureReader::open(&capture_of(exp), OpenOptions::default()).unwrap();
            let o = read_all(&mut r, p, b);
            let parts = render(r.info(), &o);
            results.push((parts, o.data, o.end));
        }
        let (first, rest) = results.split_first().unwrap();
        for other in rest {
            assert_eq!(compare_parts(&first.0, &other.0), None, "{name}");
            assert_eq!(first.1, other.1, "{name}: data");
            assert_eq!(first.2, other.2, "{name}: end");
        }
    }
}
