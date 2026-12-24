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

#include "externaljob.h"
#include "jobstore.h"

#include <QDeadlineTimer>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>

#include <ctime>
#include <memory>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <signal.h>
#include <unistd.h>
#endif

namespace {

// The lines of a job; its handler runs in the thread of the job
struct Lines
{
    ExternalJob::LineHandler handler()
    {
        return [this](const QByteArray &line) {
            {
                QMutexLocker lock(&mutex);
                lines.append(line);
                thread = QThread::currentThread();
            }
            count.release();
        };
    }

    QByteArrayList all()
    {
        QMutexLocker lock(&mutex);
        return lines;
    }

    // The pid in the first line, or 0 after 10 s without it
    qint64 pid()
    {
        if (!count.tryAcquire(1, 10000))
            return 0;
        return all().value(0).mid(4).toLongLong();
    }

    // The pids that a "tree" or a "leave" writes: its own and its child's
    bool tree(qint64 *parent, qint64 *child)
    {
        if (!count.tryAcquire(2, 20000))
            return false;
        *parent = all().value(0).mid(4).toLongLong();
        *child = all().value(1).mid(6).toLongLong();
        return *parent > 0 && *child > 0;
    }

    QMutex mutex;
    QByteArrayList lines;
    QThread *thread = nullptr;
    QSemaphore count;
};

bool processExists(qint64 pid)
{
#ifdef Q_OS_WIN
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, DWORD(pid));
    if (!process)
        return false;
    const bool running = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    CloseHandle(process);
    return running;
#else
    // a zombie (Z) is dead: only its parent has not asked yet. So is one that
    // goes away now (X), or between open() and read(), which then reads nothing
    QFile stat(QStringLiteral("/proc/%1/stat").arg(pid));
    if (stat.open(QIODevice::ReadOnly)) {
        const QByteArray line = stat.readAll();
        const QByteArray state = line.mid(line.lastIndexOf(')') + 2, 1);
        return !state.isEmpty() && state != "Z" && state != "X";
    }
    return ::kill(pid_t(pid), 0) == 0;
#endif
}

ExternalJobSpec engine(const QStringList &arguments)
{
    ExternalJobSpec spec;
    spec.program = QStringLiteral(FAKE_ENGINE);
    spec.arguments = arguments;
    return spec;
}

// The next line of 'process', or empty after 20 s without one
QByteArray readLine(QProcess &process)
{
    const QDeadlineTimer deadline(20000);
    while (!process.canReadLine()) {
        if (!process.waitForReadyRead(int(deadline.remainingTime())))
            return {};
    }
    return process.readLine().trimmed();
}

// The records of a JobStore under 'folder', with their paths
QStringList records(const QString &folder)
{
    QStringList files;
    QDirIterator it(folder, {"*.json"}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext())
        files.append(it.next());
    return files;
}

QJsonObject record(const QString &folder)
{
    QFile file(records(folder).value(0));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

bool writeFile(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

// The folders of the drones in that of a JobStore
// As a drone names its folder
const QString kDeadDrone = "/01234567-89ab-cdef-0123-456789abcdef/";

QStringList droneFolders(const QString &folder)
{
    return QDir(folder).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
}

// A job that is recorded in 'store'
ExternalJobSpec recorded(const QStringList &arguments, JobStore &store)
{
    ExternalJobSpec spec = engine(arguments);
    spec.onStarted = [&store, program = spec.program](qint64 pid) {
        return store.add("trex:0", program, pid);
    };
    return spec;
}

} // namespace

class TestExternalJob : public QObject
{
    Q_OBJECT

private slots:
    void endsWell()
    {
        Lines lines;
        ExternalJob job;

        QVERIFY(!job.isRunning());
        job.start(engine({"ok"}), lines.handler());
        QVERIFY(job.waitForEnd(10000));
        QVERIFY(!job.isRunning());

        const ExternalJobEnd end = job.end();
        QVERIFY(end.started);
        QVERIFY(!end.crashed);
        QVERIFY(!end.killed);
        QVERIFY(!end.silent);
        QCOMPARE(end.exitCode, 0);
        QCOMPARE(lines.all(), QByteArrayList({"one", "two", "last"}));
        QVERIFY(lines.thread != QThread::currentThread());

        // after the end, as often as wanted
        job.requestStop();
        job.requestStop();
        QVERIFY(job.waitForEnd(0));
    }

    void failsWithStderr()
    {
        Lines lines;
        ExternalJob job;

        job.start(engine({"fail"}), lines.handler());
        QVERIFY(job.waitForEnd(10000));

        const ExternalJobEnd end = job.end();
        QVERIFY(end.started);
        QVERIFY(!end.crashed);
        QVERIFY(!end.killed);
        QCOMPARE(end.exitCode, 3);
        QCOMPARE(end.errorTail.size(), 16 * 1024);
        QVERIFY(end.errorTail.endsWith("aaaboom"));
    }

    void programDoesNotExist()
    {
        Lines lines;
        ExternalJob job;
        ExternalJobSpec spec;
        spec.program = QStringLiteral(FAKE_ENGINE "-missing");

        job.start(spec, lines.handler());
        QVERIFY(job.waitForEnd(10000));
        QVERIFY(!job.end().started);
        QVERIFY(!job.end().crashed);
        QVERIFY(!job.end().killed);
        QCOMPARE(job.end().exitCode, -1);
    }

    void crashes()
    {
        Lines lines;
        ExternalJob job;

        job.start(engine({"crash"}), lines.handler());
        QVERIFY(job.waitForEnd(10000));
        QVERIFY(job.end().started);
        QVERIFY(job.end().crashed);
        QVERIFY(!job.end().killed);
    }

    void silentIsKilled_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::newRow("writes nothing") << "silent";
        // no end of file of its stdout ends the wait
        QTest::newRow("closed its stdout") << "closeout";
    }

    void silentIsKilled()
    {
        QFETCH(QString, mode);
        Lines lines;
        ExternalJob job;
        ExternalJobSpec spec = engine({mode});
        spec.silenceTimeoutMs = 1500;

        const std::clock_t cpu = std::clock();
        job.start(spec, lines.handler());
        const qint64 pid = lines.pid();
        QVERIFY(pid > 0);
        QVERIFY(job.waitForEnd(10000));
#ifndef Q_OS_WIN    // there clock() is wall time
        // the job waits for its process, it does not spin
        QVERIFY(std::clock() - cpu < CLOCKS_PER_SEC / 2);
#else
        Q_UNUSED(cpu);
#endif

        QVERIFY(job.end().silent);
        QVERIFY(job.end().killed);
        QVERIFY(!job.end().crashed);
        QVERIFY(!processExists(pid));
    }

    void stopsWhenStdinCloses()
    {
        Lines lines;
        ExternalJob job;
        const ExternalJob::LineHandler collect = lines.handler();

        // the handler runs with no lock of the job held
        job.start(engine({"eof"}), [&](const QByteArray &line) {
            collect(line);
            if (line == "ready" && job.isRunning())
                job.requestStop();
        });
        QVERIFY(job.waitForEnd(10000));

        QVERIFY(!job.end().killed);
        QCOMPARE(job.end().exitCode, 0);
        QCOMPARE(lines.all(), QByteArrayList({"ready", "bye"}));
    }

    void ignoredStopIsKilled()
    {
        QCOMPARE(ExternalJobSpec().stopGraceMs, 5000);
        QCOMPARE(ExternalJobSpec().silenceTimeoutMs, 10000);

        Lines lines;
        ExternalJob job;
        ExternalJobSpec spec = engine({"stubborn"});
        spec.stopGraceMs = 700;

        job.start(spec, lines.handler());
        const qint64 pid = lines.pid();
        QVERIFY(pid > 0);
        QVERIFY(!job.waitForEnd(100));

        QElapsedTimer timer;
        timer.start();
        job.requestStop();
        QVERIFY(job.waitForEnd(10000));
        QVERIFY2(timer.elapsed() >= 600, qPrintable(QString::number(timer.elapsed())));

        QVERIFY(job.end().killed);
        QVERIFY(!job.end().silent);
        QVERIFY(!job.end().crashed);
        QVERIFY(!processExists(pid));
    }

    void longLineIsKilled()
    {
        Lines lines;
        ExternalJob job;

        job.start(engine({"longline"}), lines.handler());
        const qint64 pid = lines.pid();
        QVERIFY(pid > 0);
        QVERIFY(job.waitForEnd(5000));

        QVERIFY(job.end().killed);
        QVERIFY(!job.end().silent);
        QCOMPARE(lines.all().size(), 1);
        QVERIFY(!processExists(pid));
    }

    void argumentsAreLiteral()
    {
        const QStringList arguments = {"; echo no", "$(echo no)", "a \"b\" %PATH%"};
        Lines lines;
        ExternalJob job;

        job.start(engine(QStringList("echo") + arguments), lines.handler());
        QVERIFY(job.waitForEnd(10000));
        QCOMPARE(lines.all(), QByteArrayList({"; echo no", "$(echo no)", "a \"b\" %PATH%"}));
    }

    // drone often runs as root, with raw sockets open
    void filesOfDroneAreNotInherited()
    {
#ifdef Q_OS_WIN
        QSKIP("Unix only");
#else
        const int fd = ::dup(0);
        QVERIFY(fd > 2);
        Lines lines;
        ExternalJob job;
        job.start(engine({"fd", QString::number(fd)}), lines.handler());
        const bool ended = job.waitForEnd(10000);
        ::close(fd);
        QVERIFY(ended);
        QCOMPARE(lines.all(), QByteArrayList({"closed"}));
#endif
    }

    void stopFromAnotherThread()
    {
        Lines lines;
        ExternalJob job;

        job.start(engine({"eof"}), lines.handler());
        QVERIFY(lines.count.tryAcquire(1, 10000));

        std::unique_ptr<QThread> other(QThread::create([&job] {
            job.requestStop();
            job.waitForEnd(10000);
        }));
        other->start();
        QVERIFY(job.waitForEnd(10000));
        QVERIFY(other->wait(10000));
        QCOMPARE(job.end().exitCode, 0);
        QCOMPARE(lines.all(), QByteArrayList({"ready", "bye"}));
    }

    void destructorKills()
    {
        Lines lines;
        auto job = std::make_unique<ExternalJob>();

        job->start(engine({"stubborn"}), lines.handler());
        const qint64 pid = lines.pid();
        QVERIFY(pid > 0);
        QVERIFY(processExists(pid));

        job.reset();
        QVERIFY(!processExists(pid));
    }

    void stopKillsProcessTree()
    {
        Lines lines;
        ExternalJob job;
        ExternalJobSpec spec = engine({"tree"});
        spec.stopGraceMs = 700;

        job.start(spec, lines.handler());
        qint64 parent = 0, child = 0;
        QVERIFY(lines.tree(&parent, &child));
        QVERIFY(processExists(child));

        job.requestStop();
        QVERIFY(job.waitForEnd(20000));
        QVERIFY(job.end().killed);
        QTRY_VERIFY_WITH_TIMEOUT(!processExists(parent), 20000);
        QTRY_VERIFY_WITH_TIMEOUT(!processExists(child), 20000);
    }

    void silenceKillsProcessTree()
    {
        Lines lines;
        ExternalJob job;
        ExternalJobSpec spec = engine({"tree"});
        spec.silenceTimeoutMs = 1500;

        job.start(spec, lines.handler());
        qint64 parent = 0, child = 0;
        QVERIFY(lines.tree(&parent, &child));
        QVERIFY(job.waitForEnd(20000));
        QVERIFY(job.end().silent);
        QTRY_VERIFY_WITH_TIMEOUT(!processExists(parent), 20000);
        QTRY_VERIFY_WITH_TIMEOUT(!processExists(child), 20000);
    }

    void destructorKillsProcessTree()
    {
        Lines lines;
        auto job = std::make_unique<ExternalJob>();

        job->start(engine({"tree"}), lines.handler());
        qint64 parent = 0, child = 0;
        QVERIFY(lines.tree(&parent, &child));
        QVERIFY(processExists(child));

        job.reset();
        QTRY_VERIFY_WITH_TIMEOUT(!processExists(parent), 20000);
        QTRY_VERIFY_WITH_TIMEOUT(!processExists(child), 20000);
    }

    void endKillsWhatItLeft()
    {
        Lines lines;
        ExternalJob job;

        job.start(engine({"leave"}), lines.handler());
        qint64 parent = 0, child = 0;
        QVERIFY(lines.tree(&parent, &child));
        QVERIFY(job.waitForEnd(20000));

        // it ended well: nothing of that says it was killed
        QVERIFY(!job.end().killed);
        QVERIFY(!job.end().crashed);
        QCOMPARE(job.end().exitCode, 0);
        QTRY_VERIFY_WITH_TIMEOUT(!processExists(child), 20000);
    }

    void droneDeathKillsTheEngine()
    {
        QProcess drone;
        drone.start(QStringLiteral(JOB_SUPERVISOR),
                    {"1", QStringLiteral(FAKE_ENGINE), "tree"});
        const qint64 parent = readLine(drone).mid(4).toLongLong();
        const qint64 child = readLine(drone).mid(6).toLongLong();
        QVERIFY(parent > 0 && child > 0);
        QVERIFY(processExists(parent) && processExists(child));

        drone.kill();
        QVERIFY(drone.waitForFinished(20000));
#ifndef Q_OS_WIN
        // there the death signal is not inherited: the child is left
        const auto cleanup = qScopeGuard([child] {
            ::kill(pid_t(child), SIGKILL);
        });
#endif
        QTRY_VERIFY_WITH_TIMEOUT(!processExists(parent), 20000);
#ifdef Q_OS_WIN
        QTRY_VERIFY_WITH_TIMEOUT(!processExists(child), 20000);
#endif
    }

    void droneDeathClosesStdin()
    {
        QTemporaryDir dir;
        const QString seen = dir.filePath("seen");
        QProcess drone;
        drone.start(QStringLiteral(JOB_SUPERVISOR),
                    {"0", QStringLiteral(FAKE_ENGINE), "orphan", seen});
        const qint64 pid = readLine(drone).mid(4).toLongLong();
        QVERIFY(pid > 0);
        QVERIFY(!QFile::exists(seen));

        drone.kill();
        QVERIFY(drone.waitForFinished(20000));
        // it lived to see its stdin closed, then ended by itself
        QTRY_VERIFY_WITH_TIMEOUT(QFile(seen).size() == 3, 20000);
        QTRY_VERIFY_WITH_TIMEOUT(!processExists(pid), 20000);
    }

    void recordLivesAsLongAsTheProcess()
    {
        QTemporaryDir dir;
        const QString folder = dir.filePath("jobs");
        JobStore store(folder);
        QVERIFY(!QFile::exists(folder));

        // no process, no record
        ExternalJob missing;
        ExternalJobSpec spec = recorded({}, store);
        spec.program = dir.filePath("nothing");
        missing.start(spec, [](const QByteArray &) {});
        QVERIFY(missing.waitForEnd(20000));
        QVERIFY(!QFile::exists(folder));

        // ends by itself
        Lines lines;
        ExternalJob job;
        const QDateTime before = QDateTime::currentDateTimeUtc().addSecs(-1);
        job.start(recorded({"eof"}, store), lines.handler());
        QVERIFY(lines.count.tryAcquire(1, 20000));
        QCOMPARE(records(folder).size(), 1);
        const QJsonObject json = record(folder);
        QCOMPARE(json.value("port").toString(), "trex:0");
        QCOMPARE(json.value("program").toString(), QString(FAKE_ENGINE));
        QVERIFY(json.value("pid").toInteger() > 0);
        const QDateTime at = QDateTime::fromString(
            json.value("started_at").toString(), Qt::ISODate);
        QVERIFY(json.value("started_at").toString().endsWith('Z'));
        QVERIFY(at >= before && at <= QDateTime::currentDateTimeUtc());
        job.requestStop();
        QVERIFY(job.waitForEnd(20000));
        QCOMPARE(records(folder), QStringList());

        // fails
        std::atomic<int> added{0};
        ExternalJob failing;
        spec = recorded({"fail"}, store);
        spec.onStarted = [add = spec.onStarted, &added](qint64 pid) {
            auto made = add(pid);
            added += made ? 1 : 0;
            return made;
        };
        failing.start(spec, [](const QByteArray &) {});
        QVERIFY(failing.waitForEnd(20000));
        QCOMPARE(added.load(), 1);
        QCOMPARE(records(folder), QStringList());

        // is killed
        Lines ticks;
        ExternalJob stubborn;
        spec = recorded({"stubborn"}, store);
        spec.stopGraceMs = 700;
        stubborn.start(spec, ticks.handler());
        const qint64 pid = ticks.pid();
        QVERIFY(pid > 0);
        QCOMPARE(record(folder).value("pid").toInteger(), pid);
        stubborn.requestStop();
        QVERIFY(stubborn.waitForEnd(20000));
        QCOMPARE(records(folder), QStringList());
    }

    void recordsOfADeadDroneAreReported()
    {
        QTemporaryDir dir;
        const QString folder = dir.filePath("jobs");
        const QDateTime before = QDateTime::currentDateTimeUtc().addSecs(-1);
        QProcess drone;
        drone.start(QStringLiteral(JOB_SUPERVISOR),
                    {"--jobs", folder, "1", QStringLiteral(FAKE_ENGINE), "eof"});
        QCOMPARE(readLine(drone), "ready");
        drone.kill();
        QVERIFY(drone.waitForFinished(20000));

        JobStore next(folder);
        const QList<InterruptedJob> jobs = next.takeInterrupted();
        QCOMPARE(jobs.size(), 1);
        QCOMPARE(jobs.at(0).port, "supervised:0");
        QCOMPARE(jobs.at(0).program, QString(FAKE_ENGINE));
        QVERIFY(jobs.at(0).startedAt >= before);
        // once, and nothing is left
        QCOMPARE(next.takeInterrupted().size(), 0);
        QCOMPARE(droneFolders(folder), QStringList());
    }

    void recordsOfALiveDroneAreKept()
    {
        QTemporaryDir dir;
        const QString folder = dir.filePath("jobs");
        QProcess drone;
        drone.start(QStringLiteral(JOB_SUPERVISOR),
                    {"--jobs", folder, "1", QStringLiteral(FAKE_ENGINE), "eof"});
        QCOMPARE(readLine(drone), "ready");

        // another one of this process, with a record of its own
        auto first = std::make_unique<JobStore>(folder);
        auto made = first->add("moongen:1", "moongen", 1);
        QVERIFY(made);

        JobStore second(folder);
        QCOMPARE(second.takeInterrupted().size(), 0);
        QCOMPARE(records(folder).size(), 2);
        QCOMPARE(droneFolders(folder).size(), 2);

        // one that ends well leaves nothing
        made.reset();
        first.reset();
        QCOMPARE(droneFolders(folder).size(), 1);

        drone.kill();
        QVERIFY(drone.waitForFinished(20000));
        QCOMPARE(second.takeInterrupted().size(), 1);
    }

    void damagedRecords_data()
    {
        QTest::addColumn<QByteArray>("data");
        const QByteArray good = R"("port":"trex:0","program":"python3",)"
                                R"("pid":1,"started_at":"2026-12-23T22:40:00Z")";
        QTest::newRow("empty") << QByteArray();
        QTest::newRow("cut") << QByteArray("{\"port\":");
        QTest::newRow("not an object") << QByteArray("[1]");
        QTest::newRow("no members") << QByteArray("{}");
        QTest::newRow("port") << QByteArray("{" + good + R"(,"port":1})");
        QTest::newRow("program")
            << QByteArray("{" + good + R"(,"program":null})");
        QTest::newRow("date")
            << QByteArray("{" + good + R"(,"started_at":"yesterday"})");
        QTest::newRow("huge")
            << QByteArray("{" + good + "}" + QByteArray(5000, ' '));
    }

    void damagedRecords()
    {
        QFETCH(QByteArray, data);
        QTemporaryDir dir;
        const QString folder = dir.filePath("jobs");
        QVERIFY(writeFile(folder + kDeadDrone + "1.json", data));

        JobStore store(folder);
        const QList<InterruptedJob> jobs = store.takeInterrupted();
        QCOMPARE(jobs.size(), 1);
        QVERIFY(jobs.at(0).port.isEmpty());
        QVERIFY(jobs.at(0).program.isEmpty());
        QVERIFY(!jobs.at(0).startedAt.isValid());
        QCOMPARE(droneFolders(folder), QStringList());
    }

    void recordsAreReadUpToAThousand()
    {
        QTemporaryDir dir;
        const QString folder = dir.filePath("jobs");
        for (int i = 1; i <= 1001; i++)
            QVERIFY(writeFile(folder + kDeadDrone + QString::number(i)
                              + ".json", "{}"));

        JobStore store(folder);
        QCOMPARE(store.takeInterrupted().size(), 1000);
        QCOMPARE(store.takeInterrupted().size(), 1);
        QCOMPARE(droneFolders(folder), QStringList());
    }

    // only files of a JobStore are deleted
    void filesOfOthersAreKept()
    {
        QTemporaryDir dir;
        const QString folder = dir.filePath("jobs");
        const QStringList others{
            kDeadDrone + "notes.txt", kDeadDrone + "scenario.json",
            kDeadDrone + "01.json", kDeadDrone + "-1.json",
            kDeadDrone + "more/2.json",
            // folders that no drone made
            "/campaign/scenario.json", "/campaign/1.json",
            "/{01234567-89ab-cdef-0123-456789abcdef}/1.json",
            "/00000000-0000-0000-0000-000000000000/1.json",
            "/campaign2/lock", "/3.json"};
        for (const QString &path : others)
            QVERIFY(writeFile(folder + path, "{}"));
        QVERIFY(writeFile(folder + kDeadDrone + "1.json", "{}"));

        JobStore store(folder);
        QCOMPARE(store.takeInterrupted().size(), 1);
        for (const QString &path : others)
            QVERIFY2(QFile::exists(folder + path), qPrintable(path));
        QVERIFY(!QFile::exists(folder + kDeadDrone + "1.json"));
        QVERIFY(!QFile::exists(folder + kDeadDrone + "lock"));
        QVERIFY(!QFile::exists(folder + "/campaign/lock"));
        QCOMPARE(QFile(folder + "/campaign2/lock").size(), 2);
    }

    void unwritableFolderDoesNotStopTheJob()
    {
        QTemporaryDir dir;
        const QString folder = dir.filePath("jobs");
        QVERIFY(writeFile(folder, "a file, not a folder"));
        JobStore store(folder);

        Lines lines;
        ExternalJob job;
        job.start(recorded({"ok"}, store), lines.handler());
        QVERIFY(job.waitForEnd(20000));
        QCOMPARE(job.end().exitCode, 0);
        QCOMPARE(lines.all(), QByteArrayList({"one", "two", "last"}));
        QCOMPARE(store.takeInterrupted().size(), 0);

        // said on stderr, also when the messages of Qt are discarded, as in a
        // Release drone without -d
        QProcess drone;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert("QT_LOGGING_RULES", "default.warning=false");
        drone.setProcessEnvironment(env);
        drone.start(QStringLiteral(JOB_SUPERVISOR),
                    {"--jobs", folder, "0", QStringLiteral(FAKE_ENGINE), "ok"});
        QVERIFY(drone.waitForFinished(20000));
        const QByteArray said = drone.readAllStandardError();
        QVERIFY2(said.contains("jobs: cannot write in "), said.constData());
    }
};

QTEST_GUILESS_MAIN(TestExternalJob)
#include "tst_externaljob.moc"
