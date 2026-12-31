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

#include "astfprofile.h"

#include <QRegularExpression>

namespace {

constexpr double kMinCps = 0.5, kMaxCps = 1e7, kMaxDurationSec = 86400;
constexpr quint32 kMaxBytes = 1u << 30;
constexpr int kShownValue = 64;

} // namespace

std::optional<std::pair<quint32, quint32>> parseAstfNetwork(
    const QString &text)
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
    return std::pair{address, address | hosts};
}

QList<ValidationIssue> validateAstf(const OstProto::AstfProfile &profile)
{
    QList<ValidationIssue> issues;
    const auto refuse = [&](const char *field, const QString &reason) {
        issues.append({QStringLiteral("out_of_range"), field, reason, {}});
    };

    const QString clientNet = QString::fromStdString(profile.client_net());
    const QString serverNet = QString::fromStdString(profile.server_net());
    const auto client = parseAstfNetwork(clientNet);
    const auto server = parseAstfNetwork(serverNet);
    const QString notNetwork = QStringLiteral("'%1' is not an IPv4 network "
        "from /8 to /32 without host bits, from 1.x to 223.x and not 127.x");
    if (!client)
        refuse("client_net", notNetwork.arg(clientNet.left(kShownValue)));
    if (!server) {
        refuse("server_net", notNetwork.arg(serverNet.left(kShownValue)));
    } else if (client && server->first <= client->second
               && client->first <= server->second) {
        refuse("server_net", QStringLiteral("'%1' overlaps the network of the "
               "clients").arg(serverNet.left(kShownValue)));
    }

    // written so that NaN is refused
    if (!(profile.connections_per_sec() >= kMinCps
          && profile.connections_per_sec() <= kMaxCps))
        refuse("connections_per_sec", QStringLiteral("%1 is not from 0.5 to "
               "10000000 connections per second")
               .arg(profile.connections_per_sec()));
    if (!(profile.duration_sec() > 0
          && profile.duration_sec() <= kMaxDurationSec))
        refuse("duration_sec", QStringLiteral("%1 is not over 0 and up to "
               "86400 seconds").arg(profile.duration_sec()));

    const auto bytes = [&](const char *field, quint32 value) {
        if (value < 1 || value > kMaxBytes)
            refuse(field, QStringLiteral("%1 is not from 1 byte to 1 GiB")
                   .arg(value));
    };
    bytes("request_bytes", profile.request_bytes());
    bytes("response_bytes", profile.response_bytes());
    if (profile.server_port() < 1 || profile.server_port() > 65535)
        refuse("server_port", QStringLiteral("%1 is not from 1 to 65535")
               .arg(profile.server_port()));
    return issues;
}
