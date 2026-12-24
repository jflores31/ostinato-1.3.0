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

// A client PortGroup against FakeDrone (ports with ids 1 and 2): the port of a
// reply is found by its id, never used as a position (client/portgroup.cpp)
#include "fakedrone.h"
#include "fileformat.pb.h"
#include "log.h"
#include "portgroup.h"
#include "protocolmanager.h"
#include "settings.h"
#include "sharedprotobufmessage.h"

#include <QApplication>
#include <QMainWindow>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

extern ProtocolManager *OstProtocolManager;

// Defined by the application (client/main.cpp, mainwindow.cpp)
QMainWindow *mainWindow = nullptr;
QSettings *appSettings = nullptr;
QString kUserDefaultValue;

class TestPortGroup : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void portsAreFoundById();
    void unknownPortIdIgnored_data();
    void unknownPortIdIgnored();
    void updatedConfigSignalsTheIndex();
    void sessionOnAnOldDroneDropsExactRates_data();
    void sessionOnAnOldDroneDropsExactRates();

private:
    static int unknownPortWarnings();
    static int logged(const QString &text);

    QTemporaryDir dir_;
};

static quint16 tcpPort(const FakeDrone &drone)
{
    return drone.address().section(':', 1).toUShort();
}

// Both ports are there with their configuration
static bool configured(const PortGroup &group)
{
    return group.numPorts() == 2 && !group.mPorts[0]->name().isEmpty()
           && !group.mPorts[1]->name().isEmpty();
}

void TestPortGroup::initTestCase()
{
    QVERIFY(dir_.isValid());
    qRegisterMetaType<SharedProtobufMessage>("SharedProtobufMessage");
    OstProtocolManager = new ProtocolManager();
    appSettings = new QSettings(dir_.filePath("ostinato.ini"),
                                QSettings::IniFormat, this);
    appLogs = new LogsModel(this);
}

void TestPortGroup::init()
{
    appLogs->clear();
}

int TestPortGroup::unknownPortWarnings()
{
    return logged("unknown port id");
}

int TestPortGroup::logged(const QString &text)
{
    int count = 0;
    const int message = appLogs->columnCount() - 1;
    for (int row = 0; row < appLogs->rowCount(); row++) {
        if (appLogs->index(row, message).data().toString().contains(text))
            count++;
    }
    return count;
}

void TestPortGroup::portsAreFoundById()
{
    FakeDrone drone;
    QVERIFY(drone.start());
    PortGroup group("127.0.0.1", tcpPort(drone));
    group.connectToHost();
    QTRY_VERIFY(configured(group));

    QCOMPARE(group.mPorts[0]->id(), 1u);
    QCOMPARE(group.mPorts[0]->name(), QString("eth-fake0"));
    QCOMPARE(group.mPorts[1]->id(), 2u);
    QCOMPARE(group.mPorts[1]->name(), QString("eth-fake1"));

    QSignalSpy stats(&group, &PortGroup::statsChanged);
    group.getPortStats();
    QTRY_COMPARE(stats.count(), 1);
    QCOMPARE(group.mPorts[0]->linkState(), OstProto::LinkStateUp);
    QCOMPARE(group.mPorts[1]->linkState(), OstProto::LinkStateDown);
    QCOMPARE(unknownPortWarnings(), 0);
}

void TestPortGroup::unknownPortIdIgnored_data()
{
    QTest::addColumn<QString>("reply");

    QTest::newRow("config") << "config";
    QTest::newRow("updated config") << "updated";
    QTest::newRow("statistics") << "stats";
}

void TestPortGroup::unknownPortIdIgnored()
{
    QFETCH(QString, reply);
    const QList<quint32> unknown{7, 4294967295u};

    FakeDrone drone;
    if (reply == "config")
        drone.extraPortIds = unknown;
    QVERIFY(drone.start());
    PortGroup group("127.0.0.1", tcpPort(drone));
    group.connectToHost();
    QTRY_VERIFY(configured(group));

    if (reply == "updated") {
        drone.extraPortIds = unknown;
        drone.noSpeed = true; // what the new configuration changes
        drone.notifyPortConfigChanged({1, 2});
        QTRY_COMPARE(group.mPorts[1]->speed(), 0.0);
        QCOMPARE(group.mPorts[0]->speed(), 0.0);
    }

    QSignalSpy stats(&group, &PortGroup::statsChanged);
    if (reply == "stats") {
        drone.extraPortIds = unknown;
        group.getPortStats();
        QTRY_COMPARE(stats.count(), 1);
        QCOMPARE(group.mPorts[0]->linkState(), OstProto::LinkStateUp);
        QCOMPARE(group.mPorts[1]->linkState(), OstProto::LinkStateDown);
    }

    QCOMPARE(group.numPorts(), 2);
    QCOMPARE(group.mPorts[0]->name(), QString("eth-fake0"));
    QCOMPARE(group.mPorts[1]->name(), QString("eth-fake1"));
    QCOMPARE(unknownPortWarnings(), 1);

    if (reply == "stats") {
        // They come every second: once per connection
        group.getPortStats();
        QTRY_COMPARE(stats.count(), 2);
        QCOMPARE(unknownPortWarnings(), 1);

        group.disconnectFromHost();
        QTRY_COMPARE(group.socketState(), QAbstractSocket::UnconnectedState);
        QTRY_COMPARE(group.numPorts(), 0);
        group.connectToHost();
        QTRY_VERIFY(configured(group));
        appLogs->clear(); // the configuration warns too
        group.getPortStats();
        QTRY_COMPARE(stats.count(), 3);
        QCOMPARE(unknownPortWarnings(), 1);
    }
}

void TestPortGroup::updatedConfigSignalsTheIndex()
{
    FakeDrone drone;
    QVERIFY(drone.start());
    PortGroup group("127.0.0.1", tcpPort(drone));
    group.connectToHost();
    QTRY_VERIFY(configured(group));

    QSignalSpy changed(&group, &PortGroup::portGroupDataChanged);
    drone.noSpeed = true;
    drone.notifyPortConfigChanged({1, 2});
    QTRY_COMPARE(group.mPorts[1]->speed(), 0.0);

    QList<int> ports; // 0xFFFF: the port group itself
    for (const auto &arguments : changed) {
        if (arguments.at(1).toInt() != 0xFFFF)
            ports << arguments.at(1).toInt();
    }
    QCOMPARE(ports, (QList<int>{0, 1}));
}

void TestPortGroup::sessionOnAnOldDroneDropsExactRates_data()
{
    QTest::addColumn<bool>("hasExactRates");

    QTest::newRow("old drone") << false;
    QTest::newRow("drone with exact rates") << true;
}

void TestPortGroup::sessionOnAnOldDroneDropsExactRates()
{
    QFETCH(bool, hasExactRates);

    FakeDrone drone;
    if (hasExactRates) {
        EngineCapabilities caps = FakeDrone::capabilities();
        caps.features = {QStringLiteral("exact_interleaved_rates")};
        drone.manifests[1] = QJsonDocument(caps.toJson()).toJson();
    }
    drone.streamIds = {5}; // shows when the port has been reconfigured
    QVERIFY(drone.start());

    OstProto::PortGroupContent session;
    OstProto::Port *config = session.add_ports()->mutable_port_config();
    config->mutable_port_id()->set_id(1);
    config->set_name("eth-fake0");
    config->set_transmit_mode(OstProto::kInterleavedTransmit);
    config->set_exact_interleaved_rates(true);

    PortGroup group("127.0.0.1", tcpPort(drone));
    group.setConfigAtConnect(&session);
    group.connectToHost();
    // The stream list is read after the replies to the reconfiguration
    QTRY_VERIFY(configured(group) && group.mPorts[0]->numStreams() == 1);

    QCOMPARE(drone.modes.value(1), int(OstProto::kInterleavedTransmit));
    QCOMPARE(drone.exactRates.contains(1), hasExactRates);
    QCOMPARE(drone.exactRates.value(1), hasExactRates);
    QCOMPARE(logged("Exact rates"), hasExactRates ? 0 : 1);
}

int main(int argc, char *argv[])
{
    // Widgets are created without showing them; no display needed
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestPortGroup test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_portgroup.moc"
