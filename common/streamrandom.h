/*
This file is part of "Ostinato"

This is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <http://www.gnu.org/licenses/>
*/

#ifndef _STREAM_RANDOM_H
#define _STREAM_RANDOM_H

// The same value for the same (seed, salt, index) on every platform

#include <QtGlobal>

constexpr quint32 kStreamRandomAlgorithm = 1; // SplitMix64 v1
constexpr quint64 kGolden = 0x9E3779B97F4A7C15ull;

// The SplitMix64 finalizer
inline quint64 splitMix64(quint64 z)
{
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

// 'salt' tells apart the values of the same frame 'index'
inline quint64 streamRandom(quint64 seed, quint32 salt, quint64 index)
{
    return splitMix64(splitMix64(seed + (quint64(salt) + 1) * kGolden)
                      + (index + 1) * kGolden);
}

// The seed of one of the things 'seed' covers, e.g. a stream of a scenario
inline quint64 streamSeed(quint64 seed, quint32 id)
{
    return splitMix64(seed + (quint64(id) + 1) * kGolden);
}

#endif
