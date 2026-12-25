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

// portGroupConnectActions() and indexWithinRange() (client/portviewactions.h):
// which Connect/Disconnect actions a port group gets from its socket state,
// and whether the current index of the view lies within a dataChanged() range.
#include "portviewactions.h"

#include <QGuiApplication>
#include <QSortFilterProxyModel>
#include <QStandardItemModel>
#include <QtTest>

class TestPortViewActions : public QObject
{
    Q_OBJECT

private slots:
    void connectActions_data();
    void connectActions();
    void indexWithinRange();
};

void TestPortViewActions::connectActions_data()
{
    QTest::addColumn<int>("socketState");
    QTest::addColumn<bool>("reconnecting");
    QTest::addColumn<bool>("connect");
    QTest::addColumn<bool>("disconnect");

    QTest::newRow("unconnected")
        << int(QAbstractSocket::UnconnectedState) << false << true << false;
    QTest::newRow("closing")
        << int(QAbstractSocket::ClosingState) << false << true << false;
    QTest::newRow("host lookup")
        << int(QAbstractSocket::HostLookupState) << false << false << true;
    QTest::newRow("connecting")
        << int(QAbstractSocket::ConnectingState) << false << false << true;
    QTest::newRow("connected")
        << int(QAbstractSocket::ConnectedState) << false << false << true;
    QTest::newRow("bound")
        << int(QAbstractSocket::BoundState) << false << false << false;
    QTest::newRow("listening")
        << int(QAbstractSocket::ListeningState) << false << false << false;
    QTest::newRow("outside the enum")
        << -1 << false << false << false;

    // Waiting to reconnect: connect now, or cancel the wait
    QTest::newRow("unconnected, reconnection pending")
        << int(QAbstractSocket::UnconnectedState) << true << true << true;
    QTest::newRow("closing, reconnection pending")
        << int(QAbstractSocket::ClosingState) << true << true << true;
    QTest::newRow("connecting, reconnection pending")
        << int(QAbstractSocket::ConnectingState) << true << false << true;
    QTest::newRow("connected, reconnection pending")
        << int(QAbstractSocket::ConnectedState) << true << false << true;
}

void TestPortViewActions::connectActions()
{
    QFETCH(int, socketState);
    QFETCH(bool, reconnecting);
    QFETCH(bool, connect);
    QFETCH(bool, disconnect);

    const PortGroupConnectActions actions = portGroupConnectActions(
        QAbstractSocket::SocketState(socketState), reconnecting);

    QCOMPARE(actions.connect, connect);
    QCOMPARE(actions.disconnect, disconnect);
}

void TestPortViewActions::indexWithinRange()
{
    // Three rows in the root, two children under row 1
    QStandardItemModel model;
    for (int i = 0; i < 3; i++)
        model.appendRow(new QStandardItem(QString("group %1").arg(i)));
    model.item(1)->appendRow(new QStandardItem("port 0"));
    model.item(1)->appendRow(new QStandardItem("port 1"));

    const QModelIndex row0 = model.index(0, 0);
    const QModelIndex row1 = model.index(1, 0);
    const QModelIndex row2 = model.index(2, 0);
    const QModelIndex child = model.index(0, 0, row1);

    QVERIFY(row0.isValid() && row1.isValid() && row2.isValid());
    QVERIFY(child.isValid());

    // The same index as a range of one row
    QVERIFY(::indexWithinRange(row1, row1, row1));
    // Row 1 within 0..2
    QVERIFY(::indexWithinRange(row1, row0, row2));
    // Row 2 outside 0..1
    QVERIFY(!::indexWithinRange(row2, row0, row1));
    // A child against a range of rows of the root: another parent
    QVERIFY(!::indexWithinRange(child, row0, row2));
    // An invalid index
    QVERIFY(!::indexWithinRange(QModelIndex(), row0, row2));

    // The index of the view is one of the proxy, the range one of the
    // source model: never within it, unless mapped to the source
    QSortFilterProxyModel proxy;
    proxy.setSourceModel(&model);
    const QModelIndex proxyRow1 = proxy.index(1, 0);

    QVERIFY(proxyRow1.isValid());
    QVERIFY(!::indexWithinRange(proxyRow1, row0, row2));
    QVERIFY(::indexWithinRange(proxy.mapToSource(proxyRow1), row0, row2));
}

int main(int argc, char *argv[])
{
    // Only item models are used; no display needed
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    TestPortViewActions test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_portviewactions.moc"
