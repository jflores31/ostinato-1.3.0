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

// Text dump of what PcapFileFormat::open() made of a capture file: the result,
// the kind of error and one line per stream. tst_capturecorpus compares it with
// the references in tests/corpus/legacy; later tests reuse it to compare other
// readers with the current importer (and tests/captureimporttool.cpp, which
// shares findTool() and errorKind()).
#ifndef CORPUSDUMP_H
#define CORPUSDUMP_H

#include "hexdump.pb.h"
#include "protocol.pb.h"

#include <QFileInfo>
#include <QStandardPaths>
#include <QString>

// The path of a tool: the environment variable if it names a file, then the
// PATH, then the usual install folder on Windows (empty if none has it)
inline QString findTool(const char *envVar, const QString &name,
                        const QString &windowsDir)
{
    const QString fromEnv = qEnvironmentVariable(envVar);
    if (!fromEnv.isEmpty() && QFileInfo::exists(fromEnv))
        return fromEnv;
    QString path = QStandardPaths::findExecutable(name);
    if (path.isEmpty())
        path = QStandardPaths::findExecutable(name, {windowsDir});
    return path;
}

// FNV-1a 64 bits, the hash of the packet bytes in the .expect files
inline quint64 fnv1a64(const char *data, qsizetype size)
{
    quint64 h = 0xcbf29ce484222325ULL;
    for (qsizetype i = 0; i < size; i++) {
        h ^= quint8(data[i]);
        h *= 0x100000001b3ULL;
    }
    return h;
}

// Category of an import error message: its text may change, the category is
// what the references record. The first match of the list wins.
inline QString errorKind(const QString &error)
{
    if (error.isEmpty())
        return QStringLiteral("none");

    struct Kind
    {
        const char *needle;
        const char *kind;
    };
    static const Kind kinds[] = {
        {"Unable to open file", "open"},
        {"Unable to read magic", "magic"},
        {"is too short", "too-short"},
        {"is not a valid PCAP", "not-capture"},
        {"PCAP version", "version"},
        {"encapsulation", "link-type"},
        {"link type", "link-type"},
        {"Truncated packet header", "packet-header"},
        {"Truncated packet data", "packet-data"},
        {"exceeds the maximum", "too-large"},
        {"snapshot length", "above-snaplen"},
        // texts of the Rust importer: before "gzip", the first is about gzip
        {"Corrupt gzip data", "corrupt-compressed"},
        {"Decompressed data exceeds", "decompressed-limit"},
        {"Out of memory", "out-of-memory"},
        {"gzip", "tool-missing"},
        {"tshark", "tool-missing"},
        {"awk", "tool-missing"},
        {"Unable to convert", "tool-missing"},
    };
    for (const Kind &k : kinds) {
        if (error.contains(QLatin1String(k.needle), Qt::CaseSensitive))
            return QLatin1String(k.kind);
    }
    return QStringLiteral("other");
}

inline QString dumpImport(bool ok, const QString &error,
                          const OstProto::StreamConfigList &streams)
{
    QString out;
    out += QStringLiteral("result %1\n").arg(ok ? "ok" : "fail");
    out += QStringLiteral("error-kind %1\n").arg(errorKind(error));
    if (!ok)
        return out;

    for (int i = 0; i < streams.stream_size(); i++) {
        const OstProto::Stream &s = streams.stream(i);
        const std::string &content =
            s.protocol(0).GetExtension(OstProto::hexDump).content();
        const QString pps = s.control().has_packets_per_sec()
            ? QString::asprintf("%.17g", s.control().packets_per_sec())
            : QStringLiteral("none");
        out += QStringLiteral("stream %1 enabled=%2 frame_len=%3 "
                              "num_packets=%4 pps=%5 fnv=%6\n")
                   .arg(s.stream_id().id())
                   .arg(s.core().is_enabled() ? 1 : 0)
                   .arg(s.core().frame_len())
                   .arg(s.control().num_packets())
                   .arg(pps)
                   .arg(fnv1a64(content.data(), qsizetype(content.size())),
                        16, 16, QLatin1Char('0'));
    }
    return out;
}

#endif
