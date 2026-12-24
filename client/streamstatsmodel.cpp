/*
Copyright (C) 2016 Srivats P.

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

#include "streamstatsmodel.h"

#include "protocol.pb.h"
#include "xqlocale.h"

#include <QApplication>
#include <QBrush>
#include <QFont>
#include <QPalette>

#include <limits>

// XXX: Keep the enum in sync with it's string
enum {
    kTxPkts,
    kRxPkts,
    kTxBytes,
    kRxBytes,
    kMaxStreamStats
};
static QStringList statTitles = QStringList()
    << "Tx Pkts"
    << "Rx Pkts"
    << "Tx Bytes"
    << "Rx Bytes";

// XXX: Keep the enum in sync with it's string
// The sequence columns are shown only if a stream has sequence numbers, and the
// last two only if one has latency samples
enum {
    kAggrTxPkts,
    kAggrRxPkts,
    kAggrPktLoss,
    kAggrDuplicates,
    kAggrReordered,
    kAggrLate,
    kTxDuration,
    kAvgTxFrameRate,
    kAvgRxFrameRate,
    kAvgTxBitRate,
    kAvgRxBitRate,
    kAvgLatency,
    kAvgJitter,
    kP99Latency,
    kMaxIpdv,
    kMaxAggrStreamStats
};
static QStringList aggrStatTitles = QStringList()
    << "Total\nTx Pkts"
    << "Total\nRx Pkts"
    << "Total\nPkt Loss"
    << "Total\nDuplicates"
    << "Total\nReordered"
    << "Total\nLate"
    << "Duration\n(secs)"
    << "Avg\nTx PktRate"
    << "Avg\nRx PktRate"
    << "Avg\nTx BitRate"
    << "Avg\nRx BitRate"
    << "Avg\nLatency"
    << "Avg\nJitter"
    << "p99\nLatency"
    << "Max\nIPDV";

static const uint kAggrGuid = 0xffffffff;
static const int kSequenceStats = kAggrLate - kAggrDuplicates + 1;
static const int kLatencyStats = kMaxIpdv - kP99Latency + 1;

// Times of the network may not fit in qint64
static QString timeString(double ns)
{
    return XLocale().toTimeIntervalString(
        ns < 0x1p63 ? qint64(ns) : std::numeric_limits<qint64>::max());
}

// Also of INT64_MIN, which has no qint64 opposite
static quint64 magnitude(qint64 value)
{
    return value < 0 ? 0 - quint64(value) : quint64(value);
}

StreamStatsModel::StreamStatsModel(QObject *parent)
    : QAbstractTableModel(parent)
{
    clearStats();
}

int StreamStatsModel::rowCount(const QModelIndex &/*parent*/) const
{
    return guidList_.size();
}

int StreamStatsModel::columnCount(const QModelIndex &/*parent*/) const
{
    if (!portList_.size())
        return 0;

    return aggrColumns() + portList_.size() * kMaxStreamStats;
}

bool StreamStatsModel::hasSequence() const
{
    return aggrGuidStats_.value(kAggrGuid).hasSequence;
}

bool StreamStatsModel::hasLatency() const
{
    return aggrGuidStats_.value(kAggrGuid).hasLatency;
}

int StreamStatsModel::aggrColumns() const
{
    return kMaxAggrStreamStats - (hasSequence() ? 0 : kSequenceStats)
        - (hasLatency() ? 0 : kLatencyStats);
}

int StreamStatsModel::aggrStat(int column) const
{
    return !hasSequence() && column >= kAggrDuplicates
        ? column + kSequenceStats : column;
}

QVariant StreamStatsModel::headerData(
        int section, Qt::Orientation orientation, int role) const
{
    if (role == Qt::ToolTipRole && orientation == Qt::Horizontal
            && section < aggrColumns() && aggrStat(section) == kP99Latency)
        return tr("99% of the latency samples are within this time "
                  "(worst port).\n"
                  "Needs 100 samples, taken one per second.");

    if (role != Qt::DisplayRole)
        return QVariant();

    switch (orientation) {
    case Qt::Horizontal: // Column Header
        if (section < aggrColumns())
            return aggrStatTitles.at(aggrStat(section));

        section -= aggrColumns();
        return QString("Port %1-%2\n%3")
                        .arg(portList_.at(section/kMaxStreamStats).first)
                        .arg(portList_.at(section/kMaxStreamStats).second)
                        .arg(statTitles.at(section % kMaxStreamStats));
    case Qt::Vertical:   // Row Header
        if (section == (guidList_.size() - 1))
            return QString("GUID Total");
        return QString("Stream GUID %1")
                        .arg(guidList_.at(section));
    default:
        break;
    }
    return QVariant();
}

QVariant StreamStatsModel::data(const QModelIndex &index, int role) const
{
    if (role == Qt::TextAlignmentRole)
        return Qt::AlignRight;

    int portColumn = index.column() - aggrColumns();

    // Stylesheets typically don't use or set palette colors, so if
    // using one, don't use palette colors
    if ((role == Qt::BackgroundRole) && qApp->styleSheet().isEmpty()) {
        QPalette palette = QApplication::palette();
        if (index.row() == (guidList_.size() - 1)) // Aggregate Row
            return palette.dark();
        if (portColumn < 0)                        // Aggregate Column
            return palette.alternateBase();
        if ((portColumn/kMaxStreamStats) & 1)      // Color alternate Ports
            return palette.alternateBase();
    }

    Guid guid = guidList_.at(index.row());
    if ((role == Qt::ForegroundRole && qApp->styleSheet().isEmpty())) {
        QPalette palette = QApplication::palette();
        if ((index.column() == kAggrPktLoss)
                && aggrGuidStats_.value(guid).pktLoss)
            return palette.link();
        if (index.row() == (guidList_.size() - 1)) // Aggregate Row
            return palette.brightText();
    }

    if (role == Qt::FontRole ) {
        if (index.row() == (guidList_.size() - 1)) { // Aggregate Row
            QFont font;
            font.setBold(true);
            return font;
        }
    }

    if (role != Qt::DisplayRole)
        return QVariant();

    if (portColumn < 0) {
        int stat = aggrStat(index.column());
        switch (stat) {
        case kAggrRxPkts:
            return QString("%L1").arg(aggrGuidStats_.value(guid).rxPkts);
        case kAggrTxPkts:
            return QString("%L1").arg(aggrGuidStats_.value(guid).txPkts);
        case kAggrPktLoss:
            return QString("%L1").arg(aggrGuidStats_.value(guid).pktLoss);
        case kAggrDuplicates:
        case kAggrReordered:
        case kAggrLate: {
            const AggrGuidStats stats = aggrGuidStats_.value(guid);
            if (!stats.hasSequence)
                return QString("--");
            return QString("%L1").arg(stat == kAggrDuplicates ? stats.duplicates
                    : stat == kAggrReordered ? stats.reordered : stats.late);
        }
        case kTxDuration:
            return QString("%L1").arg(aggrGuidStats_.value(guid).txDuration);
        case kAvgTxFrameRate:
            return aggrGuidStats_.value(guid).txDuration <= 0 ? QString("-") :
                 XLocale().toPktRateString(
                    aggrGuidStats_.value(guid).txPkts
                        / aggrGuidStats_.value(guid).txDuration);
        case kAvgRxFrameRate:
            return aggrGuidStats_.value(guid).txDuration <= 0 ? QString("-") :
                 XLocale().toPktRateString(
                    aggrGuidStats_.value(guid).rxPkts
                        / aggrGuidStats_.value(guid).txDuration);
        case kAvgTxBitRate:
            return aggrGuidStats_.value(guid).txDuration <= 0 ? QString("-") :
                 XLocale().toBitRateString(
                    (aggrGuidStats_.value(guid).txBytes
                            + 24 * aggrGuidStats_.value(guid).txPkts) * 8
                        / aggrGuidStats_.value(guid).txDuration);
        case kAvgRxBitRate:
            return aggrGuidStats_.value(guid).txDuration <= 0 ? QString("-") :
                 XLocale().toBitRateString(
                    (aggrGuidStats_.value(guid).rxBytes
                            + 24 * aggrGuidStats_.value(guid).rxPkts) * 8
                        / aggrGuidStats_.value(guid).txDuration);
        case kAvgLatency:
        case kAvgJitter: {
            const AggrGuidStats stats = aggrGuidStats_.value(guid);
            const bool latency = stat == kAvgLatency;
            if (!stats.unweighted && stats.samples > 0) {
                const double weight = latency ? stats.samples : stats.pairs;
                const double sum = latency ? stats.weightedLatency
                                           : stats.weightedJitter;
                if (weight <= 0 || (latency && sum <= 0))
                    return QString("-");
                return timeString(sum / weight);
            }
            // As 1.3.0: every port with latency counts the same
            if (stats.latencyCount <= 0 || stats.latencySum <= 0)
                return QString("-");
            return XLocale().toTimeIntervalString(
                (latency ? stats.latencySum : stats.jitterSum)
                    / stats.latencyCount);
        }
        case kP99Latency:
        case kMaxIpdv: {
            const AggrGuidStats stats = aggrGuidStats_.value(guid);
            const std::optional<quint64> ns =
                stat == kP99Latency ? stats.p99Latency : stats.maxIpdv;
            return ns ? timeString(double(*ns)) : QString("--");
        }
        default:
            break;
        };
        return QVariant();
    }

    PortGroupPort pgp = portList_.at(portColumn/kMaxStreamStats);
    int stat = portColumn % kMaxStreamStats;

    switch (stat) {
    case kRxPkts:
        return QString("%L1").arg(streamStats_.value(guid).value(pgp).rxPkts);
    case kTxPkts:
        return QString("%L1").arg(streamStats_.value(guid).value(pgp).txPkts);
    case kRxBytes:
        return QString("%L1").arg(streamStats_.value(guid).value(pgp).rxBytes);
    case kTxBytes:
        return QString("%L1").arg(streamStats_.value(guid).value(pgp).txBytes);
    default:
        break;
    }

    return QVariant();
}

Qt::DropActions StreamStatsModel::supportedDropActions() const
{
    return Qt::IgnoreAction; // read-only model, doesn't accept any data
}

// --------------------------------------------- //
// Slots
// --------------------------------------------- //
void StreamStatsModel::clearStats()
{
#if QT_VERSION >= 0x040600
    beginResetModel();
#endif

    guidList_.clear();
    portList_.clear();
    streamStats_.clear();
    aggrGuidStats_.clear();

#if QT_VERSION >= 0x040600
    endResetModel();
#else
    reset();
#endif
}

void StreamStatsModel::appendStreamStatsList(
        quint32 portGroupId,
        const OstProto::StreamStatsList *stats)
{
    int n = stats->stream_stats_size();

#if QT_VERSION >= 0x040600
    beginResetModel();
#endif

    for (int i = 0; i < n; i++) {
        const OstProto::StreamStats &s = stats->stream_stats(i);
        PortGroupPort pgp = PortGroupPort(portGroupId, s.port_id().id());
        Guid guid = s.stream_guid().id();
        StreamStats &ss = streamStats_[guid][pgp];
        StreamStats &aggrPort = streamStats_[kAggrGuid][pgp];
        AggrGuidStats &aggrGuid = aggrGuidStats_[guid];
        AggrGuidStats &aggrAggr = aggrGuidStats_[kAggrGuid];

        ss.rxPkts = s.rx_pkts();
        ss.txPkts = s.tx_pkts();
        ss.rxBytes = s.rx_bytes();
        ss.txBytes = s.tx_bytes();
        ss.rxLatency = s.latency();
        ss.rxJitter = s.jitter();

        aggrPort.rxPkts += ss.rxPkts;
        aggrPort.txPkts += ss.txPkts;
        aggrPort.rxBytes += ss.rxBytes;
        aggrPort.txBytes += ss.txBytes;

        aggrGuid.rxPkts += ss.rxPkts;
        aggrGuid.txPkts += ss.txPkts;
        // With sequence numbers, a duplicate does not make up for a loss
        const quint64 received = s.has_rx_unique() ? s.rx_unique() : ss.rxPkts;
        aggrGuid.pktLoss += ss.txPkts - received;
        if (s.has_rx_unique()) {
            for (AggrGuidStats *aggr : {&aggrGuid, &aggrAggr}) {
                aggr->hasSequence = true;
                aggr->duplicates += s.rx_duplicates();
                aggr->reordered += s.rx_reordered();
                aggr->late += s.rx_late();
            }
        }
        const double samples = double(s.latency_samples());
        const double pairs = s.has_ipdv_min() && samples > 0 ? samples - 1 : 0;
        for (AggrGuidStats *aggr : {&aggrGuid, &aggrAggr}) {
            if (s.has_latency_samples()) {
                aggr->hasLatency = true;
                aggr->samples += samples;
                aggr->weightedLatency += samples * ss.rxLatency;
                aggr->pairs += pairs;
                aggr->weightedJitter += pairs * ss.rxJitter;
            } else if (ss.rxLatency) {
                aggr->unweighted = true;
            }
            if (s.has_latency_p99())
                aggr->p99Latency = std::max(aggr->p99Latency,
                        std::optional<quint64>(s.latency_p99()));
            if (s.has_ipdv_min())
                aggr->maxIpdv = std::max(aggr->maxIpdv,
                        std::optional<quint64>(std::max(
                            magnitude(s.ipdv_min()),
                            magnitude(s.ipdv_max()))));
        }
        aggrGuid.rxBytes += ss.rxBytes;
        aggrGuid.txBytes += ss.txBytes;
        if (s.tx_duration() > aggrGuid.txDuration)
            aggrGuid.txDuration = s.tx_duration(); // XXX: use largest or avg?
        if (ss.rxLatency) {
            aggrGuid.latencySum += ss.rxLatency;
            aggrGuid.jitterSum += ss.rxJitter;
            aggrGuid.latencyCount++;
        }

        aggrAggr.rxPkts += ss.rxPkts;
        aggrAggr.txPkts += ss.txPkts;
        aggrAggr.pktLoss += ss.txPkts - received;
        aggrAggr.rxBytes += ss.rxBytes;
        aggrAggr.txBytes += ss.txBytes;
        if (aggrGuid.txDuration > aggrAggr.txDuration)
            aggrAggr.txDuration = aggrGuid.txDuration;
        if (ss.rxLatency) {
            aggrAggr.latencySum += ss.rxLatency;
            aggrAggr.jitterSum += ss.rxJitter;
            aggrAggr.latencyCount++;
        }

        if (!portList_.contains(pgp))
            portList_.append(pgp);
        if (!guidList_.contains(guid))
            guidList_.append(guid);
    }

    if (guidList_.size() && !guidList_.contains(kAggrGuid))
        guidList_.append(kAggrGuid);

    std::sort(guidList_.begin(), guidList_.end());

#if QT_VERSION >= 0x040600
    endResetModel();
#else
    reset();
#endif

    // Prevent receiving any future updates from this sender
    disconnect(sender(), 0, this, 0);
}
