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

#include <QString>

#include <functional>

namespace OstCapture {

constexpr quint32 kImportBatchPackets = 1024;
constexpr quint32 kImportBatchBytes = 4 * 1024 * 1024;

// Reads fileName with RustCaptureReader into one HexDump stream per packet,
// with the rules of the direct path of PcapFileFormat::open(). False, with the
// reason in error, on failure. *stop is read after every packet: when set, the
// import ends and returns true with the streams built so far. progress(percent)
// is called once per batch that brought packets, after converting it.
bool importCapture(const QString &fileName, const OpenOptions &options,
                   OstProto::StreamConfigList &streams, QString &error,
                   const bool *stop, const std::function<void(int)> &progress);

} // namespace OstCapture

#endif
