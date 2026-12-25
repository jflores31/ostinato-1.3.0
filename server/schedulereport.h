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

#ifndef _SCHEDULE_REPORT_H
#define _SCHEDULE_REPORT_H

#include "packetlistcount.h"

#include <QList>
#include <QtGlobal>

#include <algorithm>
#include <optional>

// What the schedule of an interleaved port gives to each of its streams,
// computed from the turn that drone builds and repeats; nothing is sent

struct StreamShare {
    double targetPps = 0;               // 0: at top speed
    double scheduledPps = 0;
    std::optional<double> deviationPct; // none at top speed
    quint64 packets = 0;                // in a turn
    quint64 maxGapNs = 0;               // between packets, or bursts
    bool starved = false;               // maxGapNs over twice its period
};

struct ScheduleReport {
    QList<StreamShare> streams;
    quint64 turnNs = 0;
    double fairness = 1;                // Jain
    double lineLoadPct = 0;             // 0 without wireNs
    quint64 orderHash = 0;              // FNV-1a 64
};

constexpr quint64 kMaxReportPackets = 10'000'000;
// Steps of the turn by streams: each step looks at every stream
constexpr quint64 kMaxReportVisits = 1'000'000'000;

// wireNs: ns on the wire of a frame of each stream; empty if not known.
// Nothing if the turn is over those limits
inline std::optional<ScheduleReport> interleavedScheduleReport(
    const QList<InterleavedRate> &rates, const QList<double> &wireNs = {},
    bool exactRates = false)
{
    constexpr quint64 kNsPerSec = 1000000000;
    constexpr double kMaxTurnNs = 1e19; // so that it fits in 64 bits

    const InterleavedPlan plan = interleavedPlan(rates, exactRates);
    // Before the walk: with bursts of no packet it would not reach the limit
    // of packets
    const qsizetype n = plan.streams.size();
    if (plan.durationNs / plan.minGap > kMaxReportVisits / quint64(qMax(n, 1)))
        return std::nullopt;

    QList<StreamShare> shares(n);
    QList<quint64> lastNs(n, 0), gapNs(n, 0);
    quint64 total = 0;
    quint64 hash = Q_UINT64_C(14695981039346656037);
    const bool complete = forEachInterleavedPacket(plan.streams, plan.minGap,
        plan.durationNs / kNsPerSec, plan.durationNs % kNsPerSec,
        [&](int i, quint64, quint64 sec, quint64 nsec, quint64, quint64) {
            if (total == kMaxReportPackets)
                return InterleavedVisit::Stop;
            total++;
            // Every stream sends its first packet at time 0
            const quint64 now = sec * kNsPerSec + nsec;
            gapNs[i] = qMax(gapNs.at(i), now - lastNs.at(i));
            lastNs[i] = now;
            shares[i].packets++;
            for (int shift = 0; shift < 32; shift += 8) {
                hash ^= (quint32(i) >> shift) & 0xff;
                hash *= Q_UINT64_C(1099511628211);
            }
            return InterleavedVisit::Added;
        });
    if (!complete)
        return std::nullopt;

    // drone sends the list in order and no faster than the line: what does not
    // fit in the turn makes it longer
    double busyNs = 0;
    for (qsizetype i = 0; i < n; i++)
        busyNs += double(shares.at(i).packets) * wireNs.value(i);
    busyNs = qMin(busyNs, kMaxTurnNs);

    ScheduleReport report;
    report.orderHash = hash;
    report.lineLoadPct = busyNs / double(plan.durationNs) * 100;
    report.turnNs = qMax(plan.durationNs, quint64(busyNs));
    const double stretch = double(report.turnNs) / double(plan.durationNs);

    const bool topSpeedOnly = std::all_of(
        rates.cbegin(), rates.cend(), [](const InterleavedRate &r) {
            return interleavedUsableRate(r.rate) == 0;
        });
    double sum = 0, sumSquares = 0;
    int counted = 0;
    for (qsizetype i = 0; i < n; i++) {
        StreamShare &share = shares[i];
        const double rate = interleavedUsableRate(rates.at(i).rate);
        share.targetPps = rate * double(plan.streams.at(i).burstSize);
        share.scheduledPps =
            double(share.packets) * 1e9 / double(report.turnNs);
        // Also from its last packet of a turn to the first of the next one
        if (share.packets) {
            const quint64 gap =
                qMax(gapNs.at(i), plan.durationNs - lastNs.at(i));
            share.maxGapNs = quint64(double(gap) * stretch);
        }
        share.starved = rate > 0 && double(share.maxGapNs) > 2e9 / rate;

        double x = share.scheduledPps;
        if (share.targetPps > 0) {
            x /= share.targetPps;
            share.deviationPct = (x - 1) * 100;
        } else if (!topSpeedOnly) {
            continue;
        }
        sum += x;
        sumSquares += x * x;
        counted++;
    }
    if (sumSquares > 0)
        report.fairness = sum * sum / (counted * sumSquares);
    report.streams = shares;
    return report;
}

#endif
