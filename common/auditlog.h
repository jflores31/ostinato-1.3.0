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

#ifndef _AUDIT_LOG_H
#define _AUDIT_LOG_H

#include <QByteArray>
#include <QJsonObject>
#include <QLockFile>
#include <QMap>
#include <QMutex>
#include <QString>

#include <functional>
#include <memory>
#include <tuple>

// A log of one JSON object per line in audit-000001.jsonl, audit-000002.jsonl
// ... of a folder. Each line has its number (seq) and the SHA-256 of the line
// before it (prev). Any thread may call it
class AuditLog
{
public:
    // nowMs: monotonic, for the limit per minute
    explicit AuditLog(qint64 maxFileSize = 16 * 1024 * 1024,
                      qint64 minFreeSpace = 500 * 1024 * 1024,
                      std::function<qint64()> nowMs = {});

    bool open(const QString &folder, QString *error);
    // false: it was not written, and why (without paths: a client may get it)
    bool append(const QString &event, const QJsonObject &fields,
                QString *error = nullptr);
    // For what a client can repeat without sending: 60 a minute of each event
    // for each 'from' (the client's address, only a text here), with a count
    // apart for each "port" of an entry with an "owner"; one count more for no
    // 'from' and for what does not fit
    void appendLimited(const QString &event, const QJsonObject &fields,
                       const QString &from = {});
    void everySecond();     // writes how many were left out

    struct Check
    {
        bool ok = false;
        int files = 0;
        qint64 entries = 0;
        QByteArray lastHash;    // hex, as wantedHash
        bool contains = false;  // a line has wantedHash
        QString badFile;        // empty if the log could not be read
        qint64 badLine = 0;
        QString problem;
        qint64 cutBytes = 0;    // at the end of the last file, not a whole line
    };
    // Only reads: it may be used with the log open
    static Check verify(const QString &folder,
                        const QByteArray &wantedHash = {});

private:
    struct Window
    {
        qint64 start = 0;
        int count = 0;
        qint64 skipped = 0;
    };
    // event, 'from', and the port if its entries have an "owner" (or -1)
    using WindowKey = std::tuple<QString, QString, int>;

    bool write(const QString &event, const QJsonObject &fields,
               bool needsSpace, QString *error);
    QString writeLine(const QByteArray &line, QString *detail);
    void endWindows(qint64 now);
    bool tellSkipped(const WindowKey &key, Window &window);
    QString path(quint32 number) const;

    const qint64 maxFileSize_;
    const qint64 minFreeSpace_;
    std::function<qint64()> nowMs_;

    QMutex mutex_;
    std::unique_ptr<QLockFile> lock_;   // null until open()
    QString folder_;
    quint32 number_ = 0;    // of the file that is written
    qint64 size_ = 0;       // what that file was left with
    qint64 seq_ = 0;
    QByteArray lastHash_;
    qint64 cutBytes_ = 0;   // and lost_: for the next entry
    qint64 lost_ = 0;
    bool torn_ = false;     // part of a line could not be removed
    bool failing_ = false;
    bool lowSpace_ = false;
    QMap<WindowKey, Window> windows_;
};

#endif
