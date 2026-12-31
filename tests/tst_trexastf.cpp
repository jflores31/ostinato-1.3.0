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

// The ASTF side of the TRex engine (server/engines/trexastf.*, trexstl.*, the
// profile in common/astfprofile.*) and of ost_trex_run.py, with a fake TRex
// client (tests/data/trex/fake); without Python 3 the tests that run it are
// skipped

#include "astfprofile.h"
#include "engines/engineport.h"
#include "engines/trexastf.h"
#include "engines/trexstl.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

#include <functional>
#include <limits>

namespace {

using Profile = OstProto::AstfProfile;

#ifdef OST_PYTHON3
#define NEEDS_PYTHON() do {} while (false)
#else
#define NEEDS_PYTHON() QSKIP("no Python 3 interpreter")
#endif

Profile validProfile()
{
    Profile profile;
    profile.set_client_net("16.0.0.0/24");
    profile.set_server_net("48.0.0.0/24");
    profile.set_connections_per_sec(100);
    profile.set_duration_sec(10);
    profile.set_request_bytes(100);
    profile.set_response_bytes(1000);
    profile.set_server_port(80);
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

// A port of a TRex server, with its backend, on the fake client
struct Trex
{
    explicit Trex(const QString &server)
        : port(0, "trex:0"), backend(&port, fakeSettings(server), 0) {}

    BackendResult start(const Profile &profile)
    {
        const BackendResult result = backend.prepareAstf(profile);
        return result.ok ? backend.start() : result;
    }
    OstProto::AstfStats stats() const
    {
        return backend.astfStats().value_or(OstProto::AstfStats());
    }
    QString connectionErrors() const
    {
        return QString::fromStdString(stats().notes());
    }

    EnginePort port;
    TrexStlBackend backend;
};

} // namespace

Q_DECLARE_METATYPE(OstProto::AstfProfile)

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
        Profile profile = validProfile();
        profile.set_client_net(net.toStdString());
        if (!validateAstf(profile).isEmpty())
            return;     // refused
        QCOMPARE(trexAstfJob(profile).value("astf").toObject()
                     .value("client_range").toArray(),
                 (QJsonArray{"16.0.0.0", "16.0.0.255"}));
    }

    void outOfRange_data()
    {
        QTest::addColumn<Profile>("profile");
        QTest::addColumn<QString>("field");     // of the issue; empty: none

        const auto row = [](const char *name, auto set, auto value,
                            const char *field) {
            Profile profile = validProfile();
            set(profile, value);
            QTest::newRow(name) << profile << QString(field);
        };
        const auto clientNet = [](Profile &p, const QString &v) {
            p.set_client_net(v.toStdString());
        };
        const auto serverNet = [](Profile &p, const QString &v) {
            p.set_server_net(v.toStdString());
        };
        const auto net = [&](const char *name, const char *text, bool good) {
            row(name, clientNet, QString(text), good ? "" : "client_net");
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
        row("long text", clientNet, QString(200, 'x'), "client_net");
        row("server host bits", serverNet, QString("48.0.0.1/24"),
            "server_net");
        row("the same network", serverNet, QString("16.0.0.0/24"),
            "server_net");
        row("server inside client", serverNet, QString("16.0.0.128/25"),
            "server_net");
        row("client inside server", serverNet, QString("16.0.0.0/8"),
            "server_net");
        row("the next network", serverNet, QString("16.0.1.0/24"), "");

        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();
        const auto cps = [](Profile &p, double v) {
            p.set_connections_per_sec(v);
        };
        row("cps 0.5", cps, 0.5, "");
        row("cps under 0.5", cps, 0.4999, "connections_per_sec");
        row("cps 10M", cps, 1e7, "");
        row("cps over 10M", cps, 1e7 + 1, "connections_per_sec");
        row("cps NaN", cps, nan, "connections_per_sec");
        row("cps infinite", cps, inf, "connections_per_sec");
        const auto duration = [](Profile &p, double v) {
            p.set_duration_sec(v);
        };
        row("duration 0", duration, 0.0, "duration_sec");
        row("duration negative", duration, -1.0, "duration_sec");
        row("duration tiny", duration, 1e-9, "");
        row("duration one day", duration, 86400.0, "");
        row("duration over a day", duration, 86400.001, "duration_sec");
        row("duration NaN", duration, nan, "duration_sec");
        row("duration infinite", duration, inf, "duration_sec");
        const quint32 gib = 1u << 30;
        const auto request = [](Profile &p, quint32 v) {
            p.set_request_bytes(v);
        };
        const auto response = [](Profile &p, quint32 v) {
            p.set_response_bytes(v);
        };
        row("request 0", request, 0u, "request_bytes");
        row("request 1", request, 1u, "");
        row("request 1 GiB", request, gib, "");
        row("request over 1 GiB", request, gib + 1, "request_bytes");
        row("response 0", response, 0u, "response_bytes");
        row("response 1", response, 1u, "");
        row("response 1 GiB", response, gib, "");
        row("response over 1 GiB", response, gib + 1, "response_bytes");
        const auto port = [](Profile &p, quint32 v) { p.set_server_port(v); };
        row("port 0", port, 0u, "server_port");
        row("port 1", port, 1u, "");
        row("port 65535", port, 65535u, "");
        row("port 65536", port, 65536u, "server_port");
    }

    void outOfRange()
    {
        QFETCH(Profile, profile);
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
        QStringList fields;
        for (const ValidationIssue &issue : validateAstf(Profile())) {
            QCOMPARE(issue.code, "out_of_range");
            fields.append(issue.field);
        }
        QCOMPARE(fields.join(' '), "client_net server_net connections_per_sec "
                 "duration_sec request_bytes response_bytes server_port");

        Profile profile = validProfile();
        profile.set_client_net("home");
        profile.set_duration_sec(90000);
        const QList<ValidationIssue> issues = validateAstf(profile);
        QCOMPARE(issues.size(), 2);
        QVERIFY(issues.at(0).reason.contains("home"));
        QVERIFY(issues.at(1).reason.contains("90000"));
    }

    void neverRunsAnInvalidProfile()
    {
        Profile profile = validProfile();
        profile.set_duration_sec(0);
        Trex run("fake-ok");
        QCOMPARE(run.backend.state(), JobState::Draft);
        const BackendResult result = run.start(profile);
        QVERIFY(!result.ok);
        QVERIFY2(result.error.contains("duration_sec"),
                 qPrintable(result.error));
        QVERIFY(!run.backend.isStarting());
        QCOMPARE(run.backend.state(), JobState::Failed);
        QVERIFY(run.backend.stop().ok);
        QCOMPARE(callNames(), QStringList());
    }

    void runs()
    {
        NEEDS_PYTHON();
        Profile profile = validProfile();
        profile.set_duration_sec(1);
        Trex run("fake-ok");
        QVERIFY(run.start(profile).ok);
        QVERIFY(run.backend.isStarting());
        QCOMPARE(run.backend.state(), JobState::Preparing);
        QVERIFY(!run.start(profile).ok);    // one run at a time
        QVERIFY(!run.backend.start().ok);
        QTRY_COMPARE_WITH_TIMEOUT(run.backend.state(), JobState::Completed,
                                  20000);
        QVERIFY(!run.backend.isStarting());
        QCOMPARE(run.backend.failure(), QString());
        QCOMPARE(run.connectionErrors(), QString());
        const OstProto::AstfStats stats = run.stats();
        QCOMPARE(stats.attempted(), 100u);
        QCOMPARE(stats.established(), 100u);
        QCOMPARE(stats.closed(), 100u);
        QCOMPARE(stats.errors(), 0u);
        QVERIFY(run.backend.lastDuration() >= 0.5);
        QVERIFY(run.backend.stop().ok);
    }

    void scriptCalls()
    {
        NEEDS_PYTHON();
        Profile profile = validProfile();
        profile.set_duration_sec(1);
        Trex run("fake-ok");
        QVERIFY(run.start(profile).ok);
        QTRY_COMPARE_WITH_TIMEOUT(run.backend.state(), JobState::Completed,
                                  20000);
        QVERIFY(run.backend.stop().ok);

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

        Profile profile = validProfile();
        profile.set_duration_sec(1);
        Trex run(server);
        QVERIFY(run.start(profile).ok);
        QCOMPARE(run.connectionErrors(), QString());    // not ended
        QTRY_COMPARE_WITH_TIMEOUT(run.backend.state(), JobState::Completed,
                                  20000);
        QCOMPARE(run.backend.failure(), QString());
        QCOMPARE(run.stats().errors(), errors);
        QCOMPARE(run.connectionErrors(), text);
    }

    void stopWhileRunning()
    {
        NEEDS_PYTHON();
        Trex run("fake-endless");
        QVERIFY(run.start(validProfile()).ok);
        QTRY_VERIFY_WITH_TIMEOUT(!run.backend.isStarting(), 20000);
        QCOMPARE(run.backend.state(), JobState::Running);
        run.backend.requestStop();
        const BackendResult result = run.backend.stop();
        QVERIFY2(result.ok, qPrintable(result.error));
        QCOMPARE(run.backend.state(), JobState::Completed);
        QCOMPARE(run.backend.failure(), QString());
        QVERIFY(callNames().contains("stop"));
        QCOMPARE(callNames().last(), "disconnect");
        // stopped by drone: what was not established yet is no error
        QVERIFY(run.stats().established() < run.stats().attempted());
        QCOMPARE(run.connectionErrors(), QString());
        QVERIFY(run.backend.stop().ok);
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

        Trex run(server);
        QVERIFY(run.start(validProfile()).ok);
        QTRY_VERIFY_WITH_TIMEOUT(callNames().contains(during), 20000);
        run.backend.requestStop();
        const BackendResult result = run.backend.stop();
        QCOMPARE(result.ok, sent);
        if (!sent) {
            QVERIFY2(result.error.contains("stopped before"),
                     qPrintable(result.error));
        }
        QCOMPARE(run.backend.state(),
                 sent ? JobState::Completed : JobState::Failed);
        QVERIFY(!run.backend.isStarting());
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
        Profile profile = validProfile();
        profile.set_duration_sec(0.3);
        Trex run("fake-open");
        QVERIFY(run.start(profile).ok);
        QTRY_COMPARE_WITH_TIMEOUT(run.backend.state(), JobState::Completed,
                                  30000);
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

        Trex run(server);
        QVERIFY(run.start(validProfile()).ok);
        QTRY_COMPARE_WITH_TIMEOUT(run.backend.state(), JobState::Failed, 20000);
        QTRY_VERIFY_WITH_TIMEOUT(
            run.backend.failure().endsWith("it has " + ports), 20000);
        QVERIFY(!callNames().contains("start"));
        QVERIFY(!callNames().contains("load_profile"));
    }

    void errorTextIsShort()
    {
        NEEDS_PYTHON();
        Trex run("fake-bad-profile");
        QVERIFY(run.start(validProfile()).ok);
        QTRY_COMPARE_WITH_TIMEOUT(run.backend.failure(), "TRex: bad profile",
                                  20000);
        QCOMPARE(run.backend.state(), JobState::Failed);
    }

    // the next transmit of streams applies them as always
    void pendingStreamChangesStay()
    {
        NEEDS_PYTHON();
        Trex run("fake-ok");
        run.port.setDirty();
        const BackendResult result = run.start(validProfile());
        QVERIFY2(result.ok, qPrintable(result.error));
        QVERIFY(run.port.isDirty());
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
