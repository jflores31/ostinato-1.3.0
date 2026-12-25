// Unit tests for the drone command line parser (server/params.cpp) and for the
// settings that stop its start (server/rpclisten.h, server/safetypolicy.cpp).
#include "auditlog.h"
#include "params.h"
#include "rpclisten.h"
#include "rpctoken.h"
#include "safetypolicy.h"

#include <QHostAddress>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

#ifdef Q_OS_LINUX
#include <unistd.h>
#endif

#include <optional>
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
    void emptyAddressOption();
    void listenAddress_data();
    void listenAddress();
    void badSettingStopsTheStart_data();
    void badSettingStopsTheStart();
    void missingFileStarts();
    void badAuditFolderStopsTheStart_data();
    void badAuditFolderStopsTheStart();
    void relativeFolderIsNextToTheIni();
    void previousToken_data();
    void previousToken();
};

void TestDroneParams::defaults()
{
    Params params;
    QCOMPARE(parse(params, {"drone"}), 0);
    QCOMPARE(params.optLogsDisabled(), true);
    QCOMPARE(params.servicePortNumber(), 7878);
    QCOMPARE(params.argumentCount(), 0);
    QVERIFY(!params.rpcServerAddress().has_value());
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
    QVERIFY(params.rpcServerAddress().has_value());
    QCOMPARE(*params.rpcServerAddress(), QString("127.0.0.1"));

    Params more;
    QCOMPARE(parse(more, {"drone", "-d", "-a", "::1", "-p", "7879"}), 3);
    QVERIFY(more.rpcServerAddress().has_value());
    QCOMPARE(*more.rpcServerAddress(), QString("::1"));
    QCOMPARE(more.optLogsDisabled(), false);
    QCOMPARE(more.servicePortNumber(), 7879);
}

void TestDroneParams::emptyAddressOption()
{
    // -a "" is given, and empty: it is not the same as no -a
    Params params;
    QCOMPARE(parse(params, {"drone", "-a", ""}), 1);
    QVERIFY(params.rpcServerAddress().has_value());
    QCOMPARE(*params.rpcServerAddress(), QString());
}

void TestDroneParams::listenAddress_data()
{
    QTest::addColumn<bool>("cmdLineGiven");
    QTest::addColumn<QString>("cmdLine");
    QTest::addColumn<QString>("ini");
    QTest::addColumn<bool>("ok");
    QTest::addColumn<QHostAddress>("expected");

    const QHostAddress sentinel("203.0.113.7");

    QTest::newRow("cmdLineWinsOverIni")
        << true << "127.0.0.1" << "0.0.0.0" << true
        << QHostAddress("127.0.0.1");
    QTest::newRow("bothEmptyIsAny")
        << false << QString() << QString() << true
        << QHostAddress(QHostAddress::Any);
    QTest::newRow("iniOnly")
        << false << QString() << "192.0.2.10" << true
        << QHostAddress("192.0.2.10");
    QTest::newRow("iniIpv6Loopback")
        << false << QString() << "::1" << true << QHostAddress("::1");
    QTest::newRow("cmdLineInvalid")
        << true << "bogus" << QString() << false << sentinel;
    QTest::newRow("cmdLineInvalidDoesNotFallBack")
        << true << "bogus" << "127.0.0.1" << false << sentinel;
    QTest::newRow("cmdLineEmptyGiven")
        << true << QString() << "127.0.0.1" << false << sentinel;
    QTest::newRow("cmdLineEmptyGivenNoIni")
        << true << QString() << QString() << false << sentinel;
    QTest::newRow("iniInvalid")
        << false << QString() << "bogus" << false << sentinel;
    QTest::newRow("iniLocalhost")
        << false << QString() << "localhost" << true
        << QHostAddress(QHostAddress::LocalHost);
    QTest::newRow("cmdLineLocalhostAnyCase")
        << true << "LocalHost" << "0.0.0.0" << true
        << QHostAddress(QHostAddress::LocalHost);
    QTest::newRow("iniOtherHostName")
        << false << QString() << "myhost" << false << sentinel;
}

void TestDroneParams::listenAddress()
{
    QFETCH(bool, cmdLineGiven);
    QFETCH(QString, cmdLine);
    QFETCH(QString, ini);
    QFETCH(bool, ok);
    QFETCH(QHostAddress, expected);

    const std::optional<QString> given =
            cmdLineGiven ? std::optional<QString>(cmdLine) : std::nullopt;

    QHostAddress address("203.0.113.7");
    QCOMPARE(rpcListenAddress(given, ini, &address), ok);
    QCOMPARE(address, expected);
}

void TestDroneParams::badSettingStopsTheStart_data()
{
    QTest::addColumn<QByteArray>("ini");
    QTest::addColumn<bool>("readable");
    // What the error must say; %1 is the file
    QTest::addColumn<QString>("error");

    QTest::newRow("badLimit")
        << QByteArray("[Safety]\nMaxRate=100,5\n") << true
        << QString("Safety/MaxRate ");
    QTest::newRow("groupInLowerCase")
        << QByteArray("[safety]\nMaxRate=100\n") << true
        << QString("safety/MaxRate ");
    QTest::newRow("lineWithoutEquals")
        << QByteArray("[Safety]\nMaxRate 100\n") << true << QString("%1: ");
    QTest::newRow("lineWithoutEqualsAndNoLimits")
        << QByteArray("[RpcServer]\nToken secret\n") << true
        << QString("%1: ");
    QTest::newRow("brokenSection")
        << QByteArray("[Safety\nMaxRate=100\n") << true << QString("%1: ");
#ifdef Q_OS_LINUX
    QTest::newRow("noReadPermission")
        << QByteArray("[Safety]\nMaxRate=100\n") << false << QString("%1: ");
#endif
}

void TestDroneParams::badSettingStopsTheStart()
{
    QFETCH(QByteArray, ini);
    QFETCH(bool, readable);
    QFETCH(QString, error);

    QTemporaryDir dir;
    QFile file(dir.filePath("drone.ini"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(ini);
    file.close();
    if (!readable) {
#ifdef Q_OS_LINUX
        if (::geteuid() == 0)
            QSKIP("root reads every file");
#endif
        QVERIFY(file.setPermissions(QFileDevice::Permissions()));
    }

    // What Drone::init() does before anything else
    const QSettings settings(file.fileName(), QSettings::IniFormat);
    QString problem;
    QVERIFY(!SafetyPolicy::fromSettings(settings, &problem));
    if (error.contains("%1"))
        error = error.arg(QDir::toNativeSeparators(settings.fileName()));
    QVERIFY2(problem.startsWith(error), qPrintable(problem));
    QVERIFY2(!problem.contains("secret"), qPrintable(problem));
}

void TestDroneParams::missingFileStarts()
{
    QTemporaryDir dir;
    const QSettings settings(dir.filePath("drone.ini"), QSettings::IniFormat);

    QString problem;
    const auto policy = SafetyPolicy::fromSettings(settings, &problem);
    QVERIFY2(policy, qPrintable(problem));
    QCOMPARE(policy->maxBitsPerSec, 0.);
    QVERIFY(policy->targets.isEmpty());
}

void TestDroneParams::badAuditFolderStopsTheStart_data()
{
    QTest::addColumn<QByteArray>("ini");
    // What the error must say
    QTest::addColumn<QString>("error");

    QTest::newRow("empty")
        << QByteArray("[Audit]\nFolder=\n") << QString("Audit/Folder ");
    QTest::newRow("unknownKey")
        << QByteArray("[Audit]\nFoldr=log\n") << QString("Audit/Foldr ");
    QTest::newRow("groupInLowerCase")
        << QByteArray("[audit]\nFolder=log\n") << QString("audit/Folder ");
    QTest::newRow("aList")
        << QByteArray("[Audit]\nFolder=a,b\n") << QString("Audit/Folder ");
    QTest::newRow("aFileInItsPlace")
        << QByteArray("[Audit]\nFolder=drone.ini\n") << QString("drone.ini: ");
}

void TestDroneParams::badAuditFolderStopsTheStart()
{
    QFETCH(QByteArray, ini);
    QFETCH(QString, error);

    QTemporaryDir dir;
    QFile file(dir.filePath("drone.ini"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(ini);
    file.close();

    // What Drone::init() does: read the key, then open the log in the folder
    const QSettings settings(file.fileName(), QSettings::IniFormat);
    QString problem;
    const auto folder = auditFolderFromSettings(settings, &problem);
    if (folder) {
        QVERIFY(!folder->isEmpty());
        AuditLog log;
        QVERIFY(!log.open(*folder, &problem));
        QVERIFY2(problem.contains(error), qPrintable(problem));
    }
    else
        QVERIFY2(problem.startsWith(error), qPrintable(problem));
}

void TestDroneParams::relativeFolderIsNextToTheIni()
{
    QTemporaryDir dir;
    const auto folderOf = [&dir](const QByteArray &ini) {
        QFile file(dir.filePath("drone.ini"));
        if (!file.open(QIODevice::WriteOnly))
            return std::optional<QString>();
        file.write(ini);
        file.close();
        const QSettings settings(file.fileName(), QSettings::IniFormat);
        QString problem;
        return auditFolderFromSettings(settings, &problem);
    };

    QCOMPARE(folderOf("[Audit]\nFolder=log/drone\n"),
             std::optional<QString>(dir.filePath("log/drone")));
    const QString absolute = QDir::tempPath() + "/elsewhere";
    QCOMPARE(folderOf("[Audit]\nFolder=" + absolute.toUtf8() + "\n"),
             std::optional<QString>(absolute));
    QCOMPARE(folderOf("[Safety]\nMaxRate=100\n"),
             std::optional<QString>(QString()));
}

void TestDroneParams::previousToken_data()
{
    QTest::addColumn<QByteArray>("ini");
    // The whole line on stderr that stops the start; empty: drone starts
    QTest::addColumn<QString>("error");

    const QByteArray now = "new-token-of-this-test";
    const QByteArray old = "old-token-of-this-test";
    const auto ini = [](const QByteArray &token, const QByteArray &previous) {
        return "[RpcServer]\nToken=" + token + "\nPreviousToken=" + previous
            + "\n";
    };
    const QString needsToken("RpcServer/PreviousToken needs RpcServer/Token: "
        "it is the token that clients may still use after a change");

    QTest::newRow("both") << ini(now, old) << QString();
    QTest::newRow("only the token")
        << "[RpcServer]\nToken=" + now + "\n" << QString();
    QTest::newRow("empty previous one") << ini(now, "") << QString();
    QTest::newRow("no token")
        << "[RpcServer]\nPreviousToken=" + old + "\n" << needsToken;
    QTest::newRow("empty token") << ini("", old) << needsToken;
    QTest::newRow("the same") << ini(now, now)
        << QString("RpcServer/PreviousToken is the same as RpcServer/Token");
    QTest::newRow("short") << ini(now, "short-token")
        << QString("RpcServer/PreviousToken is too short: "
                   "use at least 16 characters");
    QTest::newRow("comma") << ini(now, "old-token-of,this-test")
        << QString("RpcServer/PreviousToken contains a comma: "
                   "put the whole value in double quotes");
    QTest::newRow("short token") << ini("short-token", old)
        << QString("RpcServer/Token is too short: use at least 16 characters");
}

void TestDroneParams::previousToken()
{
    QFETCH(QByteArray, ini);
    QFETCH(QString, error);

    QTemporaryDir dir;
    QFile file(dir.filePath("drone.ini"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(ini);
    file.close();

    // What Drone::init() does; 'problem' is what it writes on stderr
    const QSettings settings(file.fileName(), QSettings::IniFormat);
    QByteArray token, previous;
    QString problem;
    QCOMPARE(rpcTokensFromSettings(
                 settings.value("RpcServer/Token"),
                 settings.value("RpcServer/PreviousToken"),
                 &token, &previous, &problem),
             error.isEmpty());
    QCOMPARE(problem, error);   // a fixed text: no token in it
    if (error.isEmpty()) {
        QCOMPARE(token, QByteArray("new-token-of-this-test"));
        QCOMPARE(previous, QByteArray(ini.contains("old-token")
                                          ? "old-token-of-this-test" : ""));
    }
}

QTEST_APPLESS_MAIN(TestDroneParams)
#include "tst_droneparams.moc"
