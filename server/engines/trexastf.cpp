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

#include "trexastf.h"

#include "astfprofile.h"

#include <QJsonArray>

namespace {

constexpr int kCloseTimeoutSec = 10;

QString addressText(quint32 address)
{
    return QStringLiteral("%1.%2.%3.%4").arg(address >> 24)
        .arg((address >> 16) & 0xff).arg((address >> 8) & 0xff)
        .arg(address & 0xff);
}

// written from the numbers, never from the text that was received
QJsonArray rangeOf(const std::string &net)
{
    const auto [first, last] = parseAstfNetwork(QString::fromStdString(net))
        .value_or(std::pair<quint32, quint32>{0, 0});
    return {addressText(first), addressText(last)};
}

} // namespace

QJsonObject trexAstfJob(const OstProto::AstfProfile &profile)
{
    return {{"astf", QJsonObject{
        {"client_range", rangeOf(profile.client_net())},
        {"server_range", rangeOf(profile.server_net())},
        {"cps", profile.connections_per_sec()},
        {"duration", profile.duration_sec()},
        {"close_timeout", kCloseTimeoutSec},
        {"request_bytes", qint64(profile.request_bytes())},
        {"response_bytes", qint64(profile.response_bytes())},
        {"port", qint64(profile.server_port())}}}};
}

QStringList trexAstfCounters()
{
    // in the order of AstfStats
    return {"attempted", "established", "closed", "errors"};
}

OstProto::AstfStats trexAstfStats(const EngineScript &run, bool stopped)
{
    // Read before the counters: they are final once the run has completed
    const bool ended = run.state() == JobState::Completed;
    const QList<quint64> c = run.counters();
    OstProto::AstfStats stats;
    stats.set_attempted(c.value(0));
    stats.set_established(c.value(1));
    stats.set_closed(c.value(2));
    stats.set_errors(c.value(3));
    if (!ended)
        return stats;

    const quint64 missing = stats.attempted() > stats.established()
        ? stats.attempted() - stats.established() : 0;
    QString notes = run.message();
    // what was not established when we stopped it is no error
    if (missing && !(stopped && !stats.errors())) {
        const QString said = notes;
        notes = QStringLiteral("%1 of %2 connections were not established")
                    .arg(missing).arg(stats.attempted());
        if (!said.isEmpty())
            notes += " (" + said + ')';
    }
    if (!notes.isEmpty())
        stats.set_notes(notes.toStdString());
    return stats;
}
