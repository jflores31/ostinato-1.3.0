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

#include "framediff.h"

#include "streambase.h"

#include <QStringList>

#include <algorithm>

namespace {
const int kMaxListedPackets = 50;
const int kMaxLineChars = 300;

QString line(const QString &text)
{
    return text.left(kMaxLineChars);
}
}

QByteArray importedFrame(const OstProto::Stream &stream)
{
    StreamBase s;
    s.protoDataCopyFrom(stream);
    return importedFrame(s);
}

QByteArray importedFrame(const StreamBase &s)
{
    const int len = s.frameProtocolLength(0); // FIXME: stream index = 0
    // zeroed, and big enough for what frameValue() writes (it pads to the
    // frame length) and for the protocols
    QByteArray frame(qMax(len, int(s.frameLen(0)) - kFcsSize), '\0');
    // TODO: expand frameIndex for each stream
    s.frameValue(reinterpret_cast<uchar *>(frame.data()), int(frame.size()), 0);
    frame.resize(len);
    return frame;
}

FrameDiff compareFrames(OstCapture::PacketSource &original,
                        const OstProto::StreamConfigList &imported)
{
    FrameDiff result;
    const int nImported = imported.stream_size();
    QStringList lines;
    int nOriginal = 0;
    int listed = 0;

    QByteArray captured;
    while (original.next(captured)) {
        if (nOriginal < nImported) {
            const QByteArray frame = importedFrame(imported.stream(nOriginal));
            result.compared++;
            if (frame != captured) {
                result.differing++;
                if (listed++ < kMaxListedPackets) {
                    const auto m = std::mismatch(
                        captured.cbegin(), captured.cend(), frame.cbegin(),
                        frame.cend());
                    lines << line(
                        QStringLiteral("packet %1: %2 bytes in the capture, "
                                       "%3 imported, first difference at "
                                       "offset %4")
                            .arg(nOriginal + 1)
                            .arg(captured.size())
                            .arg(frame.size())
                            .arg(m.first - captured.cbegin()));
                }
            }
        }
        nOriginal++;
    }
    if (!original.error().isEmpty()) {
        result.details = lines.join(QLatin1Char('\n'));
        return result;
    }

    if (result.differing > lines.size())
        lines << QStringLiteral("... and %1 more")
                     .arg(result.differing - lines.size());

    const QString counts = QStringLiteral("(%1 in the capture, %2 imported)")
                               .arg(nOriginal)
                               .arg(nImported);
    if (nOriginal > nImported) {
        result.differing += nOriginal - nImported;
        lines << line(QStringLiteral("packet %1 and later: in the capture, "
                                     "not imported %2")
                          .arg(nImported + 1)
                          .arg(counts));
    } else if (nImported > nOriginal) {
        result.differing += nImported - nOriginal;
        lines << line(QStringLiteral("packet %1 and later: imported, not in "
                                     "the capture %2")
                          .arg(nOriginal + 1)
                          .arg(counts));
    }

    result.details = lines.join(QLatin1Char('\n'));
    return result;
}
