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

// sessionPortGroupsValid() (client/sessioncheck.h): a session read from a
// file is checked before anything of the current session is changed.
#include "sessioncheck.h"

#include "fileformat.pb.h"

#include <QApplication>
#include <QtTest>

class TestSessionCheck : public QObject
{
    Q_OBJECT

private slots:
    void portGroupsValid_data();
    void portGroupsValid();
    void errorQuotesNoFileText();
};

// -1 stands for a port group without server_port
void TestSessionCheck::portGroupsValid_data()
{
    QTest::addColumn<QList<qint64> >("ports");
    QTest::addColumn<bool>("valid");
    QTest::addColumn<QStringList>("errorHas");

    QTest::newRow("empty session")
        << QList<qint64>() << true << QStringList();
    QTest::newRow("one port group")
        << QList<qint64>{7878} << true << QStringList();
    QTest::newRow("limits")
        << QList<qint64>{1, 65535} << true << QStringList();
    QTest::newRow("port 0")
        << QList<qint64>{0} << false
        << QStringList{"Port group 1", "0"};
    QTest::newRow("second above 65535")
        << QList<qint64>{7878, 65536} << false
        << QStringList{"Port group 2", "65536"};
    QTest::newRow("largest uint32")
        << QList<qint64>{4294967295LL} << false << QStringList{"Port group 1"};
    QTest::newRow("no port")
        << QList<qint64>{-1} << false
        << QStringList{"Port group 1", "no server port"};
}

void TestSessionCheck::portGroupsValid()
{
    QFETCH(QList<qint64>, ports);
    QFETCH(bool, valid);
    QFETCH(QStringList, errorHas);

    OstProto::SessionContent session;
    for (qint64 port : ports) {
        OstProto::PortGroupContent *pgc = session.add_port_groups();
        if (port >= 0)
            pgc->set_server_port(quint32(port));
    }

    QString error;
    QCOMPARE(sessionPortGroupsValid(session, &error), valid);
    if (valid)
        QVERIFY(error.isEmpty());
    for (const QString &text : errorHas)
        QVERIFY2(error.contains(text), qPrintable(error));
}

void TestSessionCheck::errorQuotesNoFileText()
{
    OstProto::SessionContent session;
    OstProto::PortGroupContent *pgc = session.add_port_groups();
    pgc->set_server_name("<a href='x'>y</a>");
    pgc->set_server_port(0);

    QString error;
    QVERIFY(!sessionPortGroupsValid(session, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY2(!error.contains('<'), qPrintable(error));
}

int main(int argc, char *argv[])
{
    // Nothing is shown; no display needed
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestSessionCheck test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_sessioncheck.moc"
