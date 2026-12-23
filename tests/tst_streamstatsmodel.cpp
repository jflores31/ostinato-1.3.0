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
// and duplicates do not hide loss

#include "streamstatsmodel.h"

#include "protocol.pb.h"

#include <QtTest>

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

QStringList titles(const StreamStatsModel &model)
{
    QStringList list;
    for (int i = 0; i < model.columnCount(); i++)
        list << model.headerData(i, Qt::Horizontal).toString();
    return list;
}

// Of the two ports of the tests, those of port group 0
QStringList expectedTitles(bool sequences)
{
    QStringList list = aggregateTitles;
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

QTEST_MAIN(TestStreamStatsModel)

#include "tst_streamstatsmodel.moc"
