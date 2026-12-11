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

#include "captureimport.h"

#include "capturetiming.h"
#include "hexdump.pb.h"
#include "rustcapturereader.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QHash>

#include <optional>

namespace OstCapture {

namespace {

const quint32 kDltEthernet = 1;

QString tr(const char *text)
{
    return QCoreApplication::translate("PcapFileFormat", text);
}

// The same texts the current importer gives where it has one
QString openErrorText(const QString &fileName, const Info &info,
                      const Error &error)
{
    switch (error.code) {
    case ErrorCode::Io:
        return tr("Unable to open file: %1").arg(fileName);
    case ErrorCode::NoMagic:
        return tr("Unable to read magic from %1").arg(fileName);
    case ErrorCode::TruncatedFileHeader:
        return tr("%1 is too short").arg(fileName);
    case ErrorCode::NotACapture:
        return tr("%1 is not a valid PCAP or PCAPNG file").arg(fileName);
    case ErrorCode::UnsupportedVersion:
        return tr("%1 is in %2 version %3.%4 format which is not supported "
                  "- Sorry!")
            .arg(fileName)
            .arg(info.format == Format::PcapNg ? QStringLiteral("PCAPNG")
                                               : QStringLiteral("PCAP"))
            .arg(info.versionMajor)
            .arg(info.versionMinor);
    default:
        return QStringLiteral("%1: %2").arg(fileName, error.message);
    }
}

quint64 interfaceKey(quint32 section, quint32 id)
{
    return (quint64(section) << 32) | id;
}

} // namespace

bool importCapture(const QString &fileName, const OpenOptions &options,
                   OstProto::StreamConfigList &streams, QString &error,
                   const bool *stop, const std::function<void(int)> &progress)
{
    const QString shortName = QFileInfo(fileName).fileName();

    RustCaptureReader reader;
    Error openError;
    if (!reader.open(fileName, options, openError)) {
        error = openErrorText(fileName, reader.info(), openError);
        return false;
    }
    const Info info = reader.info();

    QHash<quint64, quint32> linkTypes; // (section, id) -> link type, PCAPNG
    bool pcapChecked = false;
    std::optional<PacketMeta> prevPacket;
    OstProto::Stream *prevStream = nullptr;
    quint32 streamId = 1;

    for (;;) {
        const Batch batch =
            reader.nextBatch(kImportBatchPackets, kImportBatchBytes);

        for (const Interface &i : batch.newInterfaces)
            linkTypes.insert(interfaceKey(i.section, i.id), i.linkType);

        // Like the current importer, the link type of a PCAP is checked before
        // any packet, even if there are none
        if (info.format == Format::Pcap && !pcapChecked
                && !batch.newInterfaces.isEmpty()) {
            pcapChecked = true;
            const quint32 linkType = batch.newInterfaces.first().linkType;
            if (linkType != kDltEthernet) {
                error = tr("%1 has non-ethernet encapsulation (%2) which is "
                           "not supported - Sorry!")
                            .arg(shortName)
                            .arg(linkType);
                return false;
            }
        }

        for (const PacketMeta &p : batch.packets) {
            if (info.format == Format::PcapNg) {
                const auto it =
                    linkTypes.constFind(interfaceKey(p.section, p.interfaceId));
                if (it != linkTypes.constEnd() && it.value() != kDltEthernet) {
                    error = tr("%1: packet %2 has link type %3, which is not "
                               "supported (only Ethernet, 1)")
                                .arg(shortName)
                                .arg(p.index + 1)
                                .arg(it.value());
                    return false;
                }
            }

            // the reader is fuzzed, but this code does not trust it
            if (quint64(p.dataOffset) + p.capturedLen
                    > quint64(batch.data.size())) {
                error = tr("%1: internal error in the capture data")
                            .arg(shortName);
                return false;
            }

            OstProto::Stream *stream = streams.add_stream();
            OstProto::Protocol *proto = stream->add_protocol();
            OstProto::HexDump *hexDump =
                proto->MutableExtension(OstProto::hexDump);

            proto->mutable_protocol_id()->set_id(
                OstProto::Protocol::kHexDumpFieldNumber);
            hexDump->set_content(batch.data.constData() + p.dataOffset,
                                 p.capturedLen);
            hexDump->set_pad_until_end(false);

            stream->mutable_stream_id()->set_id(streamId++);
            stream->mutable_core()->set_is_enabled(true);
            stream->mutable_core()->set_frame_len(
                importedFrameLen(p.capturedLen));
            stream->mutable_control()->set_num_packets(1);

            if (prevPacket) {
                if (const std::optional<double> rate =
                            packetRate(*prevPacket, p))
                    stream->mutable_control()->set_packets_per_sec(*rate);
            }
            // The previous stream takes the rate to the next packet; the last
            // one keeps its own, the rate of the packet before it
            if (prevStream)
                prevStream->mutable_control()->CopyFrom(stream->control());

            prevPacket = p;
            prevStream = stream;

            if (stop && *stop)
                return true;
        }

        if (batch.status == BatchStatus::Failed) {
            error = QStringLiteral("%1: packet %2: %3")
                        .arg(shortName)
                        .arg(batch.error.packetIndex + 1)
                        .arg(batch.error.message);
            return false;
        }

        if (!batch.packets.isEmpty() && progress) {
            const int percent = info.fileSize == 0
                ? 0
                : int(qMin<quint64>(batch.fileOffset * 100 / info.fileSize,
                                    100));
            progress(percent);
            if (stop && *stop)
                return true;
        }

        if (batch.status == BatchStatus::Eof)
            return true;
    }
}

} // namespace OstCapture
