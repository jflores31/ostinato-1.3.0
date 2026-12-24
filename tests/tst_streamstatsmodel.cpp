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

// The per stream statistics table (client/streamstatsmodel.*): without
// sequence numbers it is that of 1.3.0; with them it has three more columns
// and duplicates do not hide loss. With latency samples it has two more, and
// the averages weigh each port by them

#include "streamstatsmodel.h"

#include "protocol.pb.h"
#include "xqlocale.h"

#include <QApplication>
#include <QtTest>

#include <limits>

namespace {

// What port `port` says of stream `guid`
OstProto::StreamStats *addStats(OstProto::StreamStatsList &list, uint port,
                                uint guid, quint64 tx, quint64 rx)
{
    OstProto::StreamStats *s = list.add_stream_stats();
    s->mutable_port_id()->set_id(port);
    s->mutable_stream_guid()->set_id(guid);
    s->set_tx_pkts(tx);
    s->set_rx_pkts(rx);
    s->set_tx_duration(2);
    return s;
}

void addSequence(OstProto::StreamStats *s, quint64 unique, quint64 duplicates,
                 quint64 reordered, quint64 late)
{
    s->set_rx_unique(unique);
    s->set_rx_duplicates(duplicates);
    s->set_rx_reordered(reordered);
    s->set_rx_late(late);
}

const QStringList aggregateTitles{
    "Total\nTx Pkts", "Total\nRx Pkts", "Total\nPkt Loss", "Duration\n(secs)",
    "Avg\nTx PktRate", "Avg\nRx PktRate", "Avg\nTx BitRate",
    "Avg\nRx BitRate", "Avg\nLatency", "Avg\nJitter"};
const QStringList sequenceTitles{
    "Total\nDuplicates", "Total\nReordered", "Total\nLate"};
const QStringList latencyTitles{"p99\nLatency", "Max\nIPDV"};

QStringList titles(const StreamStatsModel &model)
{
    QStringList list;
    for (int i = 0; i < model.columnCount(); i++)
        list << model.headerData(i, Qt::Horizontal).toString();
    return list;
}

// Of the two ports of the tests, those of port group 0
QStringList expectedTitles(bool sequences, bool latency = false)
{
    QStringList list = aggregateTitles;
    if (latency)
        list << latencyTitles;
    if (sequences)
        for (int i = 0; i < sequenceTitles.size(); i++)
            list.insert(3 + i, sequenceTitles.at(i));
    for (int port = 0; port < 2; port++)
        for (const char *stat : {"Tx Pkts", "Rx Pkts", "Tx Bytes",
                                 "Rx Bytes"})
            list << QString("Port 0-%1\n%2").arg(port).arg(stat);
    return list;
}

QModelIndex cellIndex(const StreamStatsModel &model, const QString &row,
                      const QString &title)
{
    for (int i = 0; i < model.rowCount(); i++)
        if (model.headerData(i, Qt::Vertical).toString() == row)
            return model.index(i, int(titles(model).indexOf(title)));
    return QModelIndex();
}

QString cell(const StreamStatsModel &model, const QString &row,
             const QString &title)
{
    return model.data(cellIndex(model, row, title)).toString();
}

QString number(qint64 value)
{
    return QString("%L1").arg(value);
}

// GUID 1: 100 sent by port 0; port 1 gets 102, 97 of them different.
// GUID 2, not numbered: 50 sent, 40 received
OstProto::StreamStatsList numberedReply()
{
    OstProto::StreamStatsList list;
    addStats(list, 0, 1, 100, 0);
    addSequence(addStats(list, 1, 1, 0, 102), 97, 5, 2, 1);
    addStats(list, 0, 2, 50, 0);
    addStats(list, 1, 2, 0, 40);
    return list;
}

OstProto::StreamStatsList plainReply()
{
    OstProto::StreamStatsList list;
    for (uint guid = 1; guid <= 2; guid++) {
        addStats(list, 0, guid, 1000, 0);
        addStats(list, 1, guid, 0, 990);
    }
    return list;
}

// Latency of a port as a 1.3.0 drone sends it
void addLatency(OstProto::StreamStats *s, quint64 latency, quint64 jitter)
{
    s->set_latency(latency);
    s->set_jitter(jitter);
}

// ... and with the samples of this version
void addSamples(OstProto::StreamStats *s, quint64 latency, quint64 jitter,
                quint64 samples)
{
    addLatency(s, latency, jitter);
    s->set_latency_samples(samples);
}

void addIpdv(OstProto::StreamStats *s, qint64 min, qint64 max)
{
    s->set_ipdv_min(min);
    s->set_ipdv_max(max);
}

QString ns(qint64 value)
{
    return XLocale().toTimeIntervalString(value);
}

// GUID 1: too few samples for a p99; GUID 2: two ports with one; GUID 3:
// nothing timed
OstProto::StreamStatsList timedReply()
{
    OstProto::StreamStatsList list;
    addSamples(addStats(list, 0, 1, 0, 1), 1000, 0, 1);
    OstProto::StreamStats *s = addStats(list, 1, 1, 0, 3);
    addSamples(s, 4000, 400, 3);
    addIpdv(s, -700, 500);

    s = addStats(list, 0, 2, 0, 200);
    addSamples(s, 2000, 200, 200);
    s->set_latency_p99(5000);
    addIpdv(s, -1000, 3000);
    s = addStats(list, 1, 2, 0, 100);
    addSamples(s, 2000, 200, 100);
    s->set_latency_p99(9000);
    addIpdv(s, -2500, 100);

    addLatency(addStats(list, 0, 3, 10, 0), 0, 0);
    addLatency(addStats(list, 1, 3, 0, 10), 0, 0);
    return list;
}

} // namespace

class TestStreamStatsModel : public QObject
{
    Q_OBJECT

signals:
    void reply(quint32 portGroupId, const OstProto::StreamStatsList *stats);

private:
    // As PortGroup does it: the model disconnects its sender
    void feed(StreamStatsModel &model, const OstProto::StreamStatsList &list)
    {
        connect(this, &TestStreamStatsModel::reply,
                &model, &StreamStatsModel::appendStreamStatsList);
        emit reply(0, &list);
    }

private slots:
    void withoutSequenceTheTableIsAsBefore()
    {
        StreamStatsModel model;
        feed(model, plainReply());

        QCOMPARE(titles(model), expectedTitles(false));
        QCOMPARE(cell(model, "Stream GUID 1", "Total\nTx Pkts"), number(1000));
        QCOMPARE(cell(model, "Stream GUID 1", "Total\nPkt Loss"), number(10));
        QCOMPARE(cell(model, "GUID Total", "Total\nPkt Loss"), number(20));
        QCOMPARE(cell(model, "Stream GUID 2", "Port 0-1\nRx Pkts"),
                 number(990));
    }

    void sequenceColumnsAndLoss()
    {
        StreamStatsModel model;
        feed(model, numberedReply());

        QCOMPARE(titles(model), expectedTitles(true));
        const QString one = "Stream GUID 1";
        const QString two = "Stream GUID 2";
        const QString total = "GUID Total";

        // Sent less those that arrived once: the duplicates hide nothing
        QCOMPARE(cell(model, one, "Total\nPkt Loss"), number(3));
        QCOMPARE(cell(model, two, "Total\nPkt Loss"), number(10));
        QCOMPARE(cell(model, total, "Total\nPkt Loss"), number(13));
        QCOMPARE(cell(model, one, "Total\nRx Pkts"), number(102));

        QCOMPARE(cell(model, one, "Total\nDuplicates"), number(5));
        QCOMPARE(cell(model, one, "Total\nReordered"), number(2));
        QCOMPARE(cell(model, one, "Total\nLate"), number(1));
        for (const QString &title : sequenceTitles)
            QCOMPARE(cell(model, two, title), QString("--"));
        QCOMPARE(cell(model, total, "Total\nDuplicates"), number(5));
        QCOMPARE(cell(model, total, "Total\nReordered"), number(2));
        QCOMPARE(cell(model, total, "Total\nLate"), number(1));

        // The columns after them
        QCOMPARE(cell(model, one, "Duration\n(secs)"), number(2));
        QCOMPARE(cell(model, one, "Port 0-0\nTx Pkts"), number(100));
        QCOMPARE(cell(model, one, "Port 0-1\nRx Pkts"), number(102));

        // With no style sheet, aggregate columns and every other port are
        // shaded
        const auto background = [&](const QString &title) {
            return model.data(cellIndex(model, one, title),
                              Qt::BackgroundRole).isValid();
        };
        QVERIFY(background("Total\nLate"));
        QVERIFY(background("Avg\nJitter"));
        QVERIFY(!background("Port 0-0\nTx Pkts"));
        QVERIFY(background("Port 0-1\nTx Pkts"));
    }

    void oldDroneLatencyIsAsBefore()
    {
        OstProto::StreamStatsList list;
        addLatency(addStats(list, 0, 1, 0, 1), 1000, 100);
        addLatency(addStats(list, 1, 1, 0, 3), 4001, 401);
        StreamStatsModel model;
        feed(model, list);

        QCOMPARE(titles(model), expectedTitles(false));
        for (const char *row : {"Stream GUID 1", "GUID Total"}) {
            QCOMPARE(cell(model, row, "Avg\nLatency"), ns(2500));
            QCOMPARE(cell(model, row, "Avg\nJitter"), ns(250));
        }
    }

    void latencyColumnsWorstPortAndWeights()
    {
        StreamStatsModel model;
        feed(model, timedReply());

        QCOMPARE(titles(model), expectedTitles(false, true));
        const QString one = "Stream GUID 1";
        const QString two = "Stream GUID 2";
        const QString none = "Stream GUID 3";
        const QString total = "GUID Total";

        // (1000 + 3 * 4000) / 4 samples; only port 1 has pairs
        QCOMPARE(cell(model, one, "Avg\nLatency"), ns(3250));
        QCOMPARE(cell(model, one, "Avg\nJitter"), ns(400));
        QCOMPARE(cell(model, one, "p99\nLatency"), QString("--"));
        QCOMPARE(cell(model, one, "Max\nIPDV"), ns(700));

        // The worst port
        QCOMPARE(cell(model, two, "p99\nLatency"), ns(9000));
        QCOMPARE(cell(model, two, "Max\nIPDV"), ns(3000));

        QCOMPARE(cell(model, none, "Avg\nLatency"), QString("-"));
        QCOMPARE(cell(model, none, "Avg\nJitter"), QString("-"));
        QCOMPARE(cell(model, none, "p99\nLatency"), QString("--"));
        QCOMPARE(cell(model, none, "Max\nIPDV"), QString("--"));

        // 613000 ns over 304 samples; 60400 ns over 300 pairs
        QCOMPARE(cell(model, total, "Avg\nLatency"), ns(2016));
        QCOMPARE(cell(model, total, "Avg\nJitter"), ns(201));
        QCOMPARE(cell(model, total, "p99\nLatency"), ns(9000));
        QCOMPARE(cell(model, total, "Max\nIPDV"), ns(3000));

        // The columns after them
        QCOMPARE(cell(model, two, "Port 0-0\nRx Pkts"), number(200));

        const int p99 = int(titles(model).indexOf("p99\nLatency"));
        QVERIFY(p99 >= 0);
        for (int i = 0; i < model.columnCount(); i++) {
            const QString tip = model.headerData(
                i, Qt::Horizontal, Qt::ToolTipRole).toString();
            if (i == p99)
                QVERIFY2(tip.contains("100 samples"), qPrintable(tip));
            else
                QVERIFY2(tip.isEmpty(), qPrintable(tip));
        }

        model.clearStats();
        feed(model, plainReply());
        QCOMPARE(titles(model), expectedTitles(false));
    }

    // A port without samples keeps the average of 1.3.0 for its stream
    void oldAndNewDronesKeepTheOldAverage()
    {
        OstProto::StreamStatsList list;
        addLatency(addStats(list, 0, 1, 0, 1), 1000, 100);
        OstProto::StreamStats *s = addStats(list, 1, 1, 0, 3);
        addSamples(s, 4000, 400, 3);
        addIpdv(s, -700, 500);
        addSamples(addStats(list, 0, 2, 0, 1), 1000, 100, 1);
        addSamples(addStats(list, 1, 2, 0, 3), 4000, 400, 3);
        StreamStatsModel model;
        feed(model, list);

        QCOMPARE(titles(model), expectedTitles(false, true));
        QCOMPARE(cell(model, "Stream GUID 1", "Avg\nLatency"), ns(2500));
        QCOMPARE(cell(model, "Stream GUID 1", "Avg\nJitter"), ns(250));
        QCOMPARE(cell(model, "Stream GUID 1", "Max\nIPDV"), ns(700));
        QCOMPARE(cell(model, "Stream GUID 2", "Avg\nLatency"), ns(3250));
        // No ipdv: no pairs
        QCOMPARE(cell(model, "Stream GUID 2", "Avg\nJitter"), QString("-"));
        QCOMPARE(cell(model, "Stream GUID 2", "Max\nIPDV"), QString("--"));
        QCOMPARE(cell(model, "GUID Total", "Avg\nLatency"), ns(2500));
    }

    // Values of the network at their limits; with sequence numbers too
    void hugeValuesDoNotOverflow()
    {
        const qint64 huge = std::numeric_limits<qint64>::max();
        OstProto::StreamStatsList list = numberedReply();
        for (int port = 0; port < 2; port++) {
            OstProto::StreamStats *s = addStats(list, port, 3, 0, 1);
            addSamples(s, 1000000000000ULL, 10, 100000000);
            s->set_latency_p99(std::numeric_limits<quint64>::max());
            addIpdv(s, std::numeric_limits<qint64>::min(), 0);
        }
        StreamStatsModel model;
        feed(model, list);

        QCOMPARE(titles(model), expectedTitles(true, true));
        const QString row = "Stream GUID 3";
        QCOMPARE(cell(model, row, "Avg\nLatency"), ns(1000000000000LL));
        QCOMPARE(cell(model, row, "p99\nLatency"), ns(huge));
        QCOMPARE(cell(model, row, "Max\nIPDV"), ns(huge));
        QCOMPARE(cell(model, "Stream GUID 1", "Total\nLate"), number(1));
    }

    void clearRemovesSequenceColumns()
    {
        StreamStatsModel model;
        feed(model, numberedReply());
        model.clearStats();
        QCOMPARE(model.columnCount(), 0);

        feed(model, plainReply());
        QCOMPARE(titles(model), expectedTitles(false));
    }
};

int main(int argc, char *argv[])
{
    // The model reads the palette of the application: no display needed
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestStreamStatsModel test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_streamstatsmodel.moc"
