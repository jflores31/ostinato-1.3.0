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

#include "rustcapturewriter.h"

// With rustcapturereader.cpp, the only file that includes the header CXX generates
#include "ostcapture_ffi/lib.h"
#include "rust/cxx.h"

#include <exception>
#include <limits>
#include <optional>
#include <vector>

namespace ffi = ostinato::capture;

namespace OstCapture {

// The numbers of the adapter's enums are the bridge's (rustcapturereader.cpp
// checks the rest): a change on one side only does not compile.
static_assert(quint32(Format::Pcap) == quint32(ffi::CaptureFormat::Pcap),
              "Format::Pcap");
static_assert(quint32(Format::PcapNg) == quint32(ffi::CaptureFormat::PcapNg),
              "Format::PcapNg");
static_assert(quint32(ErrorCode::NoError) == quint32(ffi::ErrorCode::NoError),
              "ErrorCode::NoError");
static_assert(quint32(ErrorCode::Io) == quint32(ffi::ErrorCode::Io),
              "ErrorCode::Io");
static_assert(quint32(ErrorCode::InvalidExportPacket)
                  == quint32(ffi::ErrorCode::InvalidExportPacket),
              "ErrorCode::InvalidExportPacket");

namespace {

// A batch goes to the library at 1024 packets or 4 MiB
constexpr int kBatchPackets = 1024;
constexpr qsizetype kBatchBytes = 4 << 20;

// Ethernet
constexpr quint32 kLinkTypeEthernet = 1;

Error makeError(ErrorCode code, const QString &message)
{
    Error e;
    e.code = code;
    e.message = message;
    return e;
}

Error toError(const ffi::CaptureError &e)
{
    Error out;
    const quint32 code = quint32(e.code);
    out.code = code <= quint32(ErrorCode::InvalidExportPacket)
        ? ErrorCode(code)
        : ErrorCode::Internal;
    out.message = QString::fromUtf8(e.message.data(), qsizetype(e.message.size()));
    out.packetIndex = e.packet_index;
    out.byteOffset = e.byte_offset;
    return out;
}

} // namespace
} // namespace OstCapture

using namespace OstCapture;

struct RustCaptureWriter::Impl
{
    // rust::Box has no default constructor
    std::optional<rust::Box<ffi::CaptureWriter>> writer;
    std::vector<ffi::ExportPacket> packets;
    QByteArray data;
    // The first error: every later call returns it
    bool failed = false;
    Error failure;
    bool finished = false;

    bool fail(const Error &e, Error &out)
    {
        failed = true;
        failure = e;
        out = e;
        // the file is closed by any failure (a Rust writer that is alive holds
        // it open); the buffered packets are lost
        writer.reset();
        packets.clear();
        data.clear();
        return false;
    }

    // Sends the buffered packets
    bool flush(Error &error)
    {
        if (packets.empty())
            return true;
        try {
            const ffi::CaptureError e = ffi::write_batch(
                **writer,
                rust::Slice<const std::uint8_t>(
                    reinterpret_cast<const std::uint8_t *>(data.constData()),
                    std::size_t(data.size())),
                rust::Slice<const ffi::ExportPacket>(packets.data(),
                                                     packets.size()));
            packets.clear();
            data.clear();
            if (e.code != ffi::ErrorCode::NoError)
                return fail(toError(e), error);
            return true;
        } catch (const std::exception &e) {
            return fail(makeError(ErrorCode::Internal,
                                  QString::fromUtf8(e.what())),
                        error);
        }
    }
};

RustCaptureWriter::RustCaptureWriter() : d_(std::make_unique<Impl>()) {}

RustCaptureWriter::~RustCaptureWriter() = default;

bool RustCaptureWriter::create(const QString &fileName, Format format,
                               quint32 snapLen, Error &error)
{
    d_ = std::make_unique<Impl>();
    error = Error();

    try {
        if (ffi::ffi_version() != kCaptureFfiVersion) {
            return d_->fail(
                makeError(ErrorCode::Internal,
                          QStringLiteral("capture library version %1, expected %2")
                              .arg(ffi::ffi_version())
                              .arg(kCaptureFfiVersion)),
                error);
        }

        // rust::Str throws std::invalid_argument if it is not valid UTF-8, and
        // toUtf8() would change a lone surrogate to U+FFFD: another file
        if (!QStringView(fileName).isValidUtf16()) {
            return d_->fail(
                makeError(ErrorCode::Io,
                          QStringLiteral("The file name has a character that "
                                         "cannot be converted to UTF-8")),
                error);
        }
        const QByteArray path = fileName.toUtf8();
        const ffi::WriterOptions options{ffi::CaptureFormat(quint32(format)),
                                         kLinkTypeEthernet, snapLen};
        d_->writer.emplace(ffi::create_writer(
            rust::Str(path.constData(), std::size_t(path.size())), options));

        const ffi::CaptureError e = ffi::writer_error(**d_->writer);
        if (e.code != ffi::ErrorCode::NoError)
            return d_->fail(toError(e), error);
        return true;
    } catch (const std::exception &e) {
        return d_->fail(makeError(ErrorCode::Internal,
                                  QString::fromUtf8(e.what())),
                        error);
    }
}

bool RustCaptureWriter::write(qint64 seconds, quint32 nanos,
                              quint32 originalLen, const QByteArray &data,
                              Error &error)
{
    error = Error();
    if (d_->failed) {
        error = d_->failure;
        return false;
    }
    if (!d_->writer || d_->finished) {
        return d_->fail(makeError(ErrorCode::Internal,
                                  QStringLiteral("the writer is not open")),
                        error);
    }
    if (data.size() > qsizetype(std::numeric_limits<quint32>::max())) {
        return d_->fail(
            makeError(ErrorCode::InvalidExportPacket,
                      QStringLiteral("Packet of %1 bytes is too large")
                          .arg(data.size())),
            error);
    }

    d_->packets.push_back(ffi::ExportPacket{seconds, nanos,
                                            quint32(data.size()), originalLen,
                                            quint32(d_->data.size())});
    d_->data.append(data);
    if (d_->packets.size() >= std::size_t(kBatchPackets)
            || d_->data.size() >= kBatchBytes)
        return d_->flush(error);
    return true;
}

bool RustCaptureWriter::finish(Error &error)
{
    error = Error();
    if (d_->failed) {
        error = d_->failure;
        return false;
    }
    if (!d_->writer) {
        return d_->fail(makeError(ErrorCode::Internal,
                                  QStringLiteral("the writer is not open")),
                        error);
    }
    if (d_->finished)
        return true;
    if (!d_->flush(error))
        return false;

    try {
        const ffi::CaptureError e = ffi::finish_writer(**d_->writer);
        if (e.code != ffi::ErrorCode::NoError)
            return d_->fail(toError(e), error);
        d_->finished = true;
        return true;
    } catch (const std::exception &e) {
        return d_->fail(makeError(ErrorCode::Internal,
                                  QString::fromUtf8(e.what())),
                        error);
    }
}
