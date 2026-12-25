/*
Copyright (C) 2010-2016 Srivats P.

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

#ifndef _TIMESTAMP_H
#define _TIMESTAMP_H

#include "timespecops.h"
#include "timevalops.h"

#include <QtGlobal>

#include <atomic>

#if defined(Q_OS_LINUX)
#include <sys/time.h> // struct timeval
#include <time.h>
typedef struct timespec TimeStamp;
static void inline getTimeStamp(TimeStamp *stamp)
{
    // Not the clock of the system, which NTP (or WSL) steps: a step would
    // stretch or cut a delay of the transmit
    clock_gettime(CLOCK_MONOTONIC, stamp);
}

// Returns time diff in usecs between end and start; 0 if end is before start
static qint64 inline udiffTimeStamp(const TimeStamp *start, const TimeStamp *end)
{
    struct timespec diff;

    timespecsub(end, start, &diff);

    qint64 usecs = qint64(diff.tv_sec) * 1000000 + diff.tv_nsec / 1000;

    return usecs < 0 ? 0 : usecs;
}

#elif defined(Q_OS_WIN32)
#include <winsock2.h> // struct timeval
#include <windows.h>
inline quint64 gTicksFreq = 0; // one for the whole program (C++17)
typedef LARGE_INTEGER TimeStamp;
static void inline getTimeStamp(TimeStamp* stamp)
{
    QueryPerformanceCounter(stamp);
}

// Returns time diff in usecs between end and start, computed in 64 bits;
// 0 if end is before start or the counter frequency is unknown
static qint64 inline udiffTimeStamp(const TimeStamp *start, const TimeStamp *end)
{
    if (gTicksFreq == 0 || end->QuadPart < start->QuadPart)
        return 0;

    const qint64 freq = qint64(gTicksFreq);
    const qint64 ticks = end->QuadPart - start->QuadPart;

    // Whole seconds and the remainder are scaled apart so that nothing
    // overflows even for durations of years
    return (ticks / freq) * 1000000 + (ticks % freq) * 1000000 / freq;
}
#else
#include <sys/time.h> // struct timeval
typedef int TimeStamp;
static void inline getTimeStamp(TimeStamp*) {}
static qint64 inline udiffTimeStamp(const TimeStamp*, const TimeStamp*) { return 0; }
#endif

// Returns end - start in usecs, computed in 64 bits; negative if end is
// before start (packet timestamps of a capture may go backwards)
static inline qint64 udiffTimeval(const struct timeval &start,
                                  const struct timeval &end)
{
    return (qint64(end.tv_sec) - start.tv_sec) * 1000000
            + (qint64(end.tv_usec) - start.tv_usec);
}

// Microseconds in 64 bits of a delay given in seconds and nanoseconds, or
// as a struct timeval (a long is 32 bits on Windows: past 2147 s it
// overflowed)
inline qint64 usecFromSecNsec(qint64 sec, qint64 nsec)
{
    return sec * 1000000 + nsec / 1000;
}

inline qint64 usecFromTimeval(const struct timeval &tv)
{
    return qint64(tv.tv_sec) * 1000000 + tv.tv_usec;
}

// Calls delayFn for usecs microseconds, in chunks of at most
// kMaxUdelayChunk with a look at 'stop' before each one, so that a stop does
// not wait for a long gap; does nothing if usecs <= 0
static inline void udelayChunked(void (*delayFn)(unsigned long), qint64 usecs,
                                 const std::atomic<bool> &stop)
{
    static constexpr qint64 kMaxUdelayChunk = 100000;   // 100 ms

    while (usecs > kMaxUdelayChunk && !stop) {
        TimeStamp start, end;
        getTimeStamp(&start);
        delayFn(static_cast<unsigned long>(kMaxUdelayChunk));
        getTimeStamp(&end);
        // What it oversleeps (usleep does) must not add up chunk after chunk
        usecs -= qMax(kMaxUdelayChunk, udiffTimeStamp(&start, &end));
    }
    if (usecs > 0 && !stop)
        delayFn(static_cast<unsigned long>(usecs));
}

#endif

