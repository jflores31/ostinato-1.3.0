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

#ifndef _STREAM_CHECKS_H
#define _STREAM_CHECKS_H

// What the GUI checks before it edits or sends a stream

#include "enginecapabilities.h"
#include "protocol.pb.h"

#include <QCoreApplication>
#include <QString>
#include <QStringList>

// The stream dialog would lose these without a word: it knows neither the
// length list nor the lists and repetitions of the modifiers
inline bool streamUsesEditorUnknownFeatures(const OstProto::Stream &stream)
{
    if (stream.core().len_mode() == OstProto::StreamCore::e_fl_list)
        return true;
    for (const OstProto::Protocol &protocol : stream.protocol())
        for (const OstProto::VariableField &vf : protocol.variable_field())
            if (vf.mode() == OstProto::VariableField::kList || vf.repeat() > 1)
                return true;
    return false;
}

// The name, cut short, or else the position (from 1) of a stream. A name may
// come from a file of somebody else: show it as plain text
inline QString streamLabel(const OstProto::Stream &stream, int position)
{
    constexpr int kMaxName = 40;
    QString name = QString::fromStdString(stream.core().name()).simplified();
    if (name.isEmpty())
        return QCoreApplication::translate("StreamChecks", "Stream %1")
            .arg(position);
    if (name.size() > kMaxName)
        name = name.left(kMaxName) + QStringLiteral("...");
    return QCoreApplication::translate("StreamChecks", "Stream \"%1\"")
        .arg(name);
}

inline QString editorRefusalText(const OstProto::Stream &stream, int position)
{
    return QCoreApplication::translate("StreamChecks",
            "%1 uses a length list, a value list or a repetition, which this "
            "editor cannot change. Change it in the scenario or the file it "
            "came from.")
        .arg(streamLabel(stream, position));
}

// One line for each of the first issues of refusedStreams(), which are about
// these streams
inline QString refusedApplyText(const OstProto::StreamConfigList &streams,
                                const QList<ValidationIssue> &issues)
{
    constexpr int kMaxReasons = 10;
    QStringList lines;
    for (const ValidationIssue &issue : issues.mid(0, kMaxReasons)) {
        // "stream[i].x"
        const int i = issue.field.section('[', 1).section(']', 0, 0).toInt();
        lines << streamLabel(streams.stream(i), i + 1) + ": " + issue.reason;
    }
    if (issues.size() > kMaxReasons)
        lines << QCoreApplication::translate("StreamChecks", "and %1 more")
                     .arg(issues.size() - kMaxReasons);
    return lines.join('\n');
}

#endif
