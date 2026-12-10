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

// Translation of a Port Statistics column to a port group and port
// (client/portstatsdomain.h): a column that is not a port column, e.g. one
// kept by a selection after the port list shrank, gives no port group and
// port, so nothing can act on a port group or port that no longer exists.
#include "portstatsdomain.h"

#include <QtTest>

class TestPortStatsDomain : public QObject
{
    Q_OBJECT

private slots:
    void columnToPort_data();
    void columnToPort();
};

void TestPortStatsDomain::columnToPort_data()
{
    QTest::addColumn<QList<quint16>>("numPorts");
    QTest::addColumn<int>("column");
    QTest::addColumn<bool>("ok");
    QTest::addColumn<uint>("group");
    QTest::addColumn<uint>("port");

    QTest::newRow("no port groups")
        << QList<quint16>{} << 0 << false << 0u << 0u;
    QTest::newRow("group without ports (drone stopped)")
        << QList<quint16>{0} << 0 << false << 0u << 0u;
    QTest::newRow("negative column")
        << QList<quint16>{1} << -1 << false << 0u << 0u;
    QTest::newRow("first port")
        << QList<quint16>{1} << 0 << true << 0u << 0u;
    QTest::newRow("column past the last port (port list shrank)")
        << QList<quint16>{1} << 3 << false << 0u << 0u;
    QTest::newRow("column equal to the total")
        << QList<quint16>{2, 2, 5} << 5 << false << 0u << 0u;
    QTest::newRow("second group, first port")
        << QList<quint16>{1, 2} << 1 << true << 1u << 0u;
    QTest::newRow("second group, second port")
        << QList<quint16>{1, 2} << 2 << false << 0u << 0u;
    QTest::newRow("skips an empty group")
        << QList<quint16>{2, 2, 5} << 2 << true << 2u << 0u;
    QTest::newRow("last port")
        << QList<quint16>{2, 2, 5} << 4 << true << 2u << 2u;
}

void TestPortStatsDomain::columnToPort()
{
    QFETCH(QList<quint16>, numPorts);
    QFETCH(int, column);
    QFETCH(bool, ok);
    QFETCH(uint, group);
    QFETCH(uint, port);

    // Sentinels: a column that is not a port column leaves them untouched
    const uint kSentinel = 0xDEADu;
    uint portGroupIdx = kSentinel;
    uint portIdx = kSentinel;

    QCOMPARE(portStatsColumnToPort(numPorts, column, &portGroupIdx, &portIdx),
             ok);
    if (ok) {
        QCOMPARE(portGroupIdx, group);
        QCOMPARE(portIdx, port);
    } else {
        QCOMPARE(portGroupIdx, kSentinel);
        QCOMPARE(portIdx, kSentinel);
    }
}

QTEST_APPLESS_MAIN(TestPortStatsDomain)
#include "tst_portstatsdomain.moc"
