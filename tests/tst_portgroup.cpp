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
// reply is found by its id, never used as a position (client/portgroup.cpp).
// Port leases (ADR-0006): breaking one, and what the port models say of it
#include "fakedrone.h"
#include "fileformat.pb.h"
#include "log.h"
#include "portgroup.h"
#include "portgrouplist.h"
#include "protocolmanager.h"
#include "rpctokenstore.h"
#include "settings.h"
#include "sharedprotobufmessage.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QMainWindow>
#include <QSettings>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTextDocument>
#include <QTextDocumentFragment>
#include <QTimer>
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
    void breakLeaseOnlyWithTheBit_data();
    void breakLeaseOnlyWithTheBit();
    void refusedBreakIsLogged();
    void endedLeaseIsForgotten();
    void leaseOwnerIsPlainText();
    void applyOnLeasedPortStaysPending_data();
    void applyOnLeasedPortStaysPending();
    void pauseReconnectsByItself();
    void disconnectDuringTheWaitCancelsIt();
    void connectByHandLeavesNoSecondAttempt();
    void pauseFromTheNetworkIsBounded_data();
    void pauseFromTheNetworkIsBounded();
    void refusalWithoutAPauseAsksForTheToken();
    void incompatibleVersionIsNotRetried();
    void pendingReconnectionIsSignalled_data();
    void pendingReconnectionIsSignalled();
    void tlsRefusalLeavesNothingPending();

private:
    static int unknownPortWarnings();
    static int logged(const QString &text);
    static bool waitingForThePause(const PortGroup &group);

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

// One reading of the statistics, waited for
static bool readStats(PortGroup &group)
{
    QSignalSpy stats(&group, &PortGroup::statsChanged);
    group.getPortStats();
    return QTest::qWaitFor([&stats]() { return stats.count() > 0; }, 5000);
}

void TestPortGroup::breakLeaseOnlyWithTheBit_data()
{
    QTest::addColumn<bool>("granted");
    QTest::addColumn<QString>("confirmed"); // the owner the user was asked about
    QTest::addColumn<bool>("broken");

    QTest::newRow("with the bit") << true << "ana" << true;
    QTest::newRow("without the bit") << false << "ana" << false;
    QTest::newRow("leased by another meanwhile") << true << "bob" << false;
}

void TestPortGroup::breakLeaseOnlyWithTheBit()
{
    QFETCH(bool, granted);
    QFETCH(QString, confirmed);
    QFETCH(bool, broken);

    FakeDrone drone;
    drone.grantsLeases = granted;
    drone.holders[2] = "ana";
    QVERIFY(drone.start());
    PortGroup group("127.0.0.1", tcpPort(drone));
    group.connectToHost();
    QTRY_VERIFY(configured(group));
    QCOMPARE(group.hasLeases(), granted);
    QVERIFY(readStats(group));
    QCOMPARE(group.mPorts[1]->leaseOwner(), QString("ana"));

    group.breakLease(2, confirmed);
    QVERIFY(readStats(group)); // the calls before it have been answered

    QCOMPARE(drone.takenAwayPorts,
             broken ? QList<quint32>{2} : QList<quint32>{});
    QCOMPARE(group.mPorts[1]->leaseOwner(), broken ? QString() : QString("ana"));
}

void TestPortGroup::refusedBreakIsLogged()
{
    FakeDrone drone;
    drone.holders[2] = "ana";
    drone.takeAwayRefusal = "Port 2: fake refusal";
    QVERIFY(drone.start());
    PortGroup group("127.0.0.1", tcpPort(drone));
    group.connectToHost();
    QTRY_VERIFY(configured(group));
    QVERIFY(readStats(group));

    group.breakLease(2, "ana");

    QTRY_COMPARE(logged("Port 2: fake refusal"), 1);
}

void TestPortGroup::endedLeaseIsForgotten()
{
    FakeDrone drone;
    drone.holders[1] = "ana";
    QVERIFY(drone.start());
    PortGroup group("127.0.0.1", tcpPort(drone));
    group.connectToHost();
    QTRY_VERIFY(configured(group));
    QVERIFY(readStats(group));
    QCOMPARE(group.mPorts[0]->leaseOwner(), QString("ana"));

    // Nothing else of the state changes from here on
    QSignalSpy changed(&group, &PortGroup::portGroupDataChanged);
    drone.holders.remove(1);
    QVERIFY(readStats(group));

    QCOMPARE(group.mPorts[0]->leaseOwner(), QString());
    QCOMPARE(changed.count(), 1);
    QCOMPARE(changed.at(0).at(1).toInt(), 1); // the port

    drone.holders[1] = "bob"; // a new owner is a change too
    QVERIFY(readStats(group));
    QCOMPARE(group.mPorts[0]->leaseOwner(), QString("bob"));
    QCOMPARE(changed.count(), 2);
}

// The text a tooltip shows, whether Qt reads it as rich text or as plain text
static QString shownText(const QVariant &tooltip)
{
    const QString text = tooltip.toString();
    if (!Qt::mightBeRichText(text))
        return text;
    return QTextDocumentFragment::fromHtml(text).toPlainText()
        .replace(QChar::Nbsp, ' ');
}

// The owner comes from the network: shown as it is, never read as rich text
void TestPortGroup::leaseOwnerIsPlainText()
{
    const QString owner = "<b>x</b>  &amp; <img src=\"nothing.png\">";
    const QString leased = "Leased by " + owner;

    FakeDrone drone;
    drone.firstPortId = 0; // the models take a port's id for its row
    drone.holders[0] = owner;
    QVERIFY(drone.start());
    PortGroupList list;
    auto *group = new PortGroup("127.0.0.1", tcpPort(drone));
    list.addPortGroup(*group); // connects
    QTRY_VERIFY(configured(*group));
    QVERIFY(readStats(*group));
    QCOMPARE(group->mPorts[0]->leaseOwner(), owner);

    PortModel *ports = list.getPortModel();
    const QModelIndex groupIndex = ports->index(0, 0);
    const QModelIndex leasedPort = ports->index(0, 0, groupIndex);
    const QModelIndex freePort = ports->index(1, 0, groupIndex);
    QCOMPARE(shownText(leasedPort.data(Qt::ToolTipRole)), leased);
    QCOMPARE(leasedPort.data(Qt::AccessibleDescriptionRole).toString(), leased);
    QVERIFY(!freePort.data(Qt::ToolTipRole).isValid());
    QVERIFY(!freePort.data(Qt::AccessibleDescriptionRole).isValid());

    PortStatsModel *stats = list.getPortStatsModel();
    const QModelIndex user = stats->index(e_INFO_USER, 0);
    QCOMPARE(shownText(user.data(Qt::ToolTipRole)), leased);
    QCOMPARE(user.data(Qt::AccessibleDescriptionRole).toString(), leased);
    QVERIFY(!stats->index(e_INFO_USER, 1).data(Qt::ToolTipRole).isValid());

    // The status row, the one the statistics window shows (the user row is
    // hidden): its tooltip is rich text already
    const QModelIndex status = stats->index(e_COMBO_STATE, 0);
    const QString statusTip = status.data(Qt::ToolTipRole).toString();
    QVERIFY2(shownText(statusTip).contains(leased), qPrintable(statusTip));
    QCOMPARE(status.data(Qt::AccessibleDescriptionRole).toString(), leased);
    QVERIFY(!stats->index(e_COMBO_STATE, 1).data(Qt::ToolTipRole).toString()
                 .contains("Leased"));

    // With changes not applied, both are said
    const QString dirty =
        "Configuration changed: click Apply to send it to drone";
    group->mPorts[0]->setLocalConfigChanged(true);
    group->mPorts[1]->setLocalConfigChanged(true);
    QCOMPARE(shownText(leasedPort.data(Qt::ToolTipRole)),
             dirty + '\n' + leased);
    QCOMPARE(leasedPort.data(Qt::AccessibleDescriptionRole).toString(),
             dirty + '\n' + leased);
    QCOMPARE(freePort.data(Qt::ToolTipRole).toString(), dirty);
}

void TestPortGroup::applyOnLeasedPortStaysPending_data()
{
    QTest::addColumn<QStringList>("refused");

    QTest::newRow("free port") << QStringList();
    QTest::newRow("leased")
        << QStringList({"addStream", "modifyStream", "build"});
    QTest::newRow("lease that ends meanwhile") << QStringList("addStream");
}

// Shown as applied, Start would send the streams drone had before
void TestPortGroup::applyOnLeasedPortStaysPending()
{
    QFETCH(QStringList, refused);

    FakeDrone drone;
    drone.leasedCalls = refused;
    QVERIFY(drone.start());
    PortGroup group("127.0.0.1", tcpPort(drone));
    group.connectToHost();
    QTRY_VERIFY(configured(group));
    QVERIFY(readStats(group)); // the stream lists, asked before, have come
    QMainWindow window; // disabled while applying
    mainWindow = &window;
    const auto noWindow = qScopeGuard([]() { mainWindow = nullptr; });

    Port *port = group.mPorts[0];
    QVERIFY(port->newStreamAt(0));
    QVERIFY(port->isDirty());
    QSignalSpy finished(&group, &PortGroup::applyFinished);
    group.when_configApply(0);
    QTRY_COMPARE(finished.count(), 1);
    QCOMPARE(port->isDirty(), !refused.isEmpty());
    QCOMPARE(logged("All port changes applied"), refused.isEmpty() ? 1 : 0);
    QCOMPARE(logged("Changes not applied"), refused.isEmpty() ? 0 : 1);
    QVERIFY(window.isEnabled());

    // Once the port is free, Apply sends all of it again
    drone.leasedCalls.clear();
    drone.addedIds.clear();
    group.when_configApply(0);
    QTRY_COMPARE(finished.count(), 2);
    QVERIFY(!port->isDirty());
    QCOMPARE(drone.addedIds.size(), refused.isEmpty() ? 0 : 1);
}

// Drone refuses for the pause after wrong tokens: the port group waits and
// comes back with the same token, without asking for another
void TestPortGroup::pauseReconnectsByItself()
{
    FakeDrone drone;
    drone.token = "0123456789abcdef";
    drone.pauses = {1};
    QVERIFY(drone.start());
    storeRpcToken(*appSettings, "127.0.0.1", tcpPort(drone), drone.token);
    PortGroup group("127.0.0.1", tcpPort(drone));
    QSignalSpy asked(&group, &PortGroup::authenticationRequired);
    group.connectToHost();
    QTRY_VERIFY_WITH_TIMEOUT(configured(group), 10000);

    QCOMPARE(asked.count(), 0);
    QCOMPARE(drone.tokensSent(),
             (QList<QByteArray>{drone.token, drone.token}));
    QCOMPARE(logged("Too many wrong tokens"), 1);
    QCOMPARE(storedRpcToken(*appSettings, "127.0.0.1", tcpPort(drone)),
             drone.token);
}

// The reply of checkVersion and the disconnection come in either order: true
// once both have been handled
bool TestPortGroup::waitingForThePause(const PortGroup &group)
{
    return QTest::qWaitFor([&group]() {
        return logged("Too many wrong tokens") == 1
               && logged("PortGroup disconnected") == 1
               && group.findChild<QTimer *>()->isActive();
    }, 5000);
}

void TestPortGroup::disconnectDuringTheWaitCancelsIt()
{
    FakeDrone drone;
    drone.pauses = {2};
    QVERIFY(drone.start());
    PortGroup group("127.0.0.1", tcpPort(drone));
    group.connectToHost();
    QVERIFY(waitingForThePause(group));

    group.disconnectFromHost();
    QTest::qWait(3500);

    QCOMPARE(drone.tokensSent().size(), 1);
    QCOMPARE(group.numPorts(), 0);
}

// The user connects during the wait: the attempt that was pending goes
void TestPortGroup::connectByHandLeavesNoSecondAttempt()
{
    FakeDrone drone;
    drone.pauses = {60};
    QVERIFY(drone.start());
    PortGroup group("127.0.0.1", tcpPort(drone));
    group.connectToHost();
    QVERIFY(waitingForThePause(group));

    group.connectToHost();
    QVERIFY(!group.findChild<QTimer *>()->isActive());
    QTRY_VERIFY(configured(group));
}

void TestPortGroup::pauseFromTheNetworkIsBounded_data()
{
    QTest::addColumn<quint32>("seconds");
    QTest::addColumn<int>("waitMs");

    QTest::newRow("zero") << 0u << 1000;
    QTest::newRow("eight") << 8u << 8000;
    QTest::newRow("years") << 4000000000u << 60000;
}

void TestPortGroup::pauseFromTheNetworkIsBounded()
{
    QFETCH(quint32, seconds);
    QFETCH(int, waitMs);

    FakeDrone drone;
    drone.pauses = {seconds};
    QVERIFY(drone.start());
    PortGroup group("127.0.0.1", tcpPort(drone));
    group.connectToHost();
    QVERIFY(waitingForThePause(group));

    QCOMPARE(group.findChild<QTimer *>()->interval(), waitMs);
}

// Without retry_after_sec: the token is asked for, as before
void TestPortGroup::refusalWithoutAPauseAsksForTheToken()
{
    FakeDrone drone;
    drone.token = "0123456789abcdef";
    QVERIFY(drone.start());
    PortGroup group("127.0.0.1", tcpPort(drone));
    QSignalSpy asked(&group, &PortGroup::authenticationRequired);
    group.connectToHost();

    QTRY_COMPARE(asked.count(), 1);
    QCOMPARE(logged("Drone needs a token"), 1);

    // Not again by itself: the same token would only lengthen the pause
    QVERIFY(!group.findChild<QTimer *>()->isActive());
    QTest::qWait(3000);
    QCOMPARE(drone.tokensSent().size(), 1);
    QCOMPARE(asked.count(), 1);
}

void TestPortGroup::incompatibleVersionIsNotRetried()
{
    FakeDrone drone;
    drone.otherVersion = true;
    QVERIFY(drone.start());
    PortGroup group("127.0.0.1", tcpPort(drone));

    // The warning runs its own event loop: it is closed from there, only after
    // the 2 s in which a reconnection would have come
    QElapsedTimer sinceFirst;
    int closed = 0;
    QTimer closer;
    connect(&closer, &QTimer::timeout, this, [&sinceFirst, &closed]() {
        QWidget *box = QApplication::activeModalWidget();
        if (!box)
            return;
        if (!sinceFirst.isValid()) {
            sinceFirst.start();
        } else if (sinceFirst.hasExpired(2500)) {
            closed++;
            box->close();
        }
    });
    closer.start(100);
    group.connectToHost();

    QTRY_VERIFY_WITH_TIMEOUT(closed > 0, 10000);
    QTest::qWait(3000);
    QCOMPARE(drone.tokensSent().size(), 1);
    QCOMPARE(closed, 1);
    QCOMPARE(logged("checkVersion failed"), 1);
    QVERIFY(!group.findChild<QTimer *>()->isActive());
}

void TestPortGroup::pendingReconnectionIsSignalled_data()
{
    QTest::addColumn<bool>("listening");

    QTest::newRow("refused by the pause") << true;
    QTest::newRow("nobody listening") << false;
}

// The port list's menu is updated by portGroupDataChanged: it has to come when
// a wait starts, and when it is cancelled
void TestPortGroup::pendingReconnectionIsSignalled()
{
    QFETCH(bool, listening);

    FakeDrone drone;
    drone.pauses = {60};
    quint16 port = 0;
    if (listening) {
        QVERIFY(drone.start());
        port = tcpPort(drone);
    } else {
        QTcpServer unused; // a port that was free a moment ago
        QVERIFY(unused.listen(QHostAddress::LocalHost, 0));
        port = unused.serverPort();
    }

    QList<bool> pending; // isReconnectPending() at each signal
    PortGroup group("127.0.0.1", port);
    connect(&group, &PortGroup::portGroupDataChanged, this,
            [&pending, &group]() { pending << group.isReconnectPending(); });
    group.connectToHost();

    if (listening)
        QVERIFY(waitingForThePause(group));
    else
        QTRY_VERIFY_WITH_TIMEOUT(group.isReconnectPending(), 10000);
    QVERIFY(!pending.isEmpty());
    QVERIFY(pending.last());

    const int before = pending.size();
    group.disconnectFromHost();
    QVERIFY(!group.isReconnectPending());
    QVERIFY(pending.size() > before);
    QVERIFY(!pending.last());
}

// The other refusal that stops a wait already started
void TestPortGroup::tlsRefusalLeavesNothingPending()
{
    FakeDrone drone;
    QVERIFY(drone.start(RpcTlsMode::Required));

    QList<bool> pending;
    PortGroup group("127.0.0.1", tcpPort(drone)); // without Use TLS
    connect(&group, &PortGroup::portGroupDataChanged, this,
            [&pending, &group]() { pending << group.isReconnectPending(); });
    group.connectToHost();

    QTRY_VERIFY(logged("Drone requires TLS") == 1
                && logged("PortGroup disconnected") == 1);
    QVERIFY(!group.isReconnectPending());
    QVERIFY(!pending.isEmpty());
    QVERIFY(!pending.last());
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
