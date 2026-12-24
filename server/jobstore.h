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

#ifndef _SERVER_JOB_STORE_H
#define _SERVER_JOB_STORE_H

#include <QDateTime>
#include <QList>
#include <QLockFile>
#include <QMutex>
#include <QString>

#include <memory>

// What a dead drone left running; a damaged record: all empty
struct InterruptedJob
{
    QString port, program;
    QDateTime startedAt;
};

// A file for each engine process that runs, so that the next drone can tell
// what a dead one left. Each drone writes in a folder of its own, which it
// keeps locked while it lives
class JobStore
{
public:
    explicit JobStore(const QString &folder);   // nothing is created yet
    ~JobStore();

    // of the drones that are dead; read once and deleted
    QList<InterruptedJob> takeInterrupted();
    // From any thread. The file goes with the last copy of what it returns;
    // null if it cannot be written
    std::shared_ptr<void> add(const QString &port, const QString &program,
                              qint64 pid);

private:
    Q_DISABLE_COPY_MOVE(JobStore)

    const QString folder_;
    QMutex mutex_;                      // add()
    QString own_;                       // of this drone, made by the first add()
    std::unique_ptr<QLockFile> lock_;   // of own_
    int records_ = 0;                   // names their files
};

#endif
