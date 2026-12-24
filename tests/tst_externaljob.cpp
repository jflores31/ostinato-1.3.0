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

#include <QElapsedTimer>
#include <QMutex>
#include <QSemaphore>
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
};

QTEST_GUILESS_MAIN(TestExternalJob)
#include "tst_externaljob.moc"
