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

#include "jobstore.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QUuid>

#include <cstdio>

namespace {

constexpr int kMaxRecords = 1000;
constexpr qint64 kMaxRecordSize = 4096;

// The lock of the folder of a drone; null if it cannot be had at once.
// shortcut: a dead drone that had the pid of this one (small ones in a
// container) looks alive: its records wait for a drone with another pid. So
// does one whose lock file is damaged (power cut), until that file is deleted
std::unique_ptr<QLockFile> lockFolder(const QString &folder)
{
    auto lock = std::make_unique<QLockFile>(folder + "/lock");
    lock->setStaleLockTime(0);  // only that of a dead process is taken over
    if (!lock->tryLock())
        return nullptr;
    return lock;
}

// What add() makes, and nothing else: "jobs" may be a folder of the user too
bool isDroneFolder(const QString &name)
{
    const QUuid id = QUuid::fromString(name);
    return !id.isNull() && name == id.toString(QUuid::WithoutBraces);
}

QStringList recordsIn(const QDir &folder)
{
    QStringList files =
        folder.entryList({"*.json"}, QDir::Files | QDir::NoSymLinks);
    files.removeIf([](const QString &name) {
        const uint number = name.chopped(5).toUInt();
        return !number || name != QString::number(number) + ".json";
    });
    return files;
}

// All empty for a file that is not a record
InterruptedJob readRecord(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const QByteArray data = file.read(kMaxRecordSize + 1);
    if (data.size() > kMaxRecordSize)
        return {};
    const QJsonObject json = QJsonDocument::fromJson(data).object();
    const InterruptedJob job{json.value("port").toString(),
        json.value("program").toString(),
        QDateTime::fromString(json.value("started_at").toString(),
                              Qt::ISODate)};
    if (job.port.isEmpty() || job.program.isEmpty() || !job.startedAt.isValid())
        return {};
    return job;
}

} // namespace

JobStore::JobStore(const QString &folder)
    : folder_(folder)
{
}

JobStore::~JobStore()
{
    if (!lock_)
        return;
    lock_.reset();          // removes the lock file
    QDir().rmdir(own_);
}

QList<InterruptedJob> JobStore::takeInterrupted()
{
    QList<InterruptedJob> jobs;
    const QDir root(folder_);
    const QFileInfoList drones = root.entryInfoList(
        QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
    for (const QFileInfo &drone : drones) {
        QDir folder(drone.filePath());
        // with neither a lock nor a record a drone is making it right now
        if (!isDroneFolder(drone.fileName()) || drone.isJunction()
                || (!folder.exists("lock") && recordsIn(folder).isEmpty()))
            continue;
        const auto lock = lockFolder(folder.path());
        if (!lock)          // that drone lives
            continue;
        const QStringList records = recordsIn(folder);
        for (const QString &record : records) {
            if (jobs.size() == kMaxRecords)
                break;      // the rest at the next start
            jobs.append(readRecord(folder.filePath(record)));
            folder.remove(record);
        }
        lock->unlock();
        root.rmdir(drone.fileName());   // stays if it has other files
    }
    return jobs;
}

std::shared_ptr<void> JobStore::add(const QString &port,
                                    const QString &program, qint64 pid)
{
    const QMutexLocker locker(&mutex_);
    if (!lock_) {
        const QString own = folder_ + '/'
            + QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (QDir().mkpath(own))
            lock_ = lockFolder(own);
        if (!lock_) {
            // not qWarning(): a Release drone without -d discards it
            fprintf(stderr, "jobs: cannot write in %s\n",
                    qPrintable(QDir::toNativeSeparators(folder_)));
            fflush(stderr);
            return {};
        }
        own_ = own;
    }

    const QString path = own_ + '/' + QString::number(++records_) + ".json";
    const QByteArray record = QJsonDocument(QJsonObject{
        {"port", port}, {"program", program}, {"pid", pid},
        {"started_at", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}
    }).toJson();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(record) != record.size()
            || !file.commit()) {
        fprintf(stderr, "jobs: %s: %s\n",
                qPrintable(QDir::toNativeSeparators(path)),
                qPrintable(file.errorString()));
        fflush(stderr);
        return {};
    }
    return std::shared_ptr<void>(new QString(path), [](QString *made) {
        QFile::remove(*made);
        delete made;
    });
}
