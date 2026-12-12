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

#ifndef _CAPTURE_IMPORT_H
#define _CAPTURE_IMPORT_H

#include "capturetypes.h"
#include "protocol.pb.h"

#include <QHash>
#include <QString>

#include <atomic>
#include <functional>

namespace OstCapture {

constexpr quint32 kImportBatchPackets = 1024;
constexpr quint32 kImportBatchBytes = 4 * 1024 * 1024;

// The text of the error of opening fileName, the same ones the current
// importer gives where it has one
QString openErrorText(const QString &fileName, const Info &info,
                      const Error &error);

// The text of a batch that ended with Failed: "<file>: packet <n>: <reason>"
QString batchFailedText(const QString &shortName, const Error &error);

// The checks the importers make on what the reader gives, in the order and
// with the texts of the current importer. Shared by importCapture() and
// RustPacketSource, which must give the same errors. Each check returns an
// empty text when all is well.
class PacketChecker
{
public:
    PacketChecker() = default;
    // shortName is the file name without its folder
    PacketChecker(Format format, const QString &shortName);

    // Before the packets of each batch: remembers its interfaces. Like the
    // current importer, a PCAP whose link type is not Ethernet is refused
    // before any packet, even if there are none
    QString addInterfaces(const QList<Interface> &interfaces);
    // For each packet of a batch whose data has dataSize bytes: the link type
    // of its interface (PCAPNG) and that its bytes are inside the data (the
    // reader is fuzzed, but this code does not trust it)
    QString checkPacket(const PacketMeta &packet, qsizetype dataSize) const;
    // The FCS length the capture declares for the interface of a packet, -1 if
    // it declares none or the interface is not known
    int fcsLen(const PacketMeta &packet) const;

private:
    Format format_ = Format::Unknown;
    QString shortName_;
    QHash<quint64, quint32> linkTypes_; // (section, id) -> link type
    QHash<quint64, int> fcsLens_;       // (section, id) -> FCS length
    bool pcapChecked_ = false;
};

// Reads fileName with RustCaptureReader into one HexDump stream per packet,
// with the rules of the direct path of PcapFileFormat::open() (the FCS the
// capture declares is not imported twice: capturetiming.h). False, with the
// reason in error, on failure. *stop is read after every packet: when set, the
// import ends and returns true with the streams built so far. progress(percent)
// is called once per batch that brought packets, after converting it.
bool importCapture(const QString &fileName, const OpenOptions &options,
                   OstProto::StreamConfigList &streams, QString &error,
                   const std::atomic_bool *stop,
                   const std::function<void(int)> &progress);

} // namespace OstCapture

#endif
