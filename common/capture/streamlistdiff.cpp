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

#include "streamlistdiff.h"

#include <google/protobuf/util/message_differencer.h>

#include <QStringList>

#include <string>

namespace {
const int kMaxListedStreams = 50;
// MessageDifferencer prints the whole escaped bytes of a changed hexDump content
// (about 2 MB for a 256 KiB packet): the difference text of a stream is cut
const int kMaxDifferenceChars = 300;
}

StreamListDiff compareStreamLists(const OstProto::StreamConfigList &rust,
                                  const OstProto::StreamConfigList &legacy)
{
    using google::protobuf::util::MessageDifferencer;

    StreamListDiff result;
    const int nRust = rust.stream_size();
    const int nLegacy = legacy.stream_size();
    result.compared = qMax(nRust, nLegacy);

    QStringList lines;
    for (int i = 0; i < result.compared; i++) {
        QString what;
        if (i >= nLegacy) {
            what = QStringLiteral("only the Rust importer has it");
        } else if (i >= nRust) {
            what = QStringLiteral("only the current importer has it");
        } else {
            std::string report;
            MessageDifferencer differencer;
            differencer.ReportDifferencesToString(&report);
            if (differencer.Compare(rust.stream(i), legacy.stream(i)))
                continue;
            what = QString::fromStdString(report)
                       .trimmed()
                       .replace(QLatin1Char('\n'), QStringLiteral("; "));
            if (what.size() > kMaxDifferenceChars)
                what = what.left(kMaxDifferenceChars) + QStringLiteral("...");
        }

        result.differing++;
        if (lines.size() < kMaxListedStreams)
            lines << QStringLiteral("stream %1: %2").arg(i + 1).arg(what);
    }

    if (result.differing > lines.size())
        lines << QStringLiteral("... and %1 more")
                     .arg(result.differing - lines.size());
    result.details = lines.join(QLatin1Char('\n'));
    return result;
}
