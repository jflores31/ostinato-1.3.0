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

#ifndef _RUST_CAPTURE_READER_H
#define _RUST_CAPTURE_READER_H

#include "capturetypes.h"

#include <memory>

// Reads a PCAP or PCAPNG capture (plain or gzip) through the Rust library
// (rust/crates/ost-ffi), in batches of packets. Nothing of CXX shows here: the
// generated header is included only by rustcapturereader.cpp.
//
// Errors of the capture are values (Error, Batch::status). Any exception of the
// bridge (a panic of the library, an invalid file name) becomes
// ErrorCode::Internal, and the reader does not call the bridge again: nextBatch()
// keeps returning that same failure.
class RustCaptureReader
{
public:
    // Version of the bridge contract this code was written for
    static constexpr quint32 kFfiVersion = 1;

    RustCaptureReader();
    ~RustCaptureReader();
    RustCaptureReader(const RustCaptureReader &) = delete;
    RustCaptureReader &operator=(const RustCaptureReader &) = delete;

    // False, with the reason in `error`, if the file cannot be opened or its
    // header is bad. Even then info() and nextBatch() work (nextBatch() fails
    // with that same error) unless the bridge itself failed.
    bool open(const QString &fileName, const OstCapture::OpenOptions &options,
              OstCapture::Error &error);
    OstCapture::Info info() const;
    // At most maxPackets packets and about maxBytes of data (the library clamps both)
    OstCapture::Batch nextBatch(quint32 maxPackets, quint32 maxBytes);

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

#endif
