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

#include "packetsource.h"

#include <QFileInfo>

namespace OstCapture {

bool RustPacketSource::open(const QString &fileName,
                            const OpenOptions &options, QString &error)
{
    shortName_ = QFileInfo(fileName).fileName();

    Error openError;
    if (!reader_.open(fileName, options, openError)) {
        error = openErrorText(fileName, reader_.info(), openError);
        return false;
    }

    checker_ = PacketChecker(reader_.info().format, shortName_);
    batch_ = reader_.nextBatch(kImportBatchPackets, kImportBatchBytes);
    index_ = 0;
    error_ = checker_.addInterfaces(batch_.newInterfaces);
    if (!error_.isEmpty()) {
        error = error_;
        return false;
    }
    return true;
}

bool RustPacketSource::next(QByteArray &data)
{
    // the same order as importCapture(): the packets of a batch, then its
    // failure, then the next batch
    for (;;) {
        if (!error_.isEmpty())
            return false;

        if (index_ < batch_.packets.size()) {
            const PacketMeta &p = batch_.packets.at(index_++);
            error_ = checker_.checkPacket(p, batch_.data.size());
            if (!error_.isEmpty())
                return false;
            data = QByteArray(batch_.data.constData() + p.dataOffset,
                              qsizetype(p.capturedLen));
            return true;
        }

        if (batch_.status == BatchStatus::Failed) {
            error_ = batchFailedText(shortName_, batch_.error);
            return false;
        }
        if (batch_.status == BatchStatus::Eof)
            return false;

        batch_ = reader_.nextBatch(kImportBatchPackets, kImportBatchBytes);
        index_ = 0;
        error_ = checker_.addInterfaces(batch_.newInterfaces);
    }
}

QString RustPacketSource::error() const
{
    return error_;
}

} // namespace OstCapture
