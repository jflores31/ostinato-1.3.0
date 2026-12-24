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

#include "streamtiming.h"

#include <QCoreApplication>

StreamTiming::StreamTiming(Clock clock, QObject *parent)
    : QObject(parent), clock_(std::move(clock))
{
    // This class MUST be part of the main thread so that timers can work
    Q_ASSERT(this->thread() == QCoreApplication::instance()->thread());

    timer_ = new QTimer(this);
    connect(timer_, &QTimer::timeout, this, &StreamTiming::expire);
    timer_->setInterval(3000);
}

void StreamTiming::start(uint portId)
{
    if (activePortSet_.isEmpty()) { // First port?
        timer_->start();
        qDebug("Stream Latency tracking started");
    }
    activePortSet_.insert(portId);
    qDebug("Stream Latency tracking started for port %u", portId);
}

void StreamTiming::stop(uint portId)
{
    activePortSet_.remove(portId);
    qDebug("Stream Latency tracking stopped for port %u", portId);
    if (activePortSet_.isEmpty()) { // Last port?
        expire();
        timer_->stop();
        qDebug("Stream Latency tracking stopped");
    }
}

// The second record of the two pairs them, whichever it is
bool StreamTiming::recordTxTime(uint portId, uint guid, uint ttagId,
        const struct timespec &timestamp)
{
    timingDebug("[%u TX] %lld:%ld ttag %u guid %u", portId,
            qint64(timestamp.tv_sec), long(timestamp.tv_nsec), ttagId, guid);
    Q_UNUSED(portId);

    const quint64 key = makeKey(guid, ttagId);
    QMutexLocker locker(&lock_);
    const qint64 now = clock_();

    const auto arrival = rxHash_.constFind(key);
    if (arrival != rxHash_.constEnd()) {
        const Arrival rx = *arrival;
        rxHash_.erase(arrival);
        if (now - rx.savedMs <= kRxLifeMs) {
            addSample(rx.portId, key, rx.timeNs - nanoseconds(timestamp));
            return true;
        }
    }

    if (txHash_.size() >= kMaxPendingTx && !txHash_.contains(key)) {
        warnLimit("sent packets waiting");
        return false;
    }
    txHash_.insert(key, {nanoseconds(timestamp), now});
    return true;
}

bool StreamTiming::recordRxTime(uint portId, uint guid, uint ttagId,
        const struct timespec &timestamp)
{
    timingDebug("[%u RX] %lld:%ld ttag %u guid %u", portId,
            qint64(timestamp.tv_sec), long(timestamp.tv_nsec), ttagId, guid);

    const quint64 key = makeKey(guid, ttagId);
    QMutexLocker locker(&lock_);
    const qint64 now = clock_();

    const auto sent = txHash_.constFind(key);
    if (sent != txHash_.constEnd()) {
        const Record tx = *sent;
        txHash_.erase(sent);
        if (now - tx.savedMs <= kTxLifeMs) {
            addSample(portId, key, nanoseconds(timestamp) - tx.timeNs);
            return true;
        }
    }

    // Of a repeated packet the first copy counts
    const auto arrival = rxHash_.constFind(key);
    if (arrival != rxHash_.constEnd()) {
        if (now - arrival->savedMs <= kRxLifeMs)
            return false;
    } else if (rxHash_.size() >= kMaxPendingRx) {
        warnLimit("received packets waiting");
        return false;
    }
    rxHash_.insert(key, {{nanoseconds(timestamp), now}, portId});
    return true;
}

void StreamTiming::addSample(uint rxPort, quint64 key, qint64 delayNs)
{
    const quint32 stream = quint32(key & 0x00FFFFFF) << 8 | txPortOfKey(key);
    QMap<quint32, LatencyStats> &streams = timing_[rxPort];
    auto it = streams.find(stream);
    if (it == streams.end()) {
        if (streams.size() >= kMaxTimedStreams) {
            warnLimit("streams timed on a port");
            return;
        }
        it = streams.insert(stream, LatencyStats());
    }
    it->add(delayNs);

    timingDebug("[%u/%u/%u] delay %lld ns", rxPort, stream >> 8,
            txPortOfKey(key), delayNs);
}

void StreamTiming::warnLimit(const char *what)
{
    if (!limitWarned_)
        qWarning("Stream latency: too many %s, the rest is not measured", what);
    limitWarned_ = true;
}

LatencySummary StreamTiming::stats(uint portId, uint guid)
{
    Q_ASSERT(guid <= SignProtocol::kMaxGuid);

    LatencyStats sum;
    QMutexLocker locker(&lock_);
    const auto port = timing_.constFind(portId);
    if (port != timing_.constEnd()) {
        for (auto it = port->lowerBound(guid << 8);
                it != port->constEnd() && it.key() >> 8 == guid; ++it)
            sum.add(it.value());
    }
    return sum.summary();
}

void StreamTiming::clear(uint portId, uint guid)
{
    const bool all = guid >= SignProtocol::kInvalidGuid;
    QMutexLocker locker(&lock_);

    rxHash_.removeIf([&](QHash<quint64, Arrival>::iterator i) {
        return i->portId == portId
            && (all || uint(i.key() & 0x00FFFFFF) == guid);
    });

    if (all)
        timing_.remove(portId);
    else if (timing_.contains(portId))
        timing_[portId].removeIf(
            [&](QMap<quint32, LatencyStats>::iterator i) {
                return i.key() >> 8 == guid;
            });
}

void StreamTiming::newJob(uint txPort)
{
    const uint port = txPort & 0xFF; // as in the signature
    QMutexLocker locker(&lock_);

    txHash_.removeIf([&](QHash<quint64, Record>::iterator i) {
        return txPortOfKey(i.key()) == port;
    });
    rxHash_.removeIf([&](QHash<quint64, Arrival>::iterator i) {
        return txPortOfKey(i.key()) == port;
    });
    for (QMap<quint32, LatencyStats> &streams : timing_)
        streams.removeIf([&](QMap<quint32, LatencyStats>::iterator i) {
            return (i.key() & 0xFF) == port;
        });
}

void StreamTiming::expire()
{
    QMutexLocker locker(&lock_);
    const qint64 now = clock_();

    const qsizetype lost = txHash_.removeIf(
        [&](QHash<quint64, Record>::iterator i) {
            return now - i->savedMs > kTxLifeMs;
        });
    rxHash_.removeIf([&](QHash<quint64, Arrival>::iterator i) {
        return now - i->savedMs > kRxLifeMs;
    });

    if (lost)
        qDebug("Latency garbage collected %lld stale tx timing records",
                qlonglong(lost));
}

StreamTiming* StreamTiming::instance()
{
    static StreamTiming *instance{nullptr};

    // XXX: As of this writing, AbstractPort constructor is the first one
    // to call this - hence this singleton is created when the first port
    // is created
    if (!instance)
        instance = new StreamTiming(monotonicMs, QCoreApplication::instance());

    return instance;
}
