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

#if defined(Q_OS_LINUX)
#include <sys/time.h>
#ifdef USE_NSEC_TIMESTAMP
typedef struct timespec TimeStamp;
static void inline getTimeStamp(TimeStamp *stamp)
{
    clock_gettime(CLOCK_MONOTONIC, stamp);
}

// Returns time diff in nsecs between end and start
static long inline ndiffTimeStamp(const TimeStamp *start, const TimeStamp *end)
{
    struct timespec diff;
    timespecsub(end, start, &diff);

    long nsecs = diff.tv_nsec;
    if (diff.tv_sec)
        nsecs += diff.tv_sec*1e9;

    return nsecs;
}
#else
typedef struct timeval TimeStamp;
static void inline getTimeStamp(TimeStamp *stamp)
{
    gettimeofday(stamp, NULL);
}

// Returns time diff in usecs between end and start; 0 if end is before start
static qint64 inline udiffTimeStamp(const TimeStamp *start, const TimeStamp *end)
{
    struct timeval diff;

    timersub(end, start, &diff);

    qint64 usecs = qint64(diff.tv_sec) * 1000000 + diff.tv_usec;

    return usecs < 0 ? 0 : usecs;
}
#endif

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

// Calls delayFn for usecs microseconds in chunks of at most
// kMaxUdelayChunk, so that each one fits an unsigned long on every
// platform; does nothing if usecs <= 0
static inline void udelayChunked(void (*delayFn)(unsigned long), qint64 usecs)
{
    static constexpr qint64 kMaxUdelayChunk = 0x7fffffff;

    while (usecs > 0) {
        const qint64 chunk = qMin(usecs, kMaxUdelayChunk);
        delayFn(static_cast<unsigned long>(chunk));
        usecs -= chunk;
    }
}

#endif

