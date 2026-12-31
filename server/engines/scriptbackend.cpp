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

#include "scriptbackend.h"

#include "framevalueattrib.h"
#include "jobstore.h"
#include "packetlistcount.h"    // interleavedUsableRate()
#include "pcapbackend.h"    // packetListErrorText()
#include "protocolmanager.h"
#include "settings.h"
#include "streambase.h"

#include <QSettings>

#include <algorithm>

extern ProtocolManager *OstProtocolManager;

namespace {

// of the lines of a script, in the order of EngineCounters
const QStringList kCounters{"opackets", "obytes", "ipackets", "ibytes",
                            "oerrors", "ierrors"};

EngineCounters countersOf(const QList<quint64> &values)
{
    return {values.value(0), values.value(1), values.value(2), values.value(3),
            values.value(4), values.value(5)};
}

// Why Safety/ of drone.ini refuses the streams; empty if it does not. drone
// does not see what an engine sends, but its frames are of fixed length, so the
// rates of the streams tell how much, and their bursts what goes out at once
QString safetyRefusal(const SafetyPolicy &safety,
                      const QList<const StreamBase*> &streams,
                      OstProto::TransmitMode mode)
{
    if (!safety.targets.isEmpty())
        return QString("drone cannot see the frames of this engine, and %1 in "
                       "drone.ini sets a limit")
            .arg(kSafetyAllowedTargetsKey);

    const bool interleaved = mode == OstProto::kInterleavedTransmit;
    bool loop = false;
    double packets = 0, bytes = 0;  // per second, of all the streams
    TrafficBacklog atOnce;  // interleaved: a frame of each stream
    QByteArray frame(kMaxDronePktSize, 0);
    for (const StreamBase *stream : streamsToSend(streams, mode, &loop)) {
        const bool bursts = stream->sendUnit() == StreamBase::e_su_bursts;
        const double rate = interleavedUsableRate(
                bursts ? stream->burstRate() : stream->packetRate())
            * (bursts ? double(stream->burstSize()) : 1);   // packets/s
        const double wireBytes = double(AbstractPort::wireBytes(
            stream->frameValue(reinterpret_cast<uchar*>(frame.data()),
                               int(frame.size()), 0)));
        const double streamBytes = rate * wireBytes;
        packets += rate;
        bytes += streamBytes;
        atOnce.append(TrafficBacklog::frame(wireBytes));

        // One at a time in sequential mode; a rate of 0 is top speed in both
        if (!interleaved || rate == 0) {
            QString problem = safety.rateProblem(rate, streamBytes,
                                                 rate > 0 ? 1 : 0);
            // The frames of a burst go out together
            if (problem.isEmpty() && !interleaved) {
                TrafficBacklog burst = TrafficBacklog::frame(wireBytes);
                burst.repeat(bursts ? double(stream->burstSize()) : 1);
                problem = safety.togetherProblem(burst);
            }
            if (!problem.isEmpty())
                return QString("stream %1 %2")
                    .arg(QString::number(stream->id()), problem);
        }
    }

    if (interleaved && packets > 0) {
        QString problem = safety.rateProblem(packets, bytes, 1);
        if (problem.isEmpty())
            problem = safety.togetherProblem(atOnce);
        if (!problem.isEmpty())
            return "the schedule of the port " + problem;
    }
    return QString();
}

} // namespace

ScriptBackend::ScriptBackend(EnginePort *port)
    : port_(port)
{
    port_->setEngine(this);
}

ScriptBackend::~ScriptBackend()
{
    ScriptBackend::cleanup();
    port_->setEngine(nullptr);
}

QList<const StreamBase*> ScriptBackend::streams() const
{
    QList<const StreamBase*> streams;
    for (int i = 0; i < port_->streamCount(); i++)
        streams.append(port_->streamAtIndex(i));
    return streams;
}

QList<ValidationIssue> ScriptBackend::validate() const
{
    OstProto::StreamConfigList config;
    for (const StreamBase *stream : streams())
        stream->protoDataCopyInto(*config.add_stream());
    QList<ValidationIssue> issues = validateStreams(capabilities(), config);
    if (!issues.isEmpty())
        return issues;

    OstProto::Port port;
    port_->protoDataCopyInto(&port);
    QString problem, code;
    makeJob(streams(), port.transmit_mode(), &problem, &code);
    if (!problem.isEmpty())
        issues.append({code, {}, problem, {}});
    return issues;
}

BackendResult ScriptBackend::prepare()
{
    if (isTransmitting())
        return {false, "the port is transmitting", {}};
    stop();         // the script of a transmission that failed may still run
    retire();
    script_.clear();
    otherCounters_.clear();     // after retire(), which reads it
    job_ = JobLifecycle();
    job_.moveTo(JobState::Validating);

    const auto fail = [this](const QString &text) {
        job_.moveTo(JobState::Failed, text);
        return BackendResult{false, text, {}};
    };
    const EngineCapabilities engine = capabilities();
    const QList<const StreamBase*> all = streams();
    int errorFlags = 0;
    QByteArray buf(kMaxDronePktSize, 0);
    for (const StreamBase *stream : all) {
        if (!stream->isEnabled())
            continue;
        OstProto::StreamConfigList one;
        stream->protoDataCopyInto(*one.add_stream());
        const QList<ValidationIssue> refused = validateStreams(engine, one);
        if (!refused.isEmpty())
            return fail(QStringLiteral("stream %1: %2")
                        .arg(stream->id()).arg(refused.first().reason));
        FrameValueAttrib attrib;
        stream->frameValue(reinterpret_cast<uchar*>(buf.data()),
                           int(buf.size()), 0, &attrib);
        errorFlags |= int(attrib.errorFlags);
    }

    OstProto::Port port;
    port_->protoDataCopyInto(&port);
    const QString refusal = safetyRefusal(port_->safetyPolicy(), all,
                                          port.transmit_mode());
    if (!refusal.isEmpty())
        return fail(refusal);
    job_.moveTo(JobState::Preparing);

    QString problem, code;
    const QByteArray script =
        makeJob(all, port.transmit_mode(), &problem, &code);
    if (!problem.isEmpty())
        return fail(problem);
    script_ = script;
    port_->updatePacketList();      // nothing is left to apply
    return {true, {}, packetListErrorText(errorFlags, 0)};
}

void ScriptBackend::prepareOther(const QByteArray &job,
                                 const QStringList &counters)
{
    stop();
    retire();
    script_ = job;
    otherCounters_ = counters;
    job_ = JobLifecycle();
    job_.moveTo(JobState::Validating);
    job_.moveTo(JobState::Preparing);
}

BackendResult ScriptBackend::refuseOther(const QString &why)
{
    // With no run to keep, the state of the port says it
    if (!run_) {
        job_ = JobLifecycle();
        job_.moveTo(JobState::Validating);
        job_.moveTo(JobState::Failed, why);
    }
    return {false, why, {}};
}

BackendResult ScriptBackend::start()
{
    // The changes of the streams that are not applied do not stop another job
    if (run_ || job_.state() != JobState::Preparing
            || (otherCounters_.isEmpty() && port_->isDirty()))
        return {false, "the streams of the port are not prepared", {}};

    if (script_.isEmpty()) {    // nothing to send: done at once
        job_.moveTo(JobState::Running);
        job_.moveTo(JobState::Completed);
        return {};
    }

    EngineScriptSpec spec = scriptSpec();
    if (jobStore_) {
        spec.onStarted = [store = jobStore_,
                          port = QString::fromUtf8(port_->name()),
                          program = spec.program](qint64 pid) {
            return store->add(port, program, pid);
        };
    }
    auto run = std::make_shared<EngineScript>(spec,
        otherCounters_.isEmpty() ? kCounters : otherCounters_);
    stopAskedOfRun_ = false;
    const QString why = run->start(script_);
    if (!why.isEmpty()) {
        job_.moveTo(JobState::Failed, why);
        return {false, why, {}};
    }
    QMutexLocker lock(&runMutex_);
    run_ = std::move(run);
    return {};
}

std::shared_ptr<EngineScript> ScriptBackend::sharedRun() const
{
    QMutexLocker lock(&runMutex_);
    return run_;
}

bool ScriptBackend::requestStop()
{
    const std::shared_ptr<EngineScript> run = sharedRun();
    if (!run)
        return false;
    const bool sending = run->requestStop();
    if (run->stopRequested())   // kept: waitForEnd() forgets it
        stopAskedOfRun_ = true;
    return sending;
}

// Waits for the final counters. What broke is told by the call that stops
BackendResult ScriptBackend::stop()
{
    requestStop();
    if (!run_ || !run_->stopRequested())
        return {};
    run_->waitForEnd();
    const QString why = failure();
    if (why.isEmpty())
        return {};
    return {false, why, {}};
}

QString ScriptBackend::failure() const
{
    return run_ ? run_->failure() : QString();
}

JobState ScriptBackend::state() const
{
    return run_ ? run_->state() : job_.state();
}

bool ScriptBackend::isStarting() const
{
    const std::shared_ptr<EngineScript> run = sharedRun();
    return run && run->isStarting();
}

bool ScriptBackend::isTransmitting() const
{
    // only a script that was started is Preparing with a run_
    const JobState now = state();
    return run_ && (now == JobState::Preparing || now == JobState::Running);
}

EngineCounters ScriptBackend::counters() const
{
    EngineCounters sum = total_;
    if (run_ && otherCounters_.isEmpty()) {
        const EngineCounters c = countersOf(run_->counters());
        sum = {sum.txPkts + c.txPkts, sum.txBytes + c.txBytes,
               sum.rxPkts + c.rxPkts, sum.rxBytes + c.rxBytes,
               sum.txFailures + c.txFailures, sum.rxErrors + c.rxErrors};
    }
    return sum;
}

double ScriptBackend::lastDuration() const
{
    return run_ ? run_->seconds() : lastSeconds_;
}

EngineCounters ScriptBackend::rates() const
{
    return run_ && otherCounters_.isEmpty() ? countersOf(run_->rates())
                                            : EngineCounters();
}

void ScriptBackend::retire()
{
    if (!run_)
        return;
    total_ = counters();
    lastSeconds_ = lastDuration();
    // The run has ended: stop() waited for it. So a copy that another thread
    // still holds can be destroyed there without waiting for a process
    std::shared_ptr<EngineScript> old;  // destroyed outside the mutex
    QMutexLocker lock(&runMutex_);
    old.swap(run_);
}

BackendStats ScriptBackend::snapshot() const
{
    AbstractPort::PortStats stats;
    port_->stats(&stats);
    return {stats.txAttempts, stats.txPkts, stats.txFailures, stats.txBytes,
            stats.rxPkts, stats.rxBytes, "engine", "none"};
}

void ScriptBackend::cleanup()
{
    stop();
}

QList<const StreamBase*> streamsToSend(const QList<const StreamBase*> &streams,
                                       OstProto::TransmitMode mode, bool *loop)
{
    QList<const StreamBase*> enabled;
    for (const StreamBase *stream : streams) {
        if (stream->isEnabled())
            enabled.append(stream);
    }
    std::sort(enabled.begin(), enabled.end(),
              [](const StreamBase *a, const StreamBase *b) {
        return StreamBase::StreamLessThan(const_cast<StreamBase*>(a),
                                          const_cast<StreamBase*>(b));
    });

    *loop = false;
    if (mode == OstProto::kInterleavedTransmit)
        return enabled;
    QList<const StreamBase*> sent;
    for (const StreamBase *stream : std::as_const(enabled)) {
        if (stream->frameCount() > 0)
            sent.append(stream);
        *loop = stream->nextWhat() == StreamBase::e_nw_goto_id;
        if (*loop || stream->nextWhat() == StreamBase::e_nw_stop)
            break;
    }
    return sent;
}

QList<int> registeredProtocols()
{
    QList<int> numbers;
    const auto *protocols = OstProto::Protocol_k_descriptor();
    for (int i = 0; i < protocols->value_count(); i++) {
        const int number = protocols->value(i)->number();
        if (OstProtocolManager->isRegisteredProtocol(number))
            numbers.append(number);
    }
    return numbers;
}

QList<int> enginePorts(const QSettings &settings, const QString &key)
{
    QList<int> numbers;
    // "0,1" in the file is a list; in quotes, one text
    const QStringList items =
        settings.value(key).toStringList().join(',').split(',');
    for (const QString &item : items) {
        bool ok = false;
        const int number = item.trimmed().toInt(&ok);
        if (!ok || number < 0 || number > 255 || numbers.contains(number))
            return {};
        numbers.append(number);
    }
    return numbers;
}
