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

// portListAccepts() (server/portlistfilter.h): the PortList filter of
// drone.ini matched against the name and the description of a port.
#include "portlistfilter.h"

#include <QtTest>

namespace {
const QString kLoopName = "\\Device\\NPF_Loopback";
const QString kLoopDesc = "Adapter for loopback traffic capture";
}

class TestPortListFilter : public QObject
{
    Q_OBJECT

private slots:
    void accepts_data();
    void accepts();
};

void TestPortListFilter::accepts_data()
{
    QTest::addColumn<QStringList>("include");
    QTest::addColumn<QStringList>("exclude");
    QTest::addColumn<QStringList>("names");
    QTest::addColumn<bool>("expected");

    const QStringList loop = {kLoopName, kLoopDesc};

    QTest::newRow("empty lists")
        << QStringList() << QStringList() << loop << true;
    QTest::newRow("blank include")
        << QStringList{""} << QStringList() << loop << true;
    QTest::newRow("blank exclude")
        << QStringList() << QStringList{""} << loop << true;
    QTest::newRow("name pattern, name and description")
        << QStringList{"*NPF_Loopback"} << QStringList() << loop << true;
    QTest::newRow("name pattern, description only")
        << QStringList{"*NPF_Loopback"} << QStringList()
        << QStringList{kLoopDesc} << false;
    QTest::newRow("description")
        << QStringList{kLoopDesc} << QStringList() << loop << true;
    QTest::newRow("case sensitive")
        << QStringList{"adapter for loopback*"} << QStringList() << loop
        << false;
    QTest::newRow("exclude wins")
        << QStringList{"*"} << QStringList{"*Loopback*"} << loop << false;
    QTest::newRow("exclude by name only")
        << QStringList{"*"} << QStringList{"*NPF_Loopback"} << loop << false;
    QTest::newRow("not excluded")
        << QStringList{"*"} << QStringList{"*Wi-Fi*"} << loop << true;
    QTest::newRow("connection alias")
        << QStringList{"Ethernet"} << QStringList()
        << QStringList{"\\Device\\NPF_{GUID}", "Ethernet"} << true;
    QTest::newRow("whole name only")
        << QStringList{"Ethernet"} << QStringList()
        << QStringList{"\\Device\\NPF_{GUID}", "Ethernet 2"} << false;
    QTest::newRow("name only (Linux)")
        << QStringList{"eth*"} << QStringList{"eth1"}
        << QStringList{"eth0"} << true;
    QTest::newRow("name only excluded (Linux)")
        << QStringList{"eth*"} << QStringList{"eth1"}
        << QStringList{"eth1"} << false;
    QTest::newRow("empty description, pattern")
        << QStringList{"Ethernet"} << QStringList()
        << QStringList{"\\Device\\NPF_{GUID}", ""} << false;
    QTest::newRow("empty description, name pattern")
        << QStringList{"*NPF_{GUID}"} << QStringList()
        << QStringList{"\\Device\\NPF_{GUID}", ""} << true;
    QTest::newRow("empty description, blank exclude")
        << QStringList() << QStringList{""}
        << QStringList{"\\Device\\NPF_{GUID}", ""} << true;
    QTest::newRow("empty description, other exclude")
        << QStringList() << QStringList{"Ethernet*"}
        << QStringList{"\\Device\\NPF_{GUID}", ""} << true;
    QTest::newRow("no names, pattern")
        << QStringList{"*"} << QStringList() << QStringList() << false;
}

void TestPortListFilter::accepts()
{
    QFETCH(QStringList, include);
    QFETCH(QStringList, exclude);
    QFETCH(QStringList, names);
    QFETCH(bool, expected);

    QCOMPARE(portListAccepts(include, exclude, names), expected);
}

QTEST_GUILESS_MAIN(TestPortListFilter)
#include "tst_portlistfilter.moc"
