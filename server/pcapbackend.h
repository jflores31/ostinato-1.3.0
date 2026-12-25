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

#ifndef _SERVER_PCAP_BACKEND_H
#define _SERVER_PCAP_BACKEND_H

#include "trafficbackend.h"

class AbstractPort;

// What went wrong in AbstractPort::updatePacketList(), with no "Port N: " nor
// line end; empty without an error. safetyProblem: AbstractPort::safetyProblem()
QString packetListErrorText(int errorFlags, quint64 memoryLimit,
                            const QString &safetyProblem = {});

// The libpcap/Npcap engine of one port. It does not own the port, which must
// outlive it
class PcapBackend final : public TrafficBackend {
public:
    explicit PcapBackend(AbstractPort *port);
    ~PcapBackend() override;   // cleanup()

    EngineCapabilities capabilities() const override;
    QList<ValidationIssue> validate() const override;
    BackendResult prepare() override;
    BackendResult start() override;
    BackendResult stop() override;
    BackendStats snapshot() const override;
    JobState state() const override;
    void cleanup() override;
    bool requestStop() override;

private:
    AbstractPort *port_;
    JobLifecycle job_;
};

#endif
