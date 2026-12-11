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

#ifndef _PACKET_SOURCE_H
#define _PACKET_SOURCE_H

#include "captureimport.h"
#include "capturetypes.h"
#include "rustcapturereader.h"

#include <QByteArray>
#include <QString>

namespace OstCapture {

// Where PdmlReader gets the bytes of each packet, which tshark's PDML does not
// always carry whole
class PacketSource
{
public:
    virtual ~PacketSource() = default;

    // The captured bytes of the next packet, in file order. False at the end
    // of the capture (error() empty) or on an error (error() says why)
    virtual bool next(QByteArray &data) = 0;
    virtual QString error() const = 0;
};

// The packets of a PCAP, PCAPNG or gzip file, read by RustCaptureReader in
// batches. It gives the errors importCapture() gives for the same file.
class RustPacketSource final : public PacketSource
{
public:
    // False, with the text of the error, if the file cannot be opened or is a
    // PCAP whose link type is not Ethernet (importCapture() refuses both
    // before any packet)
    bool open(const QString &fileName, const OpenOptions &options,
              QString &error);

    bool next(QByteArray &data) override;
    QString error() const override;

private:
    RustCaptureReader reader_;
    QString shortName_;
    PacketChecker checker_;
    Batch batch_;        // the batch being read
    qsizetype index_ = 0; // its next packet
    QString error_;
};

} // namespace OstCapture

#endif
