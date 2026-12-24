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

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>

namespace {

constexpr double kMinCps = 0.5, kMaxCps = 1e7, kMaxDurationSec = 86400;
constexpr quint32 kMaxBytes = 1u << 30;
constexpr int kCloseTimeoutSec = 10, kShownValue = 64;

// of the lines of the script, in the order of AstfStats
const QStringList kCounters{"attempted", "established", "closed", "errors"};

struct Network { quint32 first, last; };

// an IPv4 network that TRex can be given; nullopt for anything else
std::optional<Network> parseNetwork(const QString &text)
{
    // no leading zeros, which some read as octal
    static const QRegularExpression kCidr(QRegularExpression::anchoredPattern(
        "(0|[1-9][0-9]{0,2})\\.(0|[1-9][0-9]{0,2})\\.(0|[1-9][0-9]{0,2})"
        "\\.(0|[1-9][0-9]{0,2})/([1-9][0-9]?)"));
    const QRegularExpressionMatch match = kCidr.match(text);
    if (!match.hasMatch())
        return std::nullopt;
    quint32 address = 0;
    for (int i = 1; i <= 4; i++) {
        const quint32 octet = match.capturedView(i).toUInt();
        if (octet > 255)
            return std::nullopt;
        address = address << 8 | octet;
    }
    const int prefix = match.capturedView(5).toInt();
    if (prefix < 8 || prefix > 32)
        return std::nullopt;
    const quint32 hosts = quint32((quint64(1) << (32 - prefix)) - 1);
    const quint32 top = address >> 24;
    if ((address & hosts) || top < 1 || top > 223 || top == 127)
        return std::nullopt;
    return Network{address, address | hosts};
}

QString addressText(quint32 address)
{
    return QStringLiteral("%1.%2.%3.%4").arg(address >> 24)
        .arg((address >> 16) & 0xff).arg((address >> 8) & 0xff)
        .arg(address & 0xff);
}

// written from the numbers, never from the text that was received
QJsonArray rangeOf(const QString &net)
{
    const Network network = parseNetwork(net).value_or(Network{0, 0});
    return {addressText(network.first), addressText(network.last)};
}

} // namespace

QList<ValidationIssue> validateAstf(const AstfProfile &profile)
{
    QList<ValidationIssue> issues;
    const auto refuse = [&](const char *field, const QString &reason) {
        issues.append({QStringLiteral("out_of_range"), field, reason, {}});
    };

    const std::optional<Network> client = parseNetwork(profile.clientNet);
    const std::optional<Network> server = parseNetwork(profile.serverNet);
    const QString notNetwork = QStringLiteral("'%1' is not an IPv4 network "
        "from /8 to /32 without host bits, from 1.x to 223.x and not 127.x");
    if (!client)
        refuse("clientNet",
               notNetwork.arg(profile.clientNet.left(kShownValue)));
    if (!server) {
        refuse("serverNet",
               notNetwork.arg(profile.serverNet.left(kShownValue)));
    } else if (client && server->first <= client->last
               && client->first <= server->last) {
        refuse("serverNet", QStringLiteral("'%1' overlaps the network of the "
               "clients").arg(profile.serverNet.left(kShownValue)));
    }

    // written so that NaN is refused
    if (!(profile.connectionsPerSec >= kMinCps
          && profile.connectionsPerSec <= kMaxCps))
        refuse("connectionsPerSec", QStringLiteral("%1 is not from 0.5 to "
               "10000000 connections per second")
               .arg(profile.connectionsPerSec));
    if (!(profile.durationSec > 0 && profile.durationSec <= kMaxDurationSec))
        refuse("durationSec", QStringLiteral("%1 is not over 0 and up to "
               "86400 seconds").arg(profile.durationSec));

    const auto bytes = [&](const char *field, quint32 value) {
        if (value < 1 || value > kMaxBytes)
            refuse(field, QStringLiteral("%1 is not from 1 byte to 1 GiB")
                   .arg(value));
    };
    bytes("requestBytes", profile.requestBytes);
    bytes("responseBytes", profile.responseBytes);
    if (profile.serverPort == 0)
        refuse("serverPort", QStringLiteral("0 is not from 1 to 65535"));
    return issues;
}

QJsonObject trexAstfJob(const AstfProfile &profile)
{
    return {{"astf", QJsonObject{
        {"client_range", rangeOf(profile.clientNet)},
        {"server_range", rangeOf(profile.serverNet)},
        {"cps", profile.connectionsPerSec},
        {"duration", profile.durationSec},
        {"close_timeout", kCloseTimeoutSec},
        {"request_bytes", qint64(profile.requestBytes)},
        {"response_bytes", qint64(profile.responseBytes)},
        {"port", profile.serverPort}}}};
}

TrexAstfRun::TrexAstfRun(const TrexSettings &settings) : settings_(settings) {}

TrexAstfRun::~TrexAstfRun()
{
    stop();     // the traffic must not outlive the run
}

BackendResult TrexAstfRun::start(const AstfProfile &profile)
{
    if (script_)
        return {false, "TRex: this run was already started", {}};
    const auto fail = [this](const QString &why) {
        refused_ = JobState::Failed;
        return BackendResult{false, why, {}};
    };
    QStringList problems;
    for (const ValidationIssue &issue : validateAstf(profile))
        problems.append(issue.field + ": " + issue.reason);
    if (!problems.isEmpty())
        return fail(problems.join("; "));

    auto script = std::make_unique<EngineScript>(settings_.scriptSpec(),
                                                 kCounters);
    const QString why = script->start(
        QJsonDocument(trexAstfJob(profile)).toJson(QJsonDocument::Compact));
    if (!why.isEmpty())
        return fail(why);
    script_ = std::move(script);
    return {};
}

bool TrexAstfRun::isStarting() const
{
    return script_ && script_->isStarting();
}

void TrexAstfRun::requestStop()
{
    if (!script_)
        return;
    script_->requestStop();
    stopped_ = stopped_ || script_->stopRequested();
}

// Waits for the final counters. What broke is told by the call that stops
BackendResult TrexAstfRun::stop()
{
    requestStop();
    if (!script_ || !script_->stopRequested())
        return {};
    script_->waitForEnd();
    const QString why = failure();
    if (why.isEmpty())
        return {};
    return {false, why, {}};
}

JobState TrexAstfRun::state() const
{
    return script_ ? script_->state() : refused_;
}

AstfStats TrexAstfRun::stats() const
{
    if (!script_)
        return {};
    const QList<quint64> c = script_->counters();
    return {c.value(0), c.value(1), c.value(2), c.value(3),
            script_->seconds()};
}

QString TrexAstfRun::failure() const
{
    return script_ ? script_->failure() : QString();
}

QString TrexAstfRun::connectionErrors() const
{
    if (state() != JobState::Completed)
        return {};
    const AstfStats now = stats();
    const quint64 missing = now.attempted > now.established
        ? now.attempted - now.established : 0;
    const QString said = script_->message();
    // what was not established when we stopped it is no error
    if (!missing || (stopped_ && !now.errors))
        return said;
    QString text = QStringLiteral("%1 of %2 connections were not established")
                       .arg(missing).arg(now.attempted);
    if (!said.isEmpty())
        text += " (" + said + ')';
    return text;
}
