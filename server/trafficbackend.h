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

#ifndef _TRAFFIC_BACKEND_H
#define _TRAFFIC_BACKEND_H

// The contract of a traffic engine in drone, and the life cycle of its jobs
// (ADR-0005)

#include "enginecapabilities.h"

#include <QList>
#include <QString>

#include <optional>

enum class JobState { Draft, Validating, Preparing, Running, Stopping,
                      Completed, Failed, Cancelled };

class JobLifecycle {
public:
    JobState state() const { return state_; }

    // false, and no change, if the transition is not legal
    bool moveTo(JobState next, const QString &reason = {})
    {
        if (!isLegal(state_, next))
            return false;
        state_ = next;
        reason_ = reason;
        return true;
    }

    QString reason() const { return reason_; }

private:
    static bool isLegal(JobState from, JobState to)
    {
        using S = JobState;
        const bool ends = to == S::Failed || to == S::Cancelled;
        switch (from) {
        case S::Draft: return to == S::Validating || to == S::Cancelled;
        case S::Validating: return to == S::Preparing || ends;
        case S::Preparing: return to == S::Running || ends;
        case S::Running:
            return to == S::Stopping || to == S::Completed || ends;
        case S::Stopping: return to == S::Completed || ends;
        case S::Completed:
        case S::Failed:
        case S::Cancelled: break; // final
        }
        return false;
    }

    JobState state_ = JobState::Draft;
    QString reason_;
};

// warning: it was done, but there is something to say (an unresolved MAC)
struct BackendResult { bool ok = true; QString error, warning; };

struct BackendStats {
    quint64 txAttempts = 0, txPkts = 0, txFailures = 0, txBytes = 0, rxPkts = 0,
            rxBytes = 0;
    QString source;                       // "software" | "hardware" | "engine"
    QString timestampSource;
};

// One per port, which keeps the streams; used under the lock of the port. The
// const methods run under the read lock, so they change nothing. Two methods can
// also be called without the lock, from any thread, and do not wait:
// requestStop() and isStarting(). Whoever calls them so has to keep a start()
// from running meanwhile.
class TrafficBackend {
public:
    virtual ~TrafficBackend() = default;
    virtual EngineCapabilities capabilities() const = 0;
    virtual QList<ValidationIssue> validate() const = 0;
    virtual BackendResult prepare() = 0;
    virtual BackendResult start() = 0;
    virtual BackendResult stop() = 0;     // idempotent
    virtual BackendStats snapshot() const = 0;
    virtual JobState state() const = 0;
    virtual void cleanup() = 0;           // idempotent

    // For an engine that starts, stops or fails on its own time
    virtual bool isStarting() const { return false; }
    // idempotent, does not block; true if there was a transmit to stop
    virtual bool requestStop() { return false; }
    // why the last transmission broke; empty if it did not
    virtual QString failure() const { return {}; }

    // TCP connections, for an engine that has them. A prepareAstf() is started
    // with start()
    virtual BackendResult prepareAstf(const OstProto::AstfProfile &)
    {
        return {false, "this engine has no TCP connections", {}};
    }
    // Ids of the ports that they take, all of one server; empty: it has none
    virtual QList<int> astfPorts() const { return {}; }
    // Id of the port whose connections take them now, or -1. Needs no lock of
    // any port and does not wait
    virtual int astfPort() const { return -1; }
    // Of the last start of this port, if it was of connections
    virtual std::optional<OstProto::AstfStats> astfStats() const
    {
        return std::nullopt;
    }
};

#endif
