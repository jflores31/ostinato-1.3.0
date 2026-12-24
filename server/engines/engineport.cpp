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

#include "engineport.h"

EnginePort::EnginePort(int id, const QString &name)
    : AbstractPort(id, name.toUtf8().constData())
{
}

bool EnginePort::setTrackStreamStats(bool enable)
{
    data_.set_is_tracking_stream_stats(false);
    return !enable;
}

int EnginePort::updatePacketList()
{
    setClean();
    return 0;
}

bool EnginePort::isTransmitOn()
{
    return engine_ && engine_->isTransmitting();
}

double EnginePort::lastTransmitDuration()
{
    return engine_ ? engine_->lastDuration() : 0;
}

QIODevice* EnginePort::captureData()
{
    if (!noCapture_.isOpen())
        noCapture_.open(QIODevice::ReadOnly);
    return &noCapture_;
}

void EnginePort::stats(PortStats *stats)
{
    QMutexLocker lock(&statsMutex_);
    updateCounters();
    AbstractPort::stats(stats);
}

void EnginePort::resetStats()
{
    QMutexLocker lock(&statsMutex_);
    updateCounters();
    AbstractPort::resetStats();
}

void EnginePort::updateCounters()
{
    if (!engine_)
        return;
    const EngineCounters counters = engine_->counters();
    stats_.txPkts = counters.txPkts;
    stats_.txBytes = counters.txBytes;
    stats_.rxPkts = counters.rxPkts;
    stats_.rxBytes = counters.rxBytes;
    stats_.rxErrors = counters.rxErrors;
    stats_.txFailures = counters.txFailures;
    stats_.txAttempts = counters.txPkts + counters.txFailures;

    const EngineCounters rates = engine_->rates();
    stats_.txPps = rates.txPkts;
    stats_.txBps = rates.txBytes;
    stats_.rxPps = rates.rxPkts;
    stats_.rxBps = rates.rxBytes;
}
