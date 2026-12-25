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

#include "pcapbackend.h"

#include "abstractport.h"
#include "framevalueattrib.h"
#include "protocolmanager.h"
#include "streambase.h"
#include "version.h"

#include <QSysInfo>

extern ProtocolManager *OstProtocolManager;

QString packetListErrorText(int errorFlags, quint64 memoryLimit,
                            const QString &safetyProblem)
{
    const auto flags = static_cast<FrameValueAttrib::ErrorFlags>(errorFlags);

    // The list is empty because of drone.ini: nothing else matters
    if (flags & (FrameValueAttrib::RateLimitError
                 | FrameValueAttrib::TargetError))
        return safetyProblem;

    if (flags & FrameValueAttrib::MemoryLimitError)
        return QString("Error building packet buffers - more than %1 MiB "
                       "needed, the packet list memory limit "
                       "(PacketList/MaxMemory in drone.ini)")
            .arg(memoryLimit >> 20);

    if (flags & FrameValueAttrib::OutOfMemoryError)
        return "Error building packet buffers - out of buffer memory";

    if (flags & FrameValueAttrib::TooManyStepsError)
        return "Error building packet buffers - the streams of the port take "
               "too many steps to build (very different rates on many "
               "streams, or frames of 4 bytes or less, which are not sent)";

    // If smac resolve fails, dmac will always fail - so check that first
    // and report only that so as not to confuse users (they may not realize
    // that without a source device, we have no ARP table to lookup for dmac)

    if (flags & FrameValueAttrib::UnresolvedSrcMacError)
        return "Source mac resolve failed for one or more "
               "streams - Device matching stream's source IP not found";

    if (flags & FrameValueAttrib::UnresolvedDstMacError)
        return "Destination mac resolve failed for one or more "
               "streams - possible ARP/ND failure";

    return QString();
}

PcapBackend::PcapBackend(AbstractPort *port) : port_(port) {}

PcapBackend::~PcapBackend()
{
    PcapBackend::cleanup();
}

// The manifest of 1.3.0 with the version, the platform and the protocols of
// this drone; nothing of it is read from the port
EngineCapabilities PcapBackend::capabilities() const
{
    EngineCapabilities caps = pcapCapabilities();
    caps.engineVersion = version;
#ifdef Q_OS_WIN
    const QString os = "windows";
#else
    const QString os = QSysInfo::kernelType();
#endif
    caps.platforms = {os + '-' + QSysInfo::buildCpuArchitecture()};
    caps.protocols.clear();
    const auto *protocols = OstProto::Protocol_k_descriptor();
    for (int i = 0; i < protocols->value_count(); i++) {
        const int number = protocols->value(i)->number();
        if (OstProtocolManager->isRegisteredProtocol(number))
            caps.protocols.append(number);
    }
    return caps;
}

QList<ValidationIssue> PcapBackend::validate() const
{
    OstProto::StreamConfigList streams;
    for (int i = 0; i < port_->streamCount(); i++)
        port_->streamAtIndex(i)->protoDataCopyInto(*streams.add_stream());
    return validateStreams(capabilities(), streams);
}

BackendResult PcapBackend::prepare()
{
    if (state() == JobState::Running)
        return {false, "the port is transmitting", {}};

    job_ = JobLifecycle();
    job_.moveTo(JobState::Validating);

    // Something else must not be sent in place of what a client that does not
    // validate asks for. Also with a list the build RPC already made
    const EngineCapabilities engine = capabilities();
    for (int i = 0; i < port_->streamCount(); i++) {
        const StreamBase *stream = port_->streamAtIndex(i);
        if (!stream->isEnabled())
            continue;
        OstProto::StreamConfigList one;
        stream->protoDataCopyInto(*one.add_stream());
        const QList<ValidationIssue> refused = refusedStreams(engine, one);
        if (refused.isEmpty())
            continue;
        const QString text = QStringLiteral("stream %1: %2")
            .arg(stream->id()).arg(refused.first().reason);
        port_->setDirty(); // so that no list made of it is ever sent
        job_.moveTo(JobState::Failed, text);
        return {false, text, {}};
    }

    job_.moveTo(JobState::Preparing);

    BackendResult result;
    if (port_->isDirty()) {
        const int error = port_->updatePacketList();
        const QString text = packetListErrorText(
            error, port_->packetListMemoryLimit(), port_->safetyProblem());
        // The list was emptied: nothing to transmit
        if (error & FrameValueAttrib::kPacketListErrors) {
            job_.moveTo(JobState::Failed, text);
            return {false, text, {}};
        }
        result.warning = text;
    }
    return result;
}

BackendResult PcapBackend::start()
{
    if (job_.state() != JobState::Preparing || port_->isDirty())
        return {false, "the packet list of the port is not prepared", {}};

    port_->startTransmit();
    job_.moveTo(JobState::Running);
    return {};
}

BackendResult PcapBackend::stop()
{
    if (job_.state() != JobState::Running)
        return {};

    // A port that already ended is only recorded
    if (port_->isTransmitOn()) {
        job_.moveTo(JobState::Stopping);
        port_->stopTransmit();
    }
    job_.moveTo(JobState::Completed);
    return {};
}

BackendStats PcapBackend::snapshot() const
{
    AbstractPort::PortStats stats;
    port_->stats(&stats);
    return {stats.txAttempts, stats.txPkts, stats.txFailures, stats.txBytes,
            stats.rxPkts, stats.rxBytes, "software", "software"};
}

// Changes nothing: two connections can be here under the read lock
JobState PcapBackend::state() const
{
    const JobState state = job_.state();
    return state == JobState::Running && !port_->isTransmitOn()
        ? JobState::Completed : state;
}

// Not job_, which is used under the lock of the port: state() sees the port off,
// and stop() records it
bool PcapBackend::requestStop()
{
    return port_->requestStop();
}

// The packet list stays: a start with no changes uses it again
void PcapBackend::cleanup()
{
    stop();
}
