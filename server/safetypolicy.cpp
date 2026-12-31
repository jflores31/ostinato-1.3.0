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

#include "safetypolicy.h"

#include "emulparse.h"
#include "settings.h"

#include <QDir>
#include <QFileInfo>

#include <algorithm>
#include <cmath>
#include <functional>

namespace {

// A finite number, 0 or more
bool readRate(const QString &text, double unit, double *rate)
{
    bool ok;
    const double value = text.toDouble(&ok);
    if (!ok || !std::isfinite(value) || value < 0)
        return false;
    *rate = value * unit;
    return true;
}

bool readTarget(const QString &text, std::pair<QHostAddress, int> *target)
{
    *target = QHostAddress::parseSubnet(text);
    if (target->first.protocol() == QAbstractSocket::IPv4Protocol) {
        // Qt reads "10" as 10.0.0.0/8 and "10.1.2." as 10.1.2.0/24
        const QStringList numbers = text.section('/', 0, 0).split('.');
        return numbers.size() == 4 && !numbers.contains(QString());
    }
    return target->first.protocol() == QAbstractSocket::IPv6Protocol;
}

const char *const kUnknownSetting =
    "is not a setting drone knows: check the spelling and the case";

// Gives read() each key of a group of drone.ini, of any case so that [safety]
// is refused on Linux as on Windows; read() returns what is wrong with it, or
// null. false, and why in *error, if it does or the file cannot be read
bool readGroup(
    const QSettings &settings, const char *group,
    const std::function<const char*(const QString&, const QVariant&)> &read,
    QString *error)
{
    // allKeys() reads every section: status() only tells about those read
    const QStringList keys = settings.allKeys();
    if (settings.status() != QSettings::NoError) {
        *error = QString("%1: %2, so drone cannot know which limits and "
                         "token it sets")
            .arg(QDir::toNativeSeparators(settings.fileName()),
                 settings.status() == QSettings::AccessError
                     ? "the file cannot be read" : "not a valid ini file");
        return false;
    }

    for (const QString &key : keys) {
        if (!key.startsWith(group, Qt::CaseInsensitive))
            continue;
        const char *expected = read(key, settings.value(key));
        if (expected) {
            *error = QString("%1 %2").arg(key, expected);
            return false;
        }
    }
    return true;
}

// A limit with its 1% of margin: the gaps are cut to microseconds, which only
// speeds up
double withMargin(double limit)
{
    return limit * 101 / 100;
}

QString number(double value)
{
    return QString::number(value, 'g', 10);
}

} // namespace

std::optional<SafetyPolicy> SafetyPolicy::fromSettings(
    const QSettings &settings, QString *error)
{
    SafetyPolicy policy;
    const auto read = [&policy](const QString &key,
                                const QVariant &value) -> const char* {
        // A value with commas is a list: only the targets take one
        const QString text = value.typeId() == QMetaType::QString
                                 ? value.toString() : QString();
        const char *expected = nullptr;

        if (key == kSafetyMaxRateKey) {
            if (!readRate(text, 1e6, &policy.maxBitsPerSec))
                expected = "must be a number of Mbit/s, 0 or more";
        }
        else if (key == kSafetyMaxPacketRateKey) {
            if (!readRate(text, 1, &policy.maxPacketsPerSec))
                expected = "must be a number of packets/s, 0 or more";
        }
        else if (key == kSafetyMaxDurationKey) {
            bool ok;
            policy.maxTransmitSeconds = text.toInt(&ok);
            if (!ok || policy.maxTransmitSeconds < 0)
                expected = "must be a whole number of seconds, 0 or more";
        }
        else if (key == kSafetyAllowedTargetsKey) {
            const QStringList items =
                value.toStringList().join(',').split(',');
            for (const QString &item : items) {
                std::pair<QHostAddress, int> target;
                if (!readTarget(item.trimmed(), &target))
                    expected = "must be a list of addresses and subnets such "
                               "as 10.0.0.0/8, 2001:db8::/32";
                policy.targets.append(target);
            }
        }
        else if (key == kSafetyAllowNonIpKey) {
            policy.allowNonIp = text == "true" || text == "1";
            if (!policy.allowNonIp && text != "false" && text != "0")
                expected = "must be true, false, 1 or 0";
        }
        else {
            expected = kUnknownSetting;
        }
        return expected;
    };

    if (!readGroup(settings, "Safety/", read, error))
        return std::nullopt;
    return policy;
}

std::optional<QString> auditFolderFromSettings(const QSettings &settings,
                                               QString *error)
{
    QString folder;
    const auto read = [&](const QString &key,
                          const QVariant &value) -> const char* {
        if (key != kAuditFolderKey)
            return kUnknownSetting;
        const QString text = value.typeId() == QMetaType::QString
                                 ? value.toString() : QString();
        if (text.isEmpty())
            return "must be a folder";
        // A relative path is relative to the folder of the settings file
        folder = QDir(QFileInfo(settings.fileName()).absolutePath())
                     .absoluteFilePath(text);
        return nullptr;
    };

    if (!readGroup(settings, "Audit/", read, error))
        return std::nullopt;
    return folder;
}

void Backlog::append(const Backlog &next)
{
    // In this order: each one is read before it is changed
    peak = std::max({peak, end + next.rise, next.peak});
    rise = std::max(rise, change + next.rise);
    end = std::max(end + next.change, next.end);
    change += next.change;
}

void Backlog::repeat(double times)
{
    // What each time after the first one starts higher than the one before
    const double grows = std::max(change, 0.0);
    if (times > 1)
        peak = std::max(peak, end + (times - 2) * grows + rise);
    end += (times - 1) * grows;
    rise += (times - 1) * grows;
    change *= times;
}

TrafficBacklog TrafficBacklog::frame(double wireBytes)
{
    return {{wireBytes, wireBytes, wireBytes, wireBytes}, {1, 1, 1, 1},
            wireBytes};
}

void TrafficBacklog::append(const TrafficBacklog &next)
{
    bytes.append(next.bytes);
    frames.append(next.frames);
    largestFrame = std::max(largestFrame, next.largestFrame);
}

void TrafficBacklog::repeat(double times)
{
    bytes.repeat(times);
    frames.repeat(times);
}

TrafficBacklog SafetyPolicy::wait(double seconds) const
{
    const auto less = [seconds](double perSec) {
        return Backlog{-perSec * seconds, 0, 0, 0};
    };
    return {less(withMargin(maxBitsPerSec / 8)),
            less(withMargin(maxPacketsPerSec)), 0};
}

QString SafetyPolicy::togetherProblem(const TrafficBacklog &sent) const
{
    // What a second of the limit lets out, and one frame always
    if (maxBitsPerSec
            && sent.bytes.peak > std::max(withMargin(maxBitsPerSec / 8),
                                          sent.largestFrame))
        return QString("would send too much together: %1 Mbit, over the %2 "
                       "Mbit that %3 in drone.ini lets out in a second")
            .arg(number(sent.bytes.peak * 8 / 1e6),
                 number(maxBitsPerSec / 1e6), kSafetyMaxRateKey);
    if (maxPacketsPerSec
            && sent.frames.peak > std::max(withMargin(maxPacketsPerSec), 1.0))
        return QString("would send too much together: %1 packets, over the "
                       "%2 packets that %3 in drone.ini lets out in a second")
            .arg(number(sent.frames.peak), number(maxPacketsPerSec),
                 kSafetyMaxPacketRateKey);

    return QString();
}

QString SafetyPolicy::rateProblem(double packets, double wireBytes,
                                  double seconds) const
{
    if (!limitsRate())
        return QString();

    if (!std::isfinite(seconds) || seconds <= 0)
        return QString("is at top speed, and %1 in drone.ini sets a limit: "
                       "give it a rate")
            .arg(maxBitsPerSec ? kSafetyMaxRateKey : kSafetyMaxPacketRateKey);

    // 1% of margin, as in withMargin()
    const auto over = [](double rate, double limit) {
        return limit && !(rate * 100 <= limit * 101);
    };
    const double bitsPerSec = wireBytes * 8 / seconds;
    const double packetsPerSec = packets / seconds;

    if (over(bitsPerSec, maxBitsPerSec))
        return QString("would send %1 Mbit/s, over the %2 Mbit/s of %3 in "
                       "drone.ini")
            .arg(number(bitsPerSec / 1e6), number(maxBitsPerSec / 1e6),
                 kSafetyMaxRateKey);
    if (over(packetsPerSec, maxPacketsPerSec))
        return QString("would send %1 packets/s, over the %2 of %3 in "
                       "drone.ini")
            .arg(number(packetsPerSec), number(maxPacketsPerSec),
                 kSafetyMaxPacketRateKey);

    return QString();
}

FrameTarget frameTarget(const uchar *frame, int length, int rewritten)
{
    const FrameTarget truncated{FrameTarget::Truncated, {}, {}};

    const auto isTpid = [](quint16 type) {
        return type == 0x8100 || type == 0x88a8 || type == 0x9100
                || type == 0x9200;
    };
    EthVlanTags tags;
    if (!parseEthVlanTags(frame, length, isTpid, &tags))
        return truncated;

    const uchar *data = frame + tags.ethTypeOffset + 2;
    int size = length - tags.ethTypeOffset - 2;
    quint16 type = tags.ethType;

    // A signature over what is read here would be rewritten on send
    const auto changes = [&](const uchar *end) {
        return end - frame > rewritten;
    };
    const auto notIp = [&](const QString &what, const uchar *end) {
        if (changes(end))
            return truncated;
        return FrameTarget{FrameTarget::NotIp, {}, what};
    };

    if (type < 0x0600) { // 802.3: a length, then LLC
        if (size < 3)
            return truncated;
        if (data[0] != 0xaa || data[1] != 0xaa || data[2] != 0x03)
            return notIp("LLC", data + 3);
        if (size < 8)
            return truncated;
        if (data[3] || data[4] || data[5]) // OUI: not an EtherType
            return notIp("LLC", data + 8);
        type = qFromBigEndian<quint16>(data + 6);
        data += 8;
        size -= 8;
    }

    QHostAddress destination;
    int headerLength = 0;
    if (type == kEthTypeIp4) {
        if (size < 1 || (data[0] >> 4) != 4)
            return truncated;
        headerLength = (data[0] & 0x0f) * 4;
        if (headerLength < 20 || size < headerLength)
            return truncated;
        destination.setAddress(qFromBigEndian<quint32>(data + 16));
    }
    else if (type == kEthTypeIp6) {
        headerLength = kIp6HdrLen;
        if (size < headerLength || (data[0] >> 4) != 6)
            return truncated;
        destination.setAddress(data + 24);
    }
    else if (type == kEthTypeArp) {
        headerLength = kArpIp4Len;
        ArpIp4 arp;
        if (!parseArpIp4(data, size, &arp))
            return truncated;
        destination.setAddress(arp.tgtIp);
    }
    else {
        return notIp(QString("EtherType 0x%1").arg(type, 4, 16, QChar('0')),
                     data);
    }
    if (changes(data + headerLength))
        return truncated;

    return {FrameTarget::Address, destination, {}};
}

TargetCheck checkTarget(const SafetyPolicy &policy, const uchar *frame,
                        int length, int rewritten, QString *target)
{
    target->clear();
    if (policy.targets.isEmpty())
        return TargetCheck::Allowed;

    const FrameTarget read = frameTarget(frame, length, rewritten);
    if (read.kind == FrameTarget::Truncated)
        return TargetCheck::Truncated;
    if (read.kind == FrameTarget::NotIp) {
        if (policy.allowNonIp)
            return TargetCheck::Allowed;
        *target = read.protocol;
        return TargetCheck::NotIp;
    }

    for (const auto &[network, prefix] : policy.targets) {
        if (read.address.isInSubnet(network, prefix))
            return TargetCheck::Allowed;
    }
    *target = read.address.toString();
    return TargetCheck::Refused;
}
