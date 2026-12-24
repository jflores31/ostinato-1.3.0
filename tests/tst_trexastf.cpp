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

// The TRex ASTF adapter (server/engines/trexastf.*) and the ASTF side of
// ost_trex_run.py, with a fake TRex client (tests/data/trex/fake); without
// Python 3 the tests that run it are skipped

#include "engines/trexastf.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

#include <limits>

namespace {

#ifdef OST_PYTHON3
#define NEEDS_PYTHON() do {} while (false)
#else
#define NEEDS_PYTHON() QSKIP("no Python 3 interpreter")
#endif

AstfProfile validProfile()
{
    AstfProfile profile;
    profile.clientNet = "16.0.0.0/24";
    profile.serverNet = "48.0.0.0/24";
    profile.connectionsPerSec = 100;
    profile.durationSec = 10;
    profile.requestBytes = 100;
    profile.responseBytes = 1000;
    return profile;
}

TrexSettings fakeSettings(const QString &server)
{
    TrexSettings settings;
#ifdef OST_PYTHON3
    settings.python = QStringLiteral(OST_PYTHON3);
#endif
    settings.script = QStringLiteral(OST_TREX_SCRIPT);
    settings.clientPath = QStringLiteral(OST_TREX_FAKE);
    settings.server = server;
    settings.silenceTimeoutMs = 20000;
    settings.stopGraceMs = 10000;
    return settings;
}

QJsonDocument parse(const QByteArray &json)
{
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError)
        qWarning("%s: %s", qPrintable(error.errorString()), json.constData());
    return document;
}

bool writeFile(const QString &path, const QByteArray &data)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

// The calls that the fake client got
QList<QJsonArray> calls()
{
    QList<QJsonArray> made;
    QFile log(qEnvironmentVariable("OST_FAKE_TREX_LOG"));
    if (log.open(QIODevice::ReadOnly)) {
        while (!log.atEnd())
            made.append(parse(log.readLine()).array());
    }
    return made;
}

QStringList callNames()
{
    QStringList names;
    for (const QJsonArray &call : calls())
        names.append(call.at(0).toString());
    return names;
}

// What scriptCalls expects for validProfile() with a duration of 1 s
const char *kCalls = R"json([
  ["ASTFClient", {"username": "ostinato-drone", "server": "fake-ok"}],
  ["connect", {}], ["acquire", {"force": false}], ["get_all_ports", {}],
  ["clear_profile", {}],
  ["load_profile", {"profile": {"ASTFProfile": {
    "default_ip_gen": {"ASTFIPGen": {
      "dist_client": {"ASTFIPGenDist": {"distribution": "seq",
                      "ip_range": ["16.0.0.0", "16.0.0.255"]}},
      "dist_server": {"ASTFIPGenDist": {"distribution": "seq",
                      "ip_range": ["48.0.0.0", "48.0.0.255"]}}}},
    "templates": {"ASTFTemplate": {
      "client_template": {"ASTFTCPClientTemplate": {
        "ip_gen": {"ASTFIPGen": {
          "dist_client": {"ASTFIPGenDist": {"distribution": "seq",
                          "ip_range": ["16.0.0.0", "16.0.0.255"]}},
          "dist_server": {"ASTFIPGenDist": {"distribution": "seq",
                          "ip_range": ["48.0.0.0", "48.0.0.255"]}}}},
        "program": [["send", "q", 100, "q"], ["recv", 1000]],
        "port": 80, "cps": 100}},
      "server_template": {"ASTFTCPServerTemplate": {
        "program": [["recv", 100], ["send", "r", 1000, "r"]],
        "assoc": {"ASTFAssociation": {"rules":
                  {"ASTFAssociationRule": {"port": 80}}}}}}}}}}}],
  ["clear_stats", {}], ["start", {"mult": 1, "duration": 1}],
  ["get_traffic_stats", {"skip_zero": false}], ["wait_on_traffic", {}],
  ["get_traffic_stats", {"skip_zero": false}],
  ["disconnect", {"stop_traffic": true, "release_ports": true}]
])json";

} // namespace

Q_DECLARE_METATYPE(AstfProfile)

class TestTrexAstf : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { QVERIFY(dir_.isValid()); }

    // one log of calls per test
    void init()
    {
        qputenv("OST_FAKE_TREX_LOG", QFile::encodeName(
            dir_.filePath(QStringLiteral("calls%1.log").arg(++logs_))));
    }

    void jobMatchesReference()
    {
        const QJsonObject job = trexAstfJob(validProfile());
        const QString path = QStringLiteral(OST_TREX_JOBS "/astf.json");
        if (qEnvironmentVariableIntValue("OST_TREX_WRITE_REFERENCES"))
            QVERIFY(writeFile(path, QJsonDocument(job).toJson()));
        QFile file(path);
        QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(path));
        const QJsonObject reference = parse(file.readAll()).object();
        QVERIFY2(job == reference, QJsonDocument(job).toJson().constData());
    }

    void jobHasNoUserText_data()
    {
        QTest::addColumn<QString>("net");
        QTest::newRow("leading space") << " 16.0.0.0/24";
        QTest::newRow("leading zero") << "016.0.0.0/24";
        QTest::newRow("end of line") << "16.0.0.0/24\n";
        QTest::newRow("text after") << "16.0.0.0/24\"}, \"x\": \"";
        QTest::newRow("prefix with zero") << "16.0.0.0/024";
    }

    void jobHasNoUserText()
    {
        QFETCH(QString, net);
        AstfProfile profile = validProfile();
        profile.clientNet = net;
        if (!validateAstf(profile).isEmpty())
            return;     // refused
        QCOMPARE(trexAstfJob(profile).value("astf").toObject()
                     .value("client_range").toArray(),
                 (QJsonArray{"16.0.0.0", "16.0.0.255"}));
    }

    void outOfRange_data()
    {
        QTest::addColumn<AstfProfile>("profile");
        QTest::addColumn<QString>("field");     // of the issue; empty: none

        const auto row = [](const char *name, auto member, auto value,
                            const char *field) {
            AstfProfile profile = validProfile();
            profile.*member = value;
            QTest::newRow(name) << profile << QString(field);
        };
        const auto net = [&](const char *name, const char *text, bool good) {
            row(name, &AstfProfile::clientNet, QString(text),
                good ? "" : "clientNet");
        };
        net("/8", "16.0.0.0/8", true);
        net("/7", "16.0.0.0/7", false);
        net("/32", "16.0.0.1/32", true);
        net("/33", "16.0.0.1/33", false);
        net("no prefix", "16.0.0.0", false);
        net("octet 256", "16.0.256.0/24", false);
        net("host bits", "16.0.0.1/24", false);
        net("host bits of /8", "16.1.0.0/8", false);
        net("first octet 0", "0.0.0.0/8", false);
        net("first octet 1", "1.0.0.0/8", true);
        net("first octet 126", "126.0.0.0/8", true);
        net("loopback", "127.0.0.0/8", false);
        net("first octet 128", "128.0.0.0/8", true);
        net("first octet 223", "223.255.255.0/24", true);
        net("multicast", "224.0.0.0/24", false);
        net("IPv6", "fd00::/64", false);
        net("empty", "", false);
        row("long text", &AstfProfile::clientNet, QString(200, 'x'),
            "clientNet");
        row("server host bits", &AstfProfile::serverNet,
            QString("48.0.0.1/24"), "serverNet");
        row("the same network", &AstfProfile::serverNet,
            QString("16.0.0.0/24"), "serverNet");
        row("server inside client", &AstfProfile::serverNet,
            QString("16.0.0.128/25"), "serverNet");
        row("client inside server", &AstfProfile::serverNet,
            QString("16.0.0.0/8"), "serverNet");
        row("the next network", &AstfProfile::serverNet,
            QString("16.0.1.0/24"), "");

        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();
        const auto cps = &AstfProfile::connectionsPerSec;
        row("cps 0.5", cps, 0.5, "");
        row("cps under 0.5", cps, 0.4999, "connectionsPerSec");
        row("cps 10M", cps, 1e7, "");
        row("cps over 10M", cps, 1e7 + 1, "connectionsPerSec");
        row("cps NaN", cps, nan, "connectionsPerSec");
        row("cps infinite", cps, inf, "connectionsPerSec");
        const auto duration = &AstfProfile::durationSec;
        row("duration 0", duration, 0.0, "durationSec");
        row("duration negative", duration, -1.0, "durationSec");
        row("duration tiny", duration, 1e-9, "");
        row("duration one day", duration, 86400.0, "");
        row("duration over a day", duration, 86400.001, "durationSec");
        row("duration NaN", duration, nan, "durationSec");
        row("duration infinite", duration, inf, "durationSec");
        const quint32 gib = 1u << 30;
        row("request 0", &AstfProfile::requestBytes, 0u, "requestBytes");
        row("request 1", &AstfProfile::requestBytes, 1u, "");
        row("request 1 GiB", &AstfProfile::requestBytes, gib, "");
        row("request over 1 GiB", &AstfProfile::requestBytes, gib + 1,
            "requestBytes");
        row("response 0", &AstfProfile::responseBytes, 0u, "responseBytes");
        row("response 1", &AstfProfile::responseBytes, 1u, "");
        row("response 1 GiB", &AstfProfile::responseBytes, gib, "");
        row("response over 1 GiB", &AstfProfile::responseBytes, gib + 1,
            "responseBytes");
        const auto port = &AstfProfile::serverPort;
        row("port 0", port, quint16(0), "serverPort");
        row("port 1", port, quint16(1), "");
        row("port 65535", port, quint16(65535), "");
    }

    void outOfRange()
    {
        QFETCH(AstfProfile, profile);
        QFETCH(QString, field);

        const QList<ValidationIssue> issues = validateAstf(profile);
        if (field.isEmpty()) {
            QVERIFY2(issues.isEmpty(),
                     qPrintable(issues.value(0).reason));
            return;
        }
        QCOMPARE(issues.size(), 1);
        QCOMPARE(issues.first().code, "out_of_range");
        QCOMPARE(issues.first().field, field);
        QVERIFY(!issues.first().reason.isEmpty());
        QVERIFY(!issues.first().reason.contains(QString(65, 'x')));
    }

    // each reason says what was received
    void allProblemsAtOnce()
    {
        AstfProfile empty;
        empty.serverPort = 0;
        QStringList fields;
        for (const ValidationIssue &issue : validateAstf(empty)) {
            QCOMPARE(issue.code, "out_of_range");
            fields.append(issue.field);
        }
        QCOMPARE(fields.join(' '), "clientNet serverNet connectionsPerSec "
                 "durationSec requestBytes responseBytes serverPort");

        AstfProfile profile = validProfile();
        profile.clientNet = "home";
        profile.durationSec = 90000;
        const QList<ValidationIssue> issues = validateAstf(profile);
        QCOMPARE(issues.size(), 2);
        QVERIFY(issues.at(0).reason.contains("home"));
        QVERIFY(issues.at(1).reason.contains("90000"));
    }

    void neverRunsAnInvalidProfile()
    {
        AstfProfile profile = validProfile();
        profile.durationSec = 0;
        TrexAstfRun run(fakeSettings("fake-ok"));
        QCOMPARE(run.state(), JobState::Draft);
        const BackendResult result = run.start(profile);
        QVERIFY(!result.ok);
        QVERIFY2(result.error.contains("durationSec"),
                 qPrintable(result.error));
        QVERIFY(!run.isStarting());
        QCOMPARE(run.state(), JobState::Failed);
        QVERIFY(run.stop().ok);
        QCOMPARE(callNames(), QStringList());
    }

    void runs()
    {
        NEEDS_PYTHON();
        AstfProfile profile = validProfile();
        profile.durationSec = 1;
        TrexAstfRun run(fakeSettings("fake-ok"));
        QVERIFY(run.start(profile).ok);
        QVERIFY(run.isStarting());
        QCOMPARE(run.state(), JobState::Preparing);
        QVERIFY(!run.start(profile).ok);    // one run per object
        QTRY_COMPARE_WITH_TIMEOUT(run.state(), JobState::Completed, 20000);
        QVERIFY(!run.isStarting());
        QCOMPARE(run.failure(), QString());
        QCOMPARE(run.connectionErrors(), QString());
        const AstfStats stats = run.stats();
        QCOMPARE(stats.attempted, 100u);
        QCOMPARE(stats.established, 100u);
        QCOMPARE(stats.closed, 100u);
        QCOMPARE(stats.errors, 0u);
        QVERIFY(stats.seconds >= 0.5);
        QVERIFY(run.stop().ok);
    }

    void scriptCalls()
    {
        NEEDS_PYTHON();
        AstfProfile profile = validProfile();
        profile.durationSec = 1;
        TrexAstfRun run(fakeSettings("fake-ok"));
        QVERIFY(run.start(profile).ok);
        QTRY_COMPARE_WITH_TIMEOUT(run.state(), JobState::Completed, 20000);
        QVERIFY(run.stop().ok);

        const QJsonArray expected = parse(kCalls).array();
        const QList<QJsonArray> made = calls();
        QCOMPARE(made.size(), expected.size());
        for (int i = 0; i < made.size(); i++)
            QCOMPARE(made.at(i), expected.at(i).toArray());
    }

    void connectionsThatFail_data()
    {
        QTest::addColumn<QString>("server");
        QTest::addColumn<quint64>("errors");
        QTest::addColumn<QString>("text");

        const QString missing =
            QStringLiteral("5 of 100 connections were not established");
        QTest::newRow("dropped") << "fake-drops" << quint64(5)
            << missing + " (client tcps_conndrops 5)";
        QTest::newRow("errors on both sides") << "fake-both-sides"
            << quint64(7)
            << missing + " (client tcps_conndrops 5, server err_no_syn 2)";
        QTest::newRow("no error counter") << "fake-short" << quint64(0)
            << missing;
        QTest::newRow("errors, all established") << "fake-late-errors"
            << quint64(2) << "server err_no_syn 2";
    }

    void connectionsThatFail()
    {
        NEEDS_PYTHON();
        QFETCH(QString, server);
        QFETCH(quint64, errors);
        QFETCH(QString, text);

        AstfProfile profile = validProfile();
        profile.durationSec = 1;
        TrexAstfRun run(fakeSettings(server));
        QVERIFY(run.start(profile).ok);
        QCOMPARE(run.connectionErrors(), QString());    // not ended
        QTRY_COMPARE_WITH_TIMEOUT(run.state(), JobState::Completed, 20000);
        QCOMPARE(run.failure(), QString());
        QCOMPARE(run.stats().errors, errors);
        QCOMPARE(run.connectionErrors(), text);
    }

    void stopWhileRunning()
    {
        NEEDS_PYTHON();
        TrexAstfRun run(fakeSettings("fake-endless"));
        QVERIFY(run.start(validProfile()).ok);
        QTRY_VERIFY_WITH_TIMEOUT(!run.isStarting(), 20000);
        QCOMPARE(run.state(), JobState::Running);
        run.requestStop();
        const BackendResult result = run.stop();
        QVERIFY2(result.ok, qPrintable(result.error));
        QCOMPARE(run.state(), JobState::Completed);
        QCOMPARE(run.failure(), QString());
        QVERIFY(callNames().contains("stop"));
        QCOMPARE(callNames().last(), "disconnect");
        // stopped by drone: what was not established yet is no error
        QVERIFY(run.stats().established < run.stats().attempted);
        QCOMPARE(run.connectionErrors(), QString());
        QVERIFY(run.stop().ok);
    }

    void stopWhileStarting_data()
    {
        QTest::addColumn<QString>("server");
        QTest::addColumn<QString>("during");    // the call that takes long
        QTest::addColumn<bool>("sent");         // the traffic was started
        QTest::newRow("connecting") << "fake-slow" << "connect" << false;
        QTest::newRow("starting") << "fake-slow-start" << "start" << true;
    }

    void stopWhileStarting()
    {
        NEEDS_PYTHON();
        QFETCH(QString, server);
        QFETCH(QString, during);
        QFETCH(bool, sent);

        TrexAstfRun run(fakeSettings(server));
        QVERIFY(run.start(validProfile()).ok);
        QTRY_VERIFY_WITH_TIMEOUT(callNames().contains(during), 20000);
        run.requestStop();
        const BackendResult result = run.stop();
        QCOMPARE(result.ok, sent);
        if (!sent) {
            QVERIFY2(result.error.contains("stopped before"),
                     qPrintable(result.error));
        }
        QCOMPARE(run.state(),
                 sent ? JobState::Completed : JobState::Failed);
        QVERIFY(!run.isStarting());
        QCOMPARE(callNames().contains("start"), sent);
        QCOMPARE(callNames().contains("stop"), sent);
        QCOMPARE(callNames().last(), "disconnect");
    }

    void flowsThatNeverClose()
    {
        NEEDS_PYTHON();
        // the script alone: drone always gives 10 s to close
        QJsonObject job = trexAstfJob(validProfile());
        QJsonObject astf = job["astf"].toObject();
        astf.insert("duration", 0.3);
        astf.insert("close_timeout", 0.3);
        job.insert("astf", astf);
        const QString path = dir_.filePath("job.json");
        QVERIFY(writeFile(path, QJsonDocument(job).toJson()));
        QList<QJsonObject> lines;
        const ExternalJobEnd end = runScript("fake-open", path, &lines);
        QVERIFY2(end.exitCode == 0, end.errorTail.constData());
        QCOMPARE(lines.last().value("event"), "end");
        QCOMPARE(lines.last().value("stopped"), false);
        QCOMPARE(lines.last().value("message"),
                 "connections still open 0.3 s after the end were cut");
        QVERIFY(callNames().contains("stop"));

        // and drone says it of the run
        AstfProfile profile = validProfile();
        profile.durationSec = 0.3;
        TrexAstfRun run(fakeSettings("fake-open"));
        QVERIFY(run.start(profile).ok);
        QTRY_COMPARE_WITH_TIMEOUT(run.state(), JobState::Completed, 30000);
        QCOMPARE(run.connectionErrors(),
                 "connections still open 10 s after the end were cut");
    }

    void wrongNumberOfPorts_data()
    {
        QTest::addColumn<QString>("server");
        QTest::addColumn<QString>("ports");
        QTest::newRow("one") << "fake-1port" << "1";
        QTest::newRow("four") << "fake-4ports" << "4";
    }

    void wrongNumberOfPorts()
    {
        NEEDS_PYTHON();
        QFETCH(QString, server);
        QFETCH(QString, ports);

        TrexAstfRun run(fakeSettings(server));
        QVERIFY(run.start(validProfile()).ok);
        QTRY_COMPARE_WITH_TIMEOUT(run.state(), JobState::Failed, 20000);
        QTRY_VERIFY_WITH_TIMEOUT(run.failure().endsWith("it has " + ports),
                                 20000);
        QVERIFY(!callNames().contains("start"));
        QVERIFY(!callNames().contains("load_profile"));
    }

    void errorTextIsShort()
    {
        NEEDS_PYTHON();
        TrexAstfRun run(fakeSettings("fake-bad-profile"));
        QVERIFY(run.start(validProfile()).ok);
        QTRY_COMPARE_WITH_TIMEOUT(run.failure(), "TRex: bad profile", 20000);
        QCOMPARE(run.state(), JobState::Failed);
    }

    void stlJobNeedsAPort()
    {
        NEEDS_PYTHON();
        const QString path = dir_.filePath("stl.json");
        QVERIFY(writeFile(path, "{\"streams\": []}"));
        QList<QJsonObject> lines;
        QCOMPARE(runScript("fake-ok", path, &lines).exitCode, 1);
        QCOMPARE(lines.size(), 1);
        const QString message = lines.first().value("message").toString();
        QVERIFY2(message.contains("--port"), qPrintable(message));
    }

private:
    // ost_trex_run.py with no --port, to its end
    ExternalJobEnd runScript(const QString &server, const QString &jobPath,
                             QList<QJsonObject> *lines)
    {
        const TrexSettings settings = fakeSettings(server);
        ExternalJobSpec spec;
        spec.program = settings.python;
        spec.arguments = QStringList{"-I", "-B", settings.script,
            "--client-path=" + settings.clientPath, "--server=" + server,
            "--job=" + jobPath};
        spec.silenceTimeoutMs = 20000;
        ExternalJob job;
        job.start(spec, [lines](const QByteArray &line) {
            lines->append(parse(line).object());
        });
        job.waitForEnd(30000);
        return job.end();
    }

    QTemporaryDir dir_;
    int logs_ = 0;
};

QTEST_GUILESS_MAIN(TestTrexAstf)
#include "tst_trexastf.moc"
