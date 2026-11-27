// Guards against connections to signals that Qt 6 removed. String based
// SIGNAL()/SLOT() connects and uic's on_<object>_<signal>() auto-connections
// compile fine but silently do nothing; these tests check both the absence
// of Qt's runtime warnings and that each connection has its visible effect.
#include "findreplace.h"
#include "icmpconfig.h"
#include "pbrpcchannel.h"
#include "protocol.pb.h"
#include "protocolmanager.h"

#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QSignalSpy>
#include <QtTest>

extern ProtocolManager *OstProtocolManager;

namespace {

QStringList connectWarnings;
QtMessageHandler previousHandler = nullptr;

void captureConnectWarnings(QtMsgType type, const QMessageLogContext &context,
                            const QString &msg)
{
    if (msg.contains("No such signal") || msg.contains("No such slot")
            || msg.contains("No matching signal"))
        connectWarnings << msg;
    if (previousHandler)
        previousHandler(type, context, msg);
}

QStringList comboItems(const QComboBox *combo)
{
    QStringList items;
    for (int i = 0; i < combo->count(); i++)
        items << combo->itemText(i);
    return items;
}

} // namespace

class TestSignalConnections : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void icmpVersionSwitchesTypeList();
    void findReplaceFillsFieldList();
    void rpcChannelReportsSocketError();
};

void TestSignalConnections::initTestCase()
{
    OstProtocolManager = new ProtocolManager();
    previousHandler = qInstallMessageHandler(captureConnectWarnings);
}

void TestSignalConnections::init()
{
    connectWarnings.clear();
}

// QButtonGroup::buttonClicked(int) -> idClicked(int)
void TestSignalConnections::icmpVersionSwitchesTypeList()
{
    IcmpConfigForm form;
    QVERIFY2(connectWarnings.isEmpty(), qPrintable(connectWarnings.join('\n')));

    QComboBox *typeCombo = form.findChild<QComboBox*>("typeCombo");
    QAbstractButton *icmp4 = form.findChild<QAbstractButton*>("icmp4Button");
    QAbstractButton *icmp6 = form.findChild<QAbstractButton*>("icmp6Button");
    QVERIFY(typeCombo && icmp4 && icmp6);

    icmp4->click();
    const QStringList icmp4Types = comboItems(typeCombo);
    icmp6->click();
    const QStringList icmp6Types = comboItems(typeCombo);

    QVERIFY(!icmp4Types.isEmpty());
    QVERIFY(!icmp6Types.isEmpty());
    QVERIFY2(icmp4Types != icmp6Types, "ICMP type list did not change");
}

// QComboBox::currentIndexChanged(QString) -> currentTextChanged(QString)
void TestSignalConnections::findReplaceFillsFieldList()
{
    FindReplaceDialog::Action action{};
    FindReplaceDialog dialog(&action);
    QVERIFY2(connectWarnings.isEmpty(), qPrintable(connectWarnings.join('\n')));

    QComboBox *protocol = dialog.findChild<QComboBox*>("protocol");
    QComboBox *field = dialog.findChild<QComboBox*>("field");
    QVERIFY(protocol && field);
    QVERIFY(protocol->count() > 1);

    // Filling the protocol combo selects the first protocol, whose fields
    // must then be listed
    QVERIFY2(field->count() > 0, "field list not filled for the protocol");

    protocol->setCurrentIndex(1);
    QVERIFY(field->count() > 0);
}

// QAbstractSocket::error(SocketError) -> errorOccurred(SocketError)
void TestSignalConnections::rpcChannelReportsSocketError()
{
    // Nothing listens on TCP port 1 of the loopback interface
    PbRpcChannel channel("127.0.0.1", 1,
                         OstProto::Notification::default_instance());
    QVERIFY2(connectWarnings.isEmpty(), qPrintable(connectWarnings.join('\n')));

    QSignalSpy errorSpy(&channel, &PbRpcChannel::error);
    channel.establish();
    QVERIFY2(errorSpy.wait(20000), "socket error was not reported");
}

int main(int argc, char *argv[])
{
    // Widgets are created without showing them; no display needed
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestSignalConnections test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_signalconnections.moc"
