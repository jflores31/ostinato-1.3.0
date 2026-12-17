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

//! The input as a format and a list of packets: written to memory with
//! `CaptureWriter` and read back with `CaptureReader`.

#![no_main]

use libfuzzer_sys::fuzz_target;
use ost_capture_fuzz::check_write;

fuzz_target!(|data: &[u8]| check_write(data));
