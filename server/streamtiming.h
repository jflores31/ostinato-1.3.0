/*
Copyright (C) 2023 Srivats P.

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

#ifndef _STREAM_TIMING
#define _STREAM_TIMING

#include "../common/debugdefs.h"
#include "../common/sign.h"
#include "latencystats.h"

#include <QDeadlineTimer>
#include <QHash>
#include <QMap>
#include <QMutex>
#include <QSet>
#include <QTimer>

#include <functional>
#include <time.h>
#ifdef Q_OS_WIN32
#include <winsock2.h> // struct timeval
#endif

// Pairs the marked (T-Tag) packets that drone sends with those it receives and
// keeps their latency. A ttag id is the TX port (8 msb) and the id (8 lsb)
class StreamTiming : public QObject
{
    Q_OBJECT
public:
    // Monotonic, in ms
    using Clock = std::function<qint64()>;
    static qint64 monotonicMs()
    {
        return QDeadlineTimer::current().deadline();
    }

    // What is not measured beyond these
    static constexpr qsizetype kMaxPendingTx = 524288; // 30 s of 16384 streams
    static constexpr qsizetype kMaxPendingRx = 131072;
    static constexpr qsizetype kMaxTimedStreams = 16384; // per receiving port

    explicit StreamTiming(Clock clock = monotonicMs, QObject *parent = nullptr);

    bool recordTxTime(uint portId, uint guid, uint ttagId,
                      const struct timespec &timestamp);
    bool recordRxTime(uint portId, uint guid, uint ttagId,
                      const struct timespec &timestamp);

    bool recordTxTime(uint portId, uint guid, uint ttagId,
                      const struct timeval &timestamp);
    bool recordRxTime(uint portId, uint guid, uint ttagId,
                      const struct timeval &timestamp);

    // Of the packets of 'guid' received on 'portId', from every TX port
    LatencySummary stats(uint portId, uint guid);
    // The samples and pending arrivals of the receiving port 'portId'
    void clear(uint portId, uint guid = SignProtocol::kInvalidGuid);
    // A new transmit of 'txPort': its pending records and its samples on every
    // port go
    void newJob(uint txPort);

    static StreamTiming* instance();

public slots:
    void start(uint portId);
    void stop(uint portId);
    void expire();

private:
    static struct timespec toTimespec(const struct timeval &timestamp)
    {
        struct timespec ts;
        ts.tv_sec = timestamp.tv_sec;
        ts.tv_nsec = timestamp.tv_usec*1000;
        return ts;
    }

    // How long a record waits for the other one, by clock_
    static constexpr qint64 kTxLifeMs = 30000;
    static constexpr qint64 kRxLifeMs = 2000;

    struct Record
    {
        qint64 timeNs;  // of the packet
        qint64 savedMs; // by clock_
    };
    struct Arrival : Record
    {
        uint portId; // that received it
    };

    static qint64 nanoseconds(const struct timespec &ts)
    {
        return qint64(ts.tv_sec) * 1000000000 + ts.tv_nsec;
    }
    // Of a pending record: the ttag id (16 bits) and the guid (24 bits)
    static quint64 makeKey(uint guid, uint ttagId)
    {
        return quint64(ttagId & 0xFFFF) << 24 | (guid & 0x00FFFFFF);
    }
    static uint txPortOfKey(quint64 key) { return uint(key >> 32); }

    // All called with lock_ held
    void addSample(uint rxPort, quint64 key, qint64 delayNs);
    void warnLimit(const char *what);

    Clock clock_;
    QSet<uint> activePortSet_; // main thread only
    QTimer *timer_; // only to expire what is pending

    QMutex lock_; // of all below
    QHash<quint64, Record> txHash_;
    QHash<quint64, Arrival> rxHash_;
    // Of each receiving port, by guid (24 msb) and TX port (8 lsb)
    QHash<uint, QMap<quint32, LatencyStats>> timing_;
    bool limitWarned_ = false;
};

inline
bool StreamTiming::recordTxTime(uint portId, uint guid, uint ttagId,
        const struct timeval &timestamp)
{
    return recordTxTime(portId, guid, ttagId, toTimespec(timestamp));
}

inline
bool StreamTiming::recordRxTime(uint portId, uint guid, uint ttagId,
        const struct timeval &timestamp)
{
    return recordRxTime(portId, guid, ttagId, toTimespec(timestamp));
}

#endif
