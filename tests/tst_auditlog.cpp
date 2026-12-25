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

#include "auditlog.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>

#include <cstdio>
#include <limits>
#include <memory>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif
#ifdef Q_OS_LINUX
#include <csignal>
#include <sys/resource.h>
#endif

namespace {

constexpr qint64 kNoRotation = 1024 * 1024;

QString logFile(const QString &folder, int number = 1)
{
    return folder + QStringLiteral("/audit-%1.jsonl")
        .arg(number, 6, 10, QLatin1Char('0'));
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool writeFile(const QString &path, const QByteArray &data)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

// The lines of a file, without their '\n'
QByteArrayList lines(const QString &path)
{
    QByteArrayList list = readFile(path).split('\n');
    if (!list.isEmpty() && list.last().isEmpty())
        list.removeLast();
    return list;
}

QJsonObject entry(const QString &path, int line)
{
    return QJsonDocument::fromJson(lines(path).value(line)).object();
}

// A log of 'count' entries, closed; false if one was not written
bool makeLog(const QString &folder, int count, qint64 maxFileSize = kNoRotation,
             int firstPort = 0)
{
    AuditLog log(maxFileSize, 0);
    QString error;
    if (!log.open(folder, &error))
        return false;
    for (int i = 0; i < count; i++)
        if (!log.append("stop", {{"port", firstPort + i}}))
            return false;
    return true;
}

} // namespace

class TestAuditLog : public QObject
{
    Q_OBJECT

private slots:
    void entryHasItsFields()
    {
        QTemporaryDir dir;
        const QString folder = dir.filePath("new/audit");
        QVERIFY(makeLog(folder, 2));
        const QJsonObject first = entry(logFile(folder), 0);
        QCOMPARE(first.value("seq"), QJsonValue(1));
        QCOMPARE(first.value("event").toString(), "stop");
        QCOMPARE(first.value("port"), QJsonValue(0));
        QCOMPARE(first.value("prev").toString(), QString(64, '0'));
        QVERIFY(first.value("time").toString().endsWith('Z'));
        QCOMPARE(first.value("time").toString().size(), 24); // milliseconds
        const QJsonObject second = entry(logFile(folder), 1);
        QCOMPARE(second.value("seq"), QJsonValue(2));
        QCOMPARE(second.value("prev").toString().toLatin1(),
                 QCryptographicHash::hash(lines(logFile(folder)).at(0),
                     QCryptographicHash::Sha256).toHex());
    }

    void chainDetects_data()
    {
        QTest::addColumn<QString>("damage");
        QTest::addColumn<QString>("badFile");
        QTest::addColumn<qint64>("badLine");
        const QString first = "audit-000001.jsonl";
        QTest::newRow("byte changed") << "change" << first << qint64(3);
        QTest::newRow("line removed in the middle")
            << "remove 2" << first << qint64(3);
        QTest::newRow("first line removed") << "remove 0" << first << qint64(1);
        QTest::newRow("line repeated") << "repeat" << first << qint64(3);
        QTest::newRow("two lines swapped") << "swap" << first << qint64(2);
        QTest::newRow("not JSON") << "garbage" << first << qint64(2);
        QTest::newRow("line without end") << "endless" << first << qint64(6);
        QTest::newRow("middle file missing")
            << "file" << "audit-000004.jsonl" << qint64(1);
    }

    void chainDetects()
    {
        QFETCH(QString, damage);
        QFETCH(QString, badFile);
        QFETCH(qint64, badLine);
        QTemporaryDir dir;
        const bool perFile = damage == "file";  // one entry in each
        QVERIFY(makeLog(dir.path(), 5, perFile ? 1 : kNoRotation));
        QVERIFY(AuditLog::verify(dir.path()).ok);

        if (perFile) {
            QVERIFY(QFile::remove(logFile(dir.path(), 3)));
        } else {
            QByteArrayList list = lines(logFile(dir.path()));
            if (damage == "change")
                list[1].replace("\"port\":1", "\"port\":7");
            else if (damage.startsWith("remove"))
                list.removeAt(damage.last(1).toInt());
            else if (damage == "repeat")
                list.insert(1, list.at(1));
            else if (damage == "swap")
                list.swapItemsAt(1, 2);
            else if (damage == "garbage")
                list[1] = "not json";
            else
                list.append(QByteArray(100 * 1024, 'x'));
            QVERIFY(writeFile(logFile(dir.path()), list.join('\n') + '\n'));
        }

        const AuditLog::Check check = AuditLog::verify(dir.path());
        QVERIFY(!check.ok);
        QCOMPARE(check.badFile, badFile);
        QCOMPARE(check.badLine, badLine);
        QVERIFY(!check.problem.isEmpty());
    }

    void chainSpansFiles()
    {
        QTemporaryDir dir;
        QVERIFY(makeLog(dir.path(), 10, 300));
        const QByteArray middle = QCryptographicHash::hash(
            lines(logFile(dir.path(), 2)).at(0),
            QCryptographicHash::Sha256).toHex();
        const AuditLog::Check check = AuditLog::verify(dir.path(), middle);
        QVERIFY2(check.ok, qPrintable(check.problem));
        QVERIFY(check.files > 2);
        QCOMPARE(check.entries, 10);
        QVERIFY(check.contains);
        QCOMPARE(check.lastHash, QCryptographicHash::hash(
            lines(logFile(dir.path(), check.files)).last(),
            QCryptographicHash::Sha256).toHex());
    }

    void chainGoesOnAfterReopening()
    {
        QTemporaryDir dir;
        QVERIFY(makeLog(dir.path(), 3));
        QVERIFY(makeLog(dir.path(), 2));
        const AuditLog::Check check = AuditLog::verify(dir.path());
        QVERIFY2(check.ok, qPrintable(check.problem));
        QCOMPARE(check.entries, 5);
        QCOMPARE(check.files, 1);
    }

    // A crash between making the next file and writing in it, or while
    void emptyLastFileIsAccepted_data()
    {
        QTest::addColumn<QByteArray>("half");
        QTest::newRow("empty") << QByteArray();
        QTest::newRow("half a line") << QByteArray("{\"seq");
    }

    void emptyLastFileIsAccepted()
    {
        QFETCH(QByteArray, half);
        QTemporaryDir dir;
        QVERIFY(makeLog(dir.path(), 2));
        QVERIFY(writeFile(logFile(dir.path(), 2), half));
        AuditLog::Check check = AuditLog::verify(dir.path());
        QVERIFY2(check.ok, qPrintable(check.problem));
        QCOMPARE(check.files, 2);

        QVERIFY(makeLog(dir.path(), 1));
        check = AuditLog::verify(dir.path());
        QVERIFY2(check.ok, qPrintable(check.problem));
        QCOMPARE(check.entries, 3);
        QCOMPARE(lines(logFile(dir.path(), 2)).size(), 1);
    }

    void emptyLogIsNotOk()
    {
        QTemporaryDir dir;
        for (const QString &folder : {dir.path(), dir.filePath("none")}) {
            const AuditLog::Check check = AuditLog::verify(folder);
            QVERIFY(!check.ok);
            QVERIFY(check.badFile.isEmpty());
            QVERIFY(!check.problem.isEmpty());
        }
        QVERIFY(writeFile(logFile(dir.path()), {}));
        QVERIFY(!AuditLog::verify(dir.path()).ok);  // somebody emptied it
    }

    void rewrittenChainLosesTheSavedHash()
    {
        QTemporaryDir dir;
        QVERIFY(makeLog(dir.path(), 3));
        const QByteArray saved = AuditLog::verify(dir.path()).lastHash;
        QVERIFY(AuditLog::verify(dir.path(), saved).contains);

        const QByteArrayList list = lines(logFile(dir.path()));
        QVERIFY(writeFile(logFile(dir.path()),
                          list.mid(0, 2).join('\n') + '\n')); // the end cut
        AuditLog::Check check = AuditLog::verify(dir.path(), saved);
        QVERIFY(check.ok);
        QVERIFY(!check.contains);

        // Made again with something changed: the same entries in the same
        // tick of the clock are the same chain
        QVERIFY(QFile::remove(logFile(dir.path())));
        QVERIFY(makeLog(dir.path(), 3, kNoRotation, 1));
        check = AuditLog::verify(dir.path(), saved);
        QVERIFY(check.ok);
        QVERIFY(!check.contains);
    }

    void cutTailIsKnown()
    {
        QTemporaryDir dir;
        QVERIFY(makeLog(dir.path(), 3));
        const QByteArray whole = readFile(logFile(dir.path()));
        const qsizetype last = whole.lastIndexOf('\n', whole.size() - 2) + 1;
        QByteArrayList tails;
        for (qsizetype size = last + 1; size < whole.size(); size++)
            tails << whole.mid(last, size - last);
        tails << QByteArray(4096, '\0');

        for (const QByteArray &tail : std::as_const(tails)) {
            QVERIFY(writeFile(logFile(dir.path()), whole.first(last) + tail));
            AuditLog::Check check = AuditLog::verify(dir.path());
            QVERIFY2(check.ok, qPrintable(check.problem));
            QCOMPARE(check.entries, 2);
            QCOMPARE(check.cutBytes, tail.size());

            QVERIFY(makeLog(dir.path(), 2));
            check = AuditLog::verify(dir.path());
            QVERIFY2(check.ok, qPrintable(check.problem));
            QCOMPARE(check.entries, 4);
            QCOMPARE(check.cutBytes, 0);
            // said once
            QCOMPARE(entry(logFile(dir.path()), 2).value("cut_bytes"),
                     QJsonValue(tail.size()));
            QVERIFY(!entry(logFile(dir.path()), 3).contains("cut_bytes"));
        }
    }

    void halfLineBeforeTheLastFileIsBroken()
    {
        QTemporaryDir dir;
        QVERIFY(makeLog(dir.path(), 3, 1));
        QFile file(logFile(dir.path(), 2));
        QVERIFY(file.resize(file.size() - 1));
        const AuditLog::Check check = AuditLog::verify(dir.path());
        QVERIFY(!check.ok);
        QCOMPARE(check.badFile, "audit-000002.jsonl");
        QCOMPARE(check.badLine, 1);
    }

    void lastLineNotUnderstoodStopsTheStart_data()
    {
        QTest::addColumn<QByteArray>("end");
        QTest::newRow("not JSON") << QByteArray("garbage\n");
        QTest::newRow("no seq") << QByteArray("{}\n");
        QTest::newRow("empty line") << QByteArray("\n");
        QTest::newRow("too long")
            << (QByteArray(70 * 1024, 'x') + '\n');
        QTest::newRow("tail too long") << QByteArray(70 * 1024, 'x');
    }

    void lastLineNotUnderstoodStopsTheStart()
    {
        QFETCH(QByteArray, end);
        QTemporaryDir dir;
        QVERIFY(makeLog(dir.path(), 2));
        const QByteArray damaged = readFile(logFile(dir.path())) + end;
        QVERIFY(writeFile(logFile(dir.path()), damaged));
        AuditLog log;
        QString error;
        QVERIFY(!log.open(dir.path(), &error));
        QVERIFY2(error.contains("audit verify"), qPrintable(error));
        QCOMPARE(readFile(logFile(dir.path())), damaged);   // nothing cut
    }

    void folderThatCannotBeMade()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("file");
        QVERIFY(writeFile(file, "x"));
        AuditLog log;
        QString error;
        QVERIFY(!log.open(file, &error));
        QVERIFY(!error.isEmpty());
        error.clear();
        QVERIFY(!log.append("stop", {}, &error));
        QVERIFY(!error.isEmpty());
    }

    void controlCharactersEscaped()
    {
        QTemporaryDir dir;
        const QString nasty = "a\nb\r\n\"}{\x01";
        const QString text = QString(299, 'x') + QString::fromUtf8("😀tail");
        AuditLog log(kNoRotation, 0);
        QString error;
        QVERIFY(log.open(dir.path(), &error));
        QVERIFY(log.append("stop", {{"owner", nasty}, {"long", text},
            {"list", QJsonArray{QString(400, 'y'), 3}},
            {"object", QJsonObject{{"inside", QString(400, 'z')}}},
            {"seq", 99}, {"prev", "forged"}}));
        QCOMPARE(readFile(logFile(dir.path())).count('\n'), 1);
        const QJsonObject written = entry(logFile(dir.path()), 0);
        QCOMPARE(written.value("owner").toString(), nasty);
        QCOMPARE(written.value("long").toString(), QString(299, 'x'));
        QCOMPARE(written.value("list").toArray(),
                 (QJsonArray{QString(300, 'y'), 3}));
        QCOMPARE(written.value("object").toObject().value("inside").toString(),
                 QString(300, 'z'));
        QCOMPARE(written.value("seq"), QJsonValue(1));
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    void entryOver64KiBIsNotWritten()
    {
        QTemporaryDir dir;
        AuditLog log(kNoRotation, 0);
        QString error;
        QVERIFY(log.open(dir.path(), &error));
        QJsonArray list;
        for (int i = 0; i < 300; i++)
            list.append(QString(300, 'a'));
        QVERIFY(!log.append("stop", {{"ports", list}}, &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(QFile(logFile(dir.path())).size(), 0);
        QVERIFY(log.append("stop", {}));
        QCOMPARE(entry(logFile(dir.path()), 0).value("lost"), QJsonValue(1));
    }

    // The next file cannot be made: a folder has its name
    void failedWriteLeavesNoHalfLine()
    {
        QTemporaryDir dir;
        AuditLog log(1, 0);
        QString error;
        QVERIFY(log.open(dir.path(), &error));
        QVERIFY(log.append("stop", {}));
        const QByteArray before = readFile(logFile(dir.path()));
        QVERIFY(QDir().mkdir(logFile(dir.path(), 2)));
        QVERIFY(!log.append("stop", {}, &error));
        QVERIFY(!error.isEmpty());
        QVERIFY2(!error.contains(dir.path())
                 && !error.contains(QDir::toNativeSeparators(dir.path())),
                 qPrintable(error));
        QCOMPARE(readFile(logFile(dir.path())), before);
        QVERIFY(QDir().rmdir(logFile(dir.path(), 2)));
        QVERIFY(log.append("stop", {}));
        const AuditLog::Check check = AuditLog::verify(dir.path());
        QVERIFY2(check.ok, qPrintable(check.problem));
        QCOMPARE(check.entries, 2);
    }

    void halfWrittenLineIsRemoved()
    {
#ifdef Q_OS_LINUX
        QTemporaryDir dir;
        AuditLog log(kNoRotation, 0);
        QString error;
        QVERIFY(log.open(dir.path(), &error));
        QVERIFY(log.append("stop", {}));
        const QByteArray before = readFile(logFile(dir.path()));

        // the system writes part of the line and refuses the rest
        const auto handler = std::signal(SIGXFSZ, SIG_IGN);
        rlimit old;
        QCOMPARE(getrlimit(RLIMIT_FSIZE, &old), 0);
        const rlimit low{rlim_t(before.size() + 10), old.rlim_max};
        QCOMPARE(setrlimit(RLIMIT_FSIZE, &low), 0);
        const bool written = log.append("stop", {}, &error);
        setrlimit(RLIMIT_FSIZE, &old);
        std::signal(SIGXFSZ, handler);

        QVERIFY(!written);
        QCOMPARE(readFile(logFile(dir.path())), before);
        QVERIFY(log.append("stop", {}));
        QVERIFY(AuditLog::verify(dir.path()).ok);
#else
        QSKIP("needs a limit of the size of a file (Linux)");
#endif
    }

    void touchedFileIsNotWritten_data()
    {
        QTest::addColumn<QString>("touch");
        for (const char *touch : {"deleted", "moved", "shorter", "longer"})
            QTest::newRow(touch) << touch;
    }

    void touchedFileIsNotWritten()
    {
        QFETCH(QString, touch);
        QTemporaryDir dir;
        AuditLog log(kNoRotation, 0);
        QString error;
        QVERIFY(log.open(dir.path(), &error));
        QVERIFY(log.append("stop", {}));
        const QString path = logFile(dir.path());
        const QByteArray left = readFile(path);
        if (touch == "deleted")
            QVERIFY(QFile::remove(path));
        else if (touch == "moved")
            QVERIFY(QFile::rename(path, dir.filePath("away")));
        else if (touch == "shorter")
            QVERIFY(writeFile(path, left.chopped(1)));
        else
            QVERIFY(writeFile(path, left + "x"));
        const bool gone = !QFile::exists(path);
        const QByteArray touched = readFile(path);

        QVERIFY(!log.append("start", {}, &error));
        QVERIFY(!error.isEmpty());
        QVERIFY2(!error.contains(dir.path()), qPrintable(error));
        QCOMPARE(!QFile::exists(path), gone);
        QCOMPARE(readFile(path), touched);

        QVERIFY(writeFile(path, left));     // put back
        QVERIFY(log.append("start", {}));
        QCOMPARE(entry(path, 1).value("lost"), QJsonValue(1));
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    void busyFileIsRetried()
    {
#ifdef Q_OS_WIN
        QTemporaryDir dir;
        AuditLog log(kNoRotation, 0);
        QString error;
        QVERIFY(log.open(dir.path(), &error));
        const QString path = QDir::toNativeSeparators(logFile(dir.path()));
        const auto take = [&path] {   // as a program that does not share writes
            return CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()),
                               GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, 0, nullptr);
        };
        HANDLE other = take();
        QVERIFY(other != INVALID_HANDLE_VALUE);
        const std::unique_ptr<QThread> release(QThread::create([other] {
            QThread::msleep(60);
            CloseHandle(other);
        }));
        release->start();
        const bool written = log.append("stop", {});
        release->wait();
        QVERIFY(written);

        other = take();
        QVERIFY(other != INVALID_HANDLE_VALUE);
        QElapsedTimer clock;
        clock.start();
        QVERIFY(!log.append("stop", {}));
        QVERIFY(clock.restart() >= 250);    // it waited for it
        QVERIFY(!log.append("stop", {}));
        QVERIFY(clock.elapsed() < 200);     // only the first time
        CloseHandle(other);
        QVERIFY(log.append("stop", {}));
        QCOMPARE(entry(logFile(dir.path()), 1).value("lost"), QJsonValue(2));
        QVERIFY(AuditLog::verify(dir.path()).ok);
#else
        QSKIP("another program takes a file only on Windows");
#endif
    }

    void littleSpaceRefusesStartNotStop()
    {
        QTemporaryDir dir;
        AuditLog log(kNoRotation, std::numeric_limits<qint64>::max());
        QString error;
        QVERIFY(log.open(dir.path(), &error));
        QVERIFY(log.append("opened", {}));
        QVERIFY(!log.append("start", {}, &error));
        QVERIFY2(error.contains("free"), qPrintable(error));
        log.appendLimited("auth_failed", {});
        QVERIFY(log.append("stop", {}));
        QVERIFY(log.append("closed", {}));
        const QByteArrayList list = lines(logFile(dir.path()));
        QCOMPARE(list.size(), 3);
        QCOMPARE(entry(logFile(dir.path()), 1).value("event").toString(),
                 "stop");
        QCOMPARE(entry(logFile(dir.path()), 1).value("lost"), QJsonValue(2));
    }

    void lostEntriesAreCounted()
    {
        QTemporaryDir dir;
        AuditLog log(1, 0);
        QString error;
        QVERIFY(log.open(dir.path(), &error));
        QVERIFY(log.append("stop", {}));
        QVERIFY(QDir().mkdir(logFile(dir.path(), 2)));
        for (int i = 0; i < 3; i++)
            QVERIFY(!log.append("stop", {}));
        log.appendLimited("refused", {});
        QVERIFY(QDir().rmdir(logFile(dir.path(), 2)));
        QVERIFY(log.append("stop", {}));
        QVERIFY(log.append("stop", {}));
        QCOMPARE(entry(logFile(dir.path(), 2), 0).value("lost"), QJsonValue(4));
        QVERIFY(!entry(logFile(dir.path(), 3), 0).contains("lost"));
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    void limitedEventsAreCounted()
    {
        QTemporaryDir dir;
        qint64 now = 1000;
        AuditLog log(kNoRotation, 0, [&now] { return now; });
        QString error;
        QVERIFY(log.open(dir.path(), &error));
        const auto written = [&dir] { return lines(logFile(dir.path())); };

        for (int i = 0; i < 70; i++)
            log.appendLimited("auth_failed", {{"client", "a"}});
        QCOMPARE(written().size(), 60);
        log.appendLimited("lease", {});     // each event has its own
        QCOMPARE(written().size(), 61);
        now += 59999;
        log.everySecond();
        log.appendLimited("auth_failed", {});
        QCOMPARE(written().size(), 61);
        now += 1;
        log.everySecond();
        log.everySecond();
        QCOMPARE(written().size(), 62);
        QJsonObject summary = entry(logFile(dir.path()), 61);
        QCOMPARE(summary.value("event").toString(), "auth_failed");
        QCOMPARE(summary.value("skipped"), QJsonValue(11));

        // without everySecond(), the next one tells it first
        for (int i = 0; i < 61; i++)
            log.appendLimited("auth_failed", {});
        QCOMPARE(written().size(), 122);
        now += 60000;
        log.appendLimited("auth_failed", {});
        QCOMPARE(written().size(), 124);
        QCOMPARE(entry(logFile(dir.path()), 122).value("skipped"),
                 QJsonValue(1));

        // and drone does not end with a count untold
        for (int i = 0; i < 62; i++)
            log.appendLimited("auth_failed", {});
        QVERIFY(log.append("closed", {}));
        QCOMPARE(entry(logFile(dir.path()), written().size() - 2)
                     .value("skipped"), QJsonValue(3));
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    void oneClientDoesNotSpendTheLimitOfAnother()
    {
        QTemporaryDir dir;
        AuditLog log(kNoRotation, 0, [] { return qint64(1000); });
        QString error;
        QVERIFY(log.open(dir.path(), &error));

        for (int i = 0; i < 70; i++)
            log.appendLimited("refused", {{"client", "a"}}, "a");
        log.appendLimited("refused", {{"client", "b"}}, "b");

        QCOMPARE(lines(logFile(dir.path())).size(), 61);
        QCOMPARE(entry(logFile(dir.path()), 60).value("client").toString(),
                 "b");
    }

    void ownReadsDoNotHideTheReadOfALeasedPort()
    {
        QTemporaryDir dir;
        AuditLog log(kNoRotation, 0, [] { return qint64(1000); });
        QString error;
        QVERIFY(log.open(dir.path(), &error));

        for (int i = 0; i < 70; i++)
            log.appendLimited("capture_read", {{"port", 0}}, "a");
        log.appendLimited("capture_read", {{"port", 1}, {"owner", "ana"}}, "a");

        QCOMPARE(lines(logFile(dir.path())).size(), 61);
        QCOMPARE(entry(logFile(dir.path()), 60).value("owner").toString(),
                 "ana");

        // Nor do those of a port that the same client leased with another
        // connection, under any name
        for (int i = 0; i < 70; i++)
            log.appendLimited("capture_read", {{"port", 2}, {"owner", "ana"}},
                              "a");
        log.appendLimited("capture_read", {{"port", 3}, {"owner", "ana"}}, "a");
        QCOMPARE(lines(logFile(dir.path())).size(), 122);
        QCOMPARE(entry(logFile(dir.path()), 121).value("port").toInt(), 3);
    }

    // 32 counts of addresses and one for the rest, of each event
    void manyAddressesStayUnderTheTotal()
    {
        QTemporaryDir dir;
        qint64 now = 1000;
        AuditLog log(kNoRotation, 0, [&now] { return now; });
        QString error;
        QVERIFY(log.open(dir.path(), &error));

        for (int address = 0; address < 100; address++)
            for (int i = 0; i < 70; i++)
                log.appendLimited("refused", {},
                                  QStringLiteral("a%1").arg(address));
        QCOMPARE(AuditLog::verify(dir.path()).entries, 33 * 60);

        now += 60000;
        log.everySecond();
        qint64 skipped = 0;
        const QByteArrayList all = lines(logFile(dir.path()));
        for (qsizetype i = 33 * 60; i < all.size(); i++)
            skipped += entry(logFile(dir.path()), int(i))
                           .value("skipped").toInteger();
        QCOMPARE(all.size(), 33 * 60 + 33);
        QCOMPARE(skipped, 100 * 70 - 33 * 60);

        // The counts that are over leave room: a new address has its own
        for (int i = 0; i < 61; i++)
            log.appendLimited("refused", {}, "new");
        now += 60000;
        log.everySecond();
        QCOMPARE(entry(logFile(dir.path()), 33 * 60 + 33 + 60)
                     .value("client").toString(), "new");
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    void skippedSaysWho()
    {
        QTemporaryDir dir;
        qint64 now = 1000;
        AuditLog log(kNoRotation, 0, [&now] { return now; });
        QString error;
        QVERIFY(log.open(dir.path(), &error));
        for (int i = 0; i < 61; i++) {
            log.appendLimited("refused", {}, "a");
            log.appendLimited("refused", {});
        }
        now += 60000;
        log.everySecond();

        QCOMPARE(lines(logFile(dir.path())).size(), 122);
        // the shared count goes first: its address is empty
        const QJsonObject shared = entry(logFile(dir.path()), 120);
        QCOMPARE(shared.value("skipped"), QJsonValue(1));
        QVERIFY(!shared.contains("client"));
        const QJsonObject own = entry(logFile(dir.path()), 121);
        QCOMPARE(own.value("skipped"), QJsonValue(1));
        QCOMPARE(own.value("client").toString(), "a");
    }

    void untoldSkippedIsKept()
    {
        QTemporaryDir dir;
        qint64 now = 1000;
        AuditLog log(kNoRotation, 0, [&now] { return now; });
        QString error;
        QVERIFY(log.open(dir.path(), &error));
        for (int i = 0; i < 61; i++)
            log.appendLimited("refused", {}, "a");
        for (int i = 0; i < 61; i++)
            log.appendLimited("refused", {}, "b");

        const QByteArray saved = readFile(logFile(dir.path()));
        QVERIFY(QFile::remove(logFile(dir.path())));
        now += 60000;
        log.everySecond();
        log.appendLimited("refused", {}, "a");     // one more left out
        QVERIFY(writeFile(logFile(dir.path()), saved));
        log.everySecond();

        QCOMPARE(lines(logFile(dir.path())).size(), 122);
        const QJsonObject a = entry(logFile(dir.path()), 120);
        QCOMPARE(a.value("client").toString(), "a");
        QCOMPARE(a.value("skipped"), QJsonValue(2));
        QVERIFY(!a.contains("lost"));
        const QJsonObject b = entry(logFile(dir.path()), 121);
        QCOMPARE(b.value("client").toString(), "b");
        QCOMPARE(b.value("skipped"), QJsonValue(1));
    }

    void secondDroneIsRefused()
    {
        QTemporaryDir dir;
        QProcess drone;
        drone.start(QCoreApplication::applicationFilePath(),
                    {"--hold", dir.path()});
        QVERIFY(drone.waitForReadyRead(20000));
        QCOMPARE(drone.readLine().trimmed(), "ready");

        AuditLog log;
        QString error;
        QVERIFY(!log.open(dir.path(), &error));
        QVERIFY2(error.contains("audit.lock"), qPrintable(error));

        drone.kill();       // the lock of a dead drone is taken over
        QVERIFY(drone.waitForFinished(20000));
        QVERIFY2(log.open(dir.path(), &error), qPrintable(error));
    }

    void damagedLockNamesTheFile()
    {
        QTemporaryDir dir;
        QVERIFY(writeFile(dir.filePath("audit.lock"), {}));
        AuditLog log;
        QString error;
        QVERIFY(!log.open(dir.path(), &error));
        QVERIFY2(error.contains("audit.lock") && error.contains("delete"),
                 qPrintable(error));
    }

    void twoThreadsOneChain()
    {
        QTemporaryDir dir;
        AuditLog log(2000, 0);
        QString error;
        QVERIFY(log.open(dir.path(), &error));
        const auto write = [&log] {
            for (int i = 0; i < 50; i++) {
                log.append("stop", {});
                log.appendLimited("lease", {});
            }
        };
        const std::unique_ptr<QThread> one(QThread::create(write));
        const std::unique_ptr<QThread> two(QThread::create(write));
        one->start();
        two->start();
        one->wait();
        two->wait();
        const AuditLog::Check check = AuditLog::verify(dir.path());
        QVERIFY2(check.ok, qPrintable(check.problem));
        QCOMPARE(check.entries, 160);
    }

    void onlyTheOwnerReads()
    {
#ifdef Q_OS_LINUX
        const auto others = QFile::ReadGroup | QFile::WriteGroup
            | QFile::ExeGroup | QFile::ReadOther | QFile::WriteOther
            | QFile::ExeOther;
        QTemporaryDir dir;
        const QString folder = dir.filePath("made/audit");
        AuditLog log(1, 0);
        QString error;
        QVERIFY(log.open(folder, &error));
        QVERIFY(log.append("stop", {}));
        QVERIFY(log.append("stop", {}));
        for (const QString &path : {dir.filePath("made"), folder,
                                    logFile(folder, 1), logFile(folder, 2),
                                    folder + "/audit.lock"})
            QVERIFY2(!(QFile::permissions(path) & others), qPrintable(path));

        // a folder that was there keeps what it had
        const QString own = dir.filePath("own");
        QVERIFY(QDir().mkdir(own));
        QVERIFY(QFile::setPermissions(own, QFile::permissions(own)
                                      | QFile::ReadOther));
        const auto before = QFile::permissions(own);
        AuditLog second;
        QVERIFY(second.open(own, &error));
        QCOMPARE(QFile::permissions(own), before);
#else
        QSKIP("on Windows the files take the permissions of the folder");
#endif
    }
};

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    // the other drone of secondDroneIsRefused()
    if (argc == 3 && qstrcmp(argv[1], "--hold") == 0) {
        AuditLog log;
        QString error;
        if (!log.open(app.arguments().at(2), &error))
            return 1;
        std::puts("ready");
        std::fflush(stdout);
        std::getchar();     // until the test kills it
        return 0;
    }
    TestAuditLog test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_auditlog.moc"
