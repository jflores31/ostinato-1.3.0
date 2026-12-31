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

#include <QCryptographicHash>
#include <QDateTime>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStorageInfo>
#include <QThread>

#include <algorithm>
#include <chrono>
#include <cstdio>

namespace {

constexpr qint64 kMaxLine = 64 * 1024;  // without its '\n'
constexpr int kMaxText = 300;           // characters of each text
constexpr int kPerMinute = 60;          // of each count of appendLimited()
constexpr int kClientsPerEvent = 32;    // counts with a 'from'
constexpr int kBusyMs = 300;

QString fileName(quint32 number)
{
    return QStringLiteral("audit-%1.jsonl")
        .arg(number, 6, 10, QLatin1Char('0'));
}

// The numbers of the log files of a folder, in order
QList<quint32> logNumbers(const QString &folder)
{
    QList<quint32> numbers;
    if (folder.isEmpty())   // for QDir it is the current one
        return numbers;
    const QStringList names =
        QDir(folder).entryList({"audit-*.jsonl"}, QDir::Files);
    for (const QString &name : names) {
        const quint32 number =
            QStringView(name).sliced(6).chopped(6).toUInt();
        if (number && name == fileName(number))
            numbers.append(number);
    }
    std::sort(numbers.begin(), numbers.end());
    return numbers;
}

QByteArray sha256(const QByteArray &line)
{
    return QCryptographicHash::hash(line, QCryptographicHash::Sha256).toHex();
}

// What drone makes is for its user only; on Windows it takes the permissions
// of the folder it is in
bool makeFolder(const QString &folder)
{
#ifdef Q_OS_WIN
    return QDir().mkpath(folder);
#else
    return QDir().mkpath(folder, QFile::ReadOwner | QFile::WriteOwner
                                     | QFile::ExeOwner);
#endif
}

// Never over something that is there
bool createFile(QFile &file)
{
    const QIODevice::OpenMode mode =
        QIODevice::ReadWrite | QIODevice::NewOnly | QIODevice::Unbuffered;
#ifdef Q_OS_WIN
    return file.open(mode);
#else
    return file.open(mode, QFile::ReadOwner | QFile::WriteOwner);
#endif
}

// The end of a file: its last whole line with its '\n' (empty if it has none)
// and how many bytes come after it. false: drone did not write that
bool readEnd(QFile &file, QByteArray *line, qint64 *tail)
{
    const qint64 kEnd = 2 * (kMaxLine + 1);     // a line and half of another
    const qint64 start = std::max<qint64>(0, file.size() - kEnd);
    if (!file.seek(start))
        return false;
    const QByteArray end = file.read(kEnd);
    if (end.size() != file.size() - start)
        return false;
    const qsizetype last = end.lastIndexOf('\n');
    *tail = end.size() - last - 1;
    line->clear();
    if (*tail > kMaxLine)
        return false;
    if (last < 0)
        return true;
    // lastIndexOf() takes -1 as the end
    const qsizetype before = last ? end.lastIndexOf('\n', last - 1) : -1;
    if (last - before - 1 > kMaxLine)
        return false;
    *line = end.mid(before + 1, last - before);
    return true;
}

QJsonValue cutTexts(const QJsonValue &value)
{
    if (value.isString()) {
        QString text = value.toString();
        if (text.size() > kMaxText)     // not in the middle of a character
            text.truncate(text.at(kMaxText - 1).isHighSurrogate()
                              ? kMaxText - 1 : kMaxText);
        return text;
    }
    if (value.isArray()) {
        QJsonArray array;
        const QJsonArray from = value.toArray();
        for (const QJsonValue &item : from)
            array.append(cutTexts(item));
        return array;
    }
    if (value.isObject()) {
        QJsonObject object = value.toObject();
        for (auto it = object.begin(); it != object.end(); ++it)
            it.value() = cutTexts(it.value());
        return object;
    }
    return value;
}

// not qWarning(): a Release drone without -d discards it
void report(const QString &where, const QString &what)
{
    fprintf(stderr, "audit: %s: %s\n",
            qPrintable(QDir::toNativeSeparators(where)), qPrintable(what));
    fflush(stderr);
}

} // namespace

AuditLog::AuditLog(qint64 maxFileSize, qint64 minFreeSpace,
                   std::function<qint64()> nowMs)
    : maxFileSize_(maxFileSize), minFreeSpace_(minFreeSpace),
      nowMs_(std::move(nowMs)), lastHash_(64, '0')
{
    if (!nowMs_)
        nowMs_ = [] {
            using namespace std::chrono;
            return qint64(duration_cast<milliseconds>(
                steady_clock::now().time_since_epoch()).count());
        };
}

QString AuditLog::path(quint32 number) const
{
    return folder_ + '/' + fileName(number);
}

bool AuditLog::open(const QString &folder, QString *error)
{
    const QMutexLocker locker(&mutex_);
    const auto failed = [error](const QString &where, const QString &what) {
        *error = QDir::toNativeSeparators(where) + ": " + what;
        return false;
    };
    if (folder.isEmpty() || !makeFolder(folder))
        return failed(folder, "the folder cannot be made");

    const QString lockPath = folder + "/audit.lock";
    auto lock = std::make_unique<QLockFile>(lockPath);
    lock->setStaleLockTime(0);  // only that of a dead process is taken over
    if (!lock->tryLock())
        return failed(lockPath, lock->error() == QLockFile::LockFailedError
            ? "another program uses the folder; if none does, delete this file"
            : "the folder cannot be written");
#ifndef Q_OS_WIN
    QFile::setPermissions(lockPath, QFile::ReadOwner | QFile::WriteOwner);
#endif
    folder_ = folder;

    const QList<quint32> numbers = logNumbers(folder);
    if (numbers.isEmpty()) {
        QFile file(path(1));
        if (!createFile(file))
            return failed(file.fileName(), file.errorString());
        number_ = 1;
        lock_ = std::move(lock);
        return true;
    }

    // The chain goes on from the last whole line: the last file may be empty
    number_ = numbers.last();
    qint64 cut = 0;
    for (qsizetype i = numbers.size() - 1; i >= 0; --i) {
        const bool isLast = i == numbers.size() - 1;
        QFile file(path(numbers.at(i)));
        if (!file.open(isLast ? QIODevice::ReadWrite | QIODevice::ExistingOnly
                              : QIODevice::ReadOnly))
            return failed(file.fileName(), file.errorString());
        QByteArray line;
        qint64 tail = 0;
        bool good = readEnd(file, &line, &tail) && (isLast || !tail);
        if (good && !line.isEmpty()) {
            line.chop(1);
            seq_ = QJsonDocument::fromJson(line).object().value("seq")
                       .toInteger();    // 0 if it is not there
            lastHash_ = sha256(line);
            good = seq_ >= 1;
        }
        if (!good)
            return failed(file.fileName(), QStringLiteral(
                "the end of the log cannot be understood; check it with: "
                "ostinato-cli audit verify \"%1\"")
                    .arg(QDir::toNativeSeparators(folder)));
        if (isLast) {
            cut = tail;
            size_ = file.size() - tail;
        }
        if (!line.isEmpty())
            break;
    }
    // Only once the rest is known to be well: nothing changes otherwise
    if (cut && !QFile::resize(path(number_), size_))
        return failed(path(number_), "half a line cannot be removed");
    cutBytes_ = cut;
    lock_ = std::move(lock);
    return true;
}

bool AuditLog::append(const QString &event, const QJsonObject &fields,
                      QString *error)
{
    const QMutexLocker locker(&mutex_);
    if (event == "closed")  // what was left out does not go with drone
        for (auto it = windows_.begin(); it != windows_.end(); ++it)
            tellSkipped(it.key(), it.value());
    return write(event, fields, event == "start", error);
}

void AuditLog::appendLimited(const QString &event, const QJsonObject &fields,
                             const QString &from)
{
    const QMutexLocker locker(&mutex_);
    const qint64 now = nowMs_();
    endWindows(now);

    const WindowKey shared(event, QString(), -1);
    WindowKey key = shared;
    if (!from.isEmpty()) {
        key = {event, from, fields.contains("owner")
                                ? fields.value("port").toInt(-1) : -1};
        if (!windows_.contains(key)
                && std::count_if(windows_.keyBegin(), windows_.keyEnd(),
                    [&event](const WindowKey &other) {
                        return std::get<0>(other) == event
                            && !std::get<1>(other).isEmpty();
                    }) >= kClientsPerEvent)
            key = shared;
    }
    Window &window = windows_[key];
    if (!window.count)
        window.start = now;
    if (window.count >= kPerMinute) {
        ++window.skipped;
        return;
    }
    ++window.count;
    write(event, fields, true, nullptr);
}

void AuditLog::everySecond()
{
    const QMutexLocker locker(&mutex_);
    endWindows(nowMs_());
}

// Each count whose minute is over is told and goes. If one cannot be written
// the rest waits: a full disk is not tried once for each
void AuditLog::endWindows(qint64 now)
{
    for (auto it = windows_.begin(); it != windows_.end(); ) {
        if (now - it->start < 60000)
            ++it;
        else if (tellSkipped(it.key(), it.value()))
            it = windows_.erase(it);
        else
            return;
    }
}

// false: the count of what was left out could not be written, and is kept
bool AuditLog::tellSkipped(const WindowKey &key, Window &window)
{
    if (!window.skipped)
        return true;
    const auto &[event, from, leasedPort] = key;
    QJsonObject fields{{"skipped", window.skipped}};
    if (!from.isEmpty())
        fields.insert("client", from);
    const qint64 lost = lost_;
    if (!write(event, fields, true, nullptr)) {
        lost_ = lost;       // it is tried again, not lost
        return false;
    }
    window.skipped = 0;
    return true;
}

bool AuditLog::write(const QString &event, const QJsonObject &fields,
                     bool needsSpace, QString *error)
{
    const auto missed = [this, error](const QString &why) {
        ++lost_;
        if (error)
            *error = why;
        return false;
    };
    if (!lock_)
        return missed("the log is not open");

    if (needsSpace) {
        // -1: the system cannot tell, the write decides
        const qint64 free = QStorageInfo(folder_).bytesAvailable();
        const bool low = free >= 0 && free < minFreeSpace_;
        const QString why =
            QStringLiteral("less than %1 MB are free on the disk of the log")
                .arg(minFreeSpace_ / (1024 * 1024));
        if (low != lowSpace_)
            report(folder_, low ? why : QStringLiteral("there is room again"));
        lowSpace_ = low;
        if (low)
            return missed(why);
    }

    QJsonObject entry = cutTexts(fields).toObject();
    entry["seq"] = seq_ + 1;
    entry["time"] =
        QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    entry["event"] = event;
    entry["prev"] = QString::fromLatin1(lastHash_);
    if (lost_)
        entry["lost"] = lost_;
    if (cutBytes_)
        entry["cut_bytes"] = cutBytes_;
    const QByteArray line =
        QJsonDocument(entry).toJson(QJsonDocument::Compact);

    QString detail;
    const QString why = line.size() > kMaxLine
        ? QStringLiteral("an entry is too long")
        : writeLine(line + '\n', &detail);
    if (!why.isEmpty()) {
        if (!failing_)
            report(path(number_), detail.isEmpty() ? why
                                                   : why + ": " + detail);
        failing_ = true;
        return missed(why);
    }
    if (failing_)
        report(path(number_), "writing again");
    failing_ = false;
    ++seq_;
    lastHash_ = sha256(line);
    lost_ = 0;
    cutBytes_ = 0;
    return true;
}

// Why the line was not written, without paths (a client gets it), and what the
// system says in *detail; empty if it was written
QString AuditLog::writeLine(const QByteArray &line, QString *detail)
{
    const QIODevice::OpenMode mode =
        QIODevice::ReadWrite | QIODevice::ExistingOnly | QIODevice::Unbuffered;
    QFile file(path(number_));
    bool isOpen = file.open(mode);
    // Another program may have it open without sharing it (Windows). Waited
    // for only the first time: the stops that follow are not held back
    if (!isOpen && !failing_) {
        const QDeadlineTimer deadline(kBusyMs);
        while (!isOpen && file.exists() && !deadline.hasExpired()) {
            QThread::msleep(10);
            isOpen = file.open(mode);
        }
    }
    if (!isOpen) {
        *detail = file.errorString();
        return "the log file cannot be opened";
    }
    if (torn_ && file.size() > size_)   // what a failed write left
        file.resize(size_);
    if (file.size() != size_)
        return "the log file is not as drone left it";
    torn_ = false;

    if (size_ >= maxFileSize_) {
        file.close();
        file.setFileName(path(number_ + 1));
        if (!createFile(file)) {
            *detail = file.errorString();
            return "the next log file cannot be created";
        }
        ++number_;
        size_ = 0;
    }
    if (file.seek(size_) && file.write(line) == line.size()
            && file.size() == size_ + line.size()) {
        size_ += line.size();
        return {};
    }
    *detail = file.errorString();
    torn_ = !file.resize(size_);
    return "the log file cannot be written";
}

AuditLog::Check AuditLog::verify(const QString &folder,
                                 const QByteArray &wantedHash)
{
    // The folder may come from anybody: one line at a time, of a bounded size
    Check check;
    QByteArray previous(64, '0');
    const QList<quint32> numbers = logNumbers(folder);
    check.files = int(numbers.size());
    for (const quint32 number : numbers) {
        const QString name = fileName(number);
        QFile file(folder + '/' + name);
        if (!file.open(QIODevice::ReadOnly)) {
            check.problem = name + ": " + file.errorString();
            return check;
        }
        for (qint64 n = 1;; ++n) {
            QByteArray line = file.readLine(kMaxLine + 3);
            if (line.isEmpty())
                break;
            QString bad;
            if (line.endsWith('\n'))
                line.chop(1);
            else if (line.size() <= kMaxLine && number == numbers.last()) {
                check.cutBytes = line.size();   // drone may be writing it
                break;
            } else
                bad = "the line does not end with a line break";
            if (line.size() > kMaxLine)
                bad = "the line is over 64 KiB";
            if (bad.isEmpty()) {
                const QJsonDocument doc = QJsonDocument::fromJson(line);
                const QJsonObject entry = doc.object();
                if (!doc.isObject())
                    bad = "the line is not a JSON object";
                else if (entry.value("seq").toInteger() != check.entries + 1)
                    bad = QStringLiteral("seq is not %1")
                              .arg(check.entries + 1);
                else if (entry.value("prev").toString().toLatin1() != previous)
                    bad = "prev is not the SHA-256 of the line before";
            }
            if (!bad.isEmpty()) {
                check.badFile = name;
                check.badLine = n;
                check.problem = bad;
                return check;
            }
            previous = sha256(line);
            check.lastHash = previous;
            check.contains = check.contains || previous == wantedHash;
            ++check.entries;
        }
        if (file.error() != QFileDevice::NoError) {
            check.problem = name + ": " + file.errorString();
            return check;
        }
    }
    if (!check.entries) {
        check.problem = "there is no audit log in the folder";
        return check;
    }
    check.ok = true;
    return check;
}
