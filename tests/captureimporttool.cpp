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

// Not a test (CTest does not run it): a tool that compares the two PCAP
// importers on capture files and measures them, for
// docs/next/IMPORT_COMPATIBILITY_REPORT.md. It is built in the build tree only.
//
//   captureimporttool compare <file>...
//       <name> legacy=ok|fail(<kind>) rust=ok|fail(<kind>) streams=<legacy>/<rust> differing=<n>
//   captureimporttool bench --importer legacy|rust <file>
//       importer=<x> ok=<0|1> streams=<n> elapsed_ms=<n> peak_rss_kib=<n>
//   captureimporttool bench-session <streams> <runs>
//       save_ms=<n>, then open_ms=<n> per run, then file_bytes=<n>
//
// <kind> is errorKind() of corpusdump.h; differing is compareStreamLists() when
// both importers succeed, "-" if not. In bench, elapsed_ms is only
// PcapFileFormat::open() and peak_rss_kib the peak memory of the whole process.
// bench-session saves a session of 1 port group, 1 port and <streams> HexDump
// streams of 60 to 1514 bytes with OssnFileFormat, and opens it <runs> times
// (the protobuf upgrade, OST-304, is measured with it).
#include "capture/streamlistdiff.h"
#include "corpusdump.h"
#include "hexdump.pb.h"
#include "ossnfileformat.h"
#include "ostprotolib.h"
#include "pcapfileformat.h"
#include "protocolmanager.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QTemporaryDir>

#ifdef Q_OS_WIN
#include <windows.h>
// after windows.h
#include <psapi.h>
#else
#include <sys/resource.h>
#endif

#include <cstdio>

extern ProtocolManager *OstProtocolManager;

namespace {

struct Import
{
    bool ok = false;
    QString error;
    OstProto::StreamConfigList streams;
};

Import runImport(const QString &path, bool rust)
{
    Import r;
    PcapFileFormat fmt;
    fmt.setImportOptions(
        {{"ViaPdml", false}, {"DoDiff", false}, {"UseLegacyImporter", !rust}});
    r.ok = fmt.open(path, r.streams, r.error);
    return r;
}

QString outcome(const Import &r)
{
    return r.ok ? QStringLiteral("ok")
                : QStringLiteral("fail(%1)").arg(errorKind(r.error));
}

// The peak memory of this process, in KiB (0 if the system does not say)
quint64 peakRssKiB()
{
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS counters;
    counters.cb = sizeof(counters);
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
        return 0;
    return quint64(counters.PeakWorkingSetSize) / 1024;
#else
    struct rusage usage;
    if (getrusage(RUSAGE_SELF, &usage) != 0)
        return 0;
    return quint64(usage.ru_maxrss); // KiB on Linux
#endif
}

void print(const QString &line)
{
    std::printf("%s\n", qPrintable(line));
    std::fflush(stdout);
}

int compare(const QStringList &files)
{
    for (const QString &path : files) {
        const Import legacy = runImport(path, false);
        const Import rust = runImport(path, true);
        QString differing = QStringLiteral("-");
        if (legacy.ok && rust.ok)
            differing = QString::number(
                compareStreamLists(rust.streams, legacy.streams).differing);
        print(QStringLiteral("%1 legacy=%2 rust=%3 streams=%4/%5 differing=%6")
                  .arg(QFileInfo(path).fileName(), outcome(legacy),
                       outcome(rust),
                       legacy.ok ? QString::number(legacy.streams.stream_size())
                                 : QStringLiteral("-"),
                       rust.ok ? QString::number(rust.streams.stream_size())
                               : QStringLiteral("-"),
                       differing));
    }
    return 0;
}

int bench(const QString &importer, const QString &path)
{
    QElapsedTimer timer;
    timer.start();
    const Import r = runImport(path, importer == QLatin1String("rust"));
    const qint64 elapsed = timer.elapsed();
    print(QStringLiteral("importer=%1 ok=%2 streams=%3 elapsed_ms=%4 "
                         "peak_rss_kib=%5")
              .arg(importer)
              .arg(r.ok ? 1 : 0)
              .arg(r.streams.stream_size())
              .arg(elapsed)
              .arg(peakRssKiB()));
    return r.ok ? 0 : 1;
}

int benchSession(int streams, int runs)
{
    OstProto::SessionContent session;
    OstProto::PortGroupContent *pg = session.add_port_groups();
    pg->set_server_name("bench-host");
    pg->set_server_port(7878);
    OstProto::PortContent *pc = pg->add_ports();
    pc->mutable_port_config()->mutable_port_id()->set_id(0);
    pc->mutable_port_config()->set_name("bench");
    for (int i = 0; i < streams; i++) {
        OstProto::Stream *s = pc->add_streams();
        s->mutable_stream_id()->set_id(i + 1);
        s->mutable_core()->set_name("stream" + std::to_string(i));
        s->mutable_core()->set_is_enabled(true);
        s->mutable_core()->set_ordinal(i);
        const int len = 60 + (i * 7919) % 1455; // 60..1514
        s->mutable_core()->set_frame_len(len + 4);
        OstProto::Protocol *p = s->add_protocol();
        p->mutable_protocol_id()->set_id(OstProto::Protocol::kHexDumpFieldNumber);
        OstProto::HexDump *hd = p->MutableExtension(OstProto::hexDump);
        hd->set_content(std::string(size_t(len), char('a' + i % 26)));
        hd->set_pad_until_end(false);
    }

    QTemporaryDir dir;
    if (!dir.isValid())
        return 1;
    const QString path = dir.filePath("bench.ossn");
    QString err;
    QElapsedTimer timer;
    timer.start();
    if (!OssnFileFormat().save(session, path, err)) {
        std::fprintf(stderr, "save: %s\n", qPrintable(err));
        return 1;
    }
    print(QStringLiteral("save_ms=%1").arg(timer.elapsed()));
    for (int i = 0; i < runs; i++) {
        OstProto::SessionContent opened;
        timer.restart();
        if (!OssnFileFormat().open(path, opened, err)) {
            std::fprintf(stderr, "open: %s\n", qPrintable(err));
            return 1;
        }
        print(QStringLiteral("open_ms=%1").arg(timer.elapsed()));
    }
    print(QStringLiteral("file_bytes=%1").arg(QFileInfo(path).size()));
    return 0;
}

int usage()
{
    std::fprintf(stderr,
                 "usage: captureimporttool compare <file>...\n"
                 "       captureimporttool bench --importer legacy|rust <file>\n"
                 "       captureimporttool bench-session <streams> <runs>\n");
    return 2;
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    OstProtocolManager = new ProtocolManager();
    OstProtoLib::setExternalApplicationPaths(
        findTool("OST_TEST_TSHARK", "tshark", "C:/Program Files/Wireshark"),
        findTool("OST_TEST_GZIP", "gzip", "C:/Program Files/Git/usr/bin"));

    const QStringList args = app.arguments().mid(1);
    if (args.value(0) == QLatin1String("compare") && args.size() > 1)
        return compare(args.mid(1));
    if (args.value(0) == QLatin1String("bench") && args.size() == 4
        && args.value(1) == QLatin1String("--importer")
        && (args.value(2) == QLatin1String("legacy")
            || args.value(2) == QLatin1String("rust")))
        return bench(args.value(2), args.value(3));
    if (args.value(0) == QLatin1String("bench-session") && args.size() == 3) {
        const int streams = args.value(1).toInt();
        const int runs = args.value(2).toInt();
        if (streams > 0 && runs > 0) {
            QCoreApplication::setApplicationName("Ostinato");
            app.setProperty("version", "1.3.0");
            app.setProperty("revision", "custom@");
            return benchSession(streams, runs);
        }
    }
    return usage();
}
