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

#ifndef _RUST_CAPTURE_WRITER_H
#define _RUST_CAPTURE_WRITER_H

#include "capturetypes.h"

#include <memory>

// Writes a PCAP or PCAPNG capture (Ethernet, nanosecond timestamps, big
// endian) through the Rust library (rust/crates/ost-ffi), sending the packets
// in batches. Nothing of CXX shows here: the generated header is included only
// by rustcapturewriter.cpp.
//
// Every call reports its error as a value. The first error is kept: each later
// call returns it, and nothing more is written. An exception of the bridge (a
// panic of the library, an invalid file name) becomes ErrorCode::Internal.
class RustCaptureWriter
{
public:
    RustCaptureWriter();
    // What write() has buffered and finish() has not sent is lost
    ~RustCaptureWriter();
    RustCaptureWriter(const RustCaptureWriter &) = delete;
    RustCaptureWriter &operator=(const RustCaptureWriter &) = delete;

    // Creates the file (Ethernet, link type 1); format is Pcap or PcapNg.
    // snapLen is declared in the file header and no packet may exceed it
    // (0: no limit). False, with the reason in `error`, if the file cannot be
    // created.
    bool create(const QString &fileName, OstCapture::Format format,
                quint32 snapLen, OstCapture::Error &error);
    // Buffers the packet; a batch goes to the library every 1024 packets or
    // 4 MiB. A packet the library refuses (see ErrorCode::InvalidExportPacket)
    // or a write error may be reported by a later call than the one that
    // gave the packet.
    bool write(qint64 seconds, quint32 nanos, quint32 originalLen,
               const QByteArray &data, OstCapture::Error &error);
    // Sends what is left, flushes and closes the file
    bool finish(OstCapture::Error &error);

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

#endif
