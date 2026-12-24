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

#ifndef _SERVER_SAFETY_POLICY_H
#define _SERVER_SAFETY_POLICY_H

#include <QHostAddress>
#include <QList>
#include <QString>

#include <optional>
#include <utility>

class QSettings;

// Limits of what drone sends, set in drone.ini by whoever runs it (ADR-0006,
// decision 8). No client changes them.
struct SafetyPolicy {
    double maxBitsPerSec = 0, maxPacketsPerSec = 0; // 0: no limit; bits on the line (L1), per port
    int maxTransmitSeconds = 0;                     // 0: no limit
    QList<std::pair<QHostAddress, int>> targets;    // empty: any
    bool allowNonIp = false;                        // only read when targets is not empty

    // Nothing, and why in *error, if the file cannot be read or a key of
    // Safety/ is not understood
    static std::optional<SafetyPolicy> fromSettings(const QSettings &settings,
                                                    QString *error);

    // Empty if the rate is allowed: 'packets' of 'wireBytes' in all, in
    // 'seconds'. Else the rest of a sentence: the caller puts "stream 3 " or
    // "the schedule of the port " before it
    QString rateProblem(double packets, double wireBytes,
                        double seconds) const;
};

// The folder of Audit/Folder in drone.ini, a relative one being next to that
// file; empty if the file asks for no log. Nothing, and why in *error, as
// SafetyPolicy::fromSettings()
std::optional<QString> auditFolderFromSettings(const QSettings &settings,
                                               QString *error);

// Where an Ethernet frame goes, as far as its bytes say
struct FrameTarget {
    enum Kind { Address, NotIp, Truncated };
    Kind kind;
    QHostAddress address;   // of Address
    QString protocol;       // of NotIp: "EtherType 0x88cc" or "LLC"
};
// 'rewritten' as in checkTarget()
FrameTarget frameTarget(const uchar *frame, int length, int rewritten);

enum class TargetCheck { Allowed, Refused, NotIp, Truncated };

// Whether the Ethernet frame may be sent. 'rewritten' is the first byte that
// sending it may change (firstByteRewritten(), server/txpacket.h): what is
// read here has to go out as it is, else Truncated. *target is the address when
// Refused, "EtherType 0x88cc" or "LLC" when NotIp, and empty otherwise
TargetCheck checkTarget(const SafetyPolicy &policy, const uchar *frame,
                        int length, int rewritten, QString *target);

#endif
