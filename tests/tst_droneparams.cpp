// Unit tests for the drone command line parser (server/params.cpp).
#include "params.h"
#include "rpclisten.h"

#include <QHostAddress>
#include <QtTest>

#include <vector>

namespace {

int parse(Params &params, QList<QByteArray> args)
{
    std::vector<char*> argv;
    for (QByteArray &arg : args)
        argv.push_back(arg.data());
    return params.parseCommandLine(int(argv.size()), argv.data());
}

} // namespace

class TestDroneParams : public QObject
{
    Q_OBJECT

private slots:
    void defaults();
    void logsAndPort();
    void attachedPortValue();
    void positionalArguments();
    void addressOption();
    void listenAddress_data();
    void listenAddress();
};

void TestDroneParams::defaults()
{
    Params params;
    QCOMPARE(parse(params, {"drone"}), 0);
    QCOMPARE(params.optLogsDisabled(), true);
    QCOMPARE(params.servicePortNumber(), 7878);
    QCOMPARE(params.argumentCount(), 0);
    QCOMPARE(params.rpcServerAddress(), QString());
}

void TestDroneParams::logsAndPort()
{
    Params params;
    QCOMPARE(parse(params, {"drone", "-d", "-p", "7879"}), 2);
    QCOMPARE(params.optLogsDisabled(), false);
    QCOMPARE(params.servicePortNumber(), 7879);
}

void TestDroneParams::attachedPortValue()
{
    // getopt() accepted the value glued to the option
    Params params;
    QCOMPARE(parse(params, {"drone", "-p7881"}), 1);
    QCOMPARE(params.servicePortNumber(), 7881);
}

void TestDroneParams::positionalArguments()
{
    Params params;
    QCOMPARE(parse(params, {"drone", "-d", "extra"}), 2);
    QCOMPARE(params.argumentCount(), 1);
    QCOMPARE(params.argument(0), QString("extra"));
    QCOMPARE(params.argument(1), QString());
}

void TestDroneParams::addressOption()
{
    Params params;
    QCOMPARE(parse(params, {"drone", "-a", "127.0.0.1"}), 1);
    QCOMPARE(params.rpcServerAddress(), QString("127.0.0.1"));

    Params more;
    QCOMPARE(parse(more, {"drone", "-d", "-a", "::1", "-p", "7879"}), 3);
    QCOMPARE(more.rpcServerAddress(), QString("::1"));
    QCOMPARE(more.optLogsDisabled(), false);
    QCOMPARE(more.servicePortNumber(), 7879);
}

void TestDroneParams::listenAddress_data()
{
    QTest::addColumn<QString>("cmdLine");
    QTest::addColumn<QString>("ini");
    QTest::addColumn<bool>("ok");
    QTest::addColumn<QHostAddress>("expected");

    const QHostAddress sentinel("203.0.113.7");

    QTest::newRow("cmdLineWinsOverIni")
        << "127.0.0.1" << "0.0.0.0" << true << QHostAddress("127.0.0.1");
    QTest::newRow("bothEmptyIsAny")
        << QString() << QString() << true << QHostAddress(QHostAddress::Any);
    QTest::newRow("iniOnly")
        << QString() << "192.0.2.10" << true << QHostAddress("192.0.2.10");
    QTest::newRow("iniIpv6Loopback")
        << QString() << "::1" << true << QHostAddress("::1");
    QTest::newRow("cmdLineInvalid")
        << "bogus" << QString() << false << sentinel;
    QTest::newRow("cmdLineInvalidDoesNotFallBack")
        << "bogus" << "127.0.0.1" << false << sentinel;
    QTest::newRow("iniInvalid")
        << QString() << "bogus" << false << sentinel;
    QTest::newRow("iniLocalhost")
        << QString() << "localhost" << true
        << QHostAddress(QHostAddress::LocalHost);
    QTest::newRow("cmdLineLocalhostAnyCase")
        << "LocalHost" << "0.0.0.0" << true
        << QHostAddress(QHostAddress::LocalHost);
    QTest::newRow("iniOtherHostName")
        << QString() << "myhost" << false << sentinel;
}

void TestDroneParams::listenAddress()
{
    QFETCH(QString, cmdLine);
    QFETCH(QString, ini);
    QFETCH(bool, ok);
    QFETCH(QHostAddress, expected);

    QHostAddress address("203.0.113.7");
    QCOMPARE(rpcListenAddress(cmdLine, ini, &address), ok);
    QCOMPARE(address, expected);
}

QTEST_APPLESS_MAIN(TestDroneParams)
#include "tst_droneparams.moc"
