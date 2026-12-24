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

#ifndef _SERVER_ENGINE_PORT_H
#define _SERVER_ENGINE_PORT_H

#include "abstractport.h"

#include <QBuffer>
#include <QMutex>

// Of all the transmissions of an engine
struct EngineCounters
{
    quint64 txPkts = 0, txBytes = 0, rxPkts = 0, rxBytes = 0, txFailures = 0,
            rxErrors = 0;
};

// What an EnginePort shows of the transmissions of its backend; thread safe
class EngineRun
{
public:
    virtual ~EngineRun() = default;
    virtual bool isTransmitting() const = 0;    // starting or running
    virtual EngineCounters counters() const = 0; // they never go down
    virtual double lastDuration() const = 0;    // seconds
    // per second; zeros unless it transmits
    virtual EngineCounters rates() const = 0;
};

// A port of an external engine: no pcap, no capture, no device emulation and no
// stream stats. Its backend does the transmit
class EnginePort : public AbstractPort
{
public:
    EnginePort(int id, const QString &name);

    void setEngine(const EngineRun *engine) { engine_ = engine; }

    bool hasExclusiveControl() override { return false; }
    bool setExclusiveControl(bool) override { return false; }
    bool setTrackStreamStats(bool enable) override;

    // No packet list: the backend makes its own job of the streams
    int updatePacketList() override;
    void clearPacketList() override {}
    void loopNextPacketSet(qint64, qint64, long, long) override {}
    bool appendToPacketList(long, long, const uchar *, int) override
    {
        return false;
    }
    void setPacketListLoopMode(bool, quint64, quint64) override {}
    bool setPacketListTtagMarkers(QList<uint>, uint) override { return false; }

    // Only through the backend (ADR-0005)
    void startTransmit() override {}
    void stopTransmit() override {}
    bool isTransmitOn() override;
    double lastTransmitDuration() override;

    void startCapture() override {}
    void stopCapture() override {}
    bool isCaptureOn() override { return false; }
    QIODevice* captureData() override;

    void startDeviceEmulation() override {}
    void stopDeviceEmulation() override {}
    int sendEmulationPacket(PacketBuffer *) override { return 0; }

    void stats(PortStats *stats) override;
    void resetStats() override;

private:
    void updateCounters();      // under statsMutex_

    const EngineRun *engine_ = nullptr;
    QMutex statsMutex_;         // two clients can read the stats at once
    QBuffer noCapture_;
};

#endif
