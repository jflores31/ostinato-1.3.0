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

use crate::model::Timestamp;

/// The tick of an `if_tsresol` byte as `(base, exponent)`; `None` if the units
/// would not fit in a `u64` (decimal above 19, binary above 63).
pub(crate) fn resolution(v: u8) -> Option<(u8, u8)> {
    if v & 0x80 == 0 {
        (v <= 19).then_some((10, v))
    } else {
        let e = v & 0x7F;
        (e <= 63).then_some((2, e))
    }
}

/// Ticks in a second.
pub(crate) fn units(base: u8, exponent: u8) -> Option<u64> {
    u64::from(base).checked_pow(u32::from(exponent))
}

/// `None` if the seconds do not fit in an `i64`.
pub(crate) fn timestamp(ticks: u64, units: u64, offset: i64) -> Option<Timestamp> {
    let seconds = i64::try_from(ticks.checked_div(units)?)
        .ok()?
        .checked_add(offset)?;
    let frac = u128::from(ticks.checked_rem(units)?);
    let nanos = frac
        .checked_mul(1_000_000_000)?
        .checked_div(u128::from(units))?;
    Some(Timestamp {
        ticks,
        seconds,
        nanos: u32::try_from(nanos).ok()?,
    })
}
