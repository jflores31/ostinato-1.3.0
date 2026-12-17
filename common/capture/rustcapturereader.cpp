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

#include "rustcapturereader.h"

// The only file that includes the header CXX generates
#include "ostcapture_ffi/lib.h"
#include "rust/cxx.h"

#include <exception>
#include <optional>

namespace ffi = ostinato::capture;

namespace OstCapture {

// The numbers of the adapter's enums are the bridge's: a change on one side
// only does not compile.
#define OST_SAME_VALUE(Enum, FfiEnum, Name)                                   \
    static_assert(quint32(Enum::Name) == quint32(ffi::FfiEnum::Name),         \
                  #Enum "::" #Name)

OST_SAME_VALUE(Format, CaptureFormat, Unknown);
OST_SAME_VALUE(Format, CaptureFormat, Pcap);
OST_SAME_VALUE(Format, CaptureFormat, PcapNg);

OST_SAME_VALUE(ErrorCode, ErrorCode, NoError);
OST_SAME_VALUE(ErrorCode, ErrorCode, Io);
OST_SAME_VALUE(ErrorCode, ErrorCode, NoMagic);
OST_SAME_VALUE(ErrorCode, ErrorCode, TruncatedFileHeader);
OST_SAME_VALUE(ErrorCode, ErrorCode, NotACapture);
OST_SAME_VALUE(ErrorCode, ErrorCode, UnsupportedVersion);
OST_SAME_VALUE(ErrorCode, ErrorCode, TruncatedPacketHeader);
OST_SAME_VALUE(ErrorCode, ErrorCode, TruncatedPacketData);
OST_SAME_VALUE(ErrorCode, ErrorCode, PacketTooLarge);
OST_SAME_VALUE(ErrorCode, ErrorCode, CapturedAboveSnapLen);
OST_SAME_VALUE(ErrorCode, ErrorCode, MalformedBlock);
OST_SAME_VALUE(ErrorCode, ErrorCode, DecompressedLimit);
OST_SAME_VALUE(ErrorCode, ErrorCode, CorruptCompressed);
OST_SAME_VALUE(ErrorCode, ErrorCode, Internal);
OST_SAME_VALUE(ErrorCode, ErrorCode, OutOfMemory);
OST_SAME_VALUE(ErrorCode, ErrorCode, InvalidExportPacket);

OST_SAME_VALUE(BatchStatus, BatchStatus, More);
OST_SAME_VALUE(BatchStatus, BatchStatus, Eof);
OST_SAME_VALUE(BatchStatus, BatchStatus, Failed);

#undef OST_SAME_VALUE

namespace {

QString toQString(const rust::String &s)
{
    return QString::fromUtf8(s.data(), qsizetype(s.size()));
}

Error internalError(const QString &message)
{
    Error e;
    e.code = ErrorCode::Internal;
    e.message = message;
    return e;
}

Error toError(const ffi::CaptureError &e)
{
    Error out;
    const quint32 code = quint32(e.code);
    out.code = code <= quint32(ErrorCode::InvalidExportPacket) ? ErrorCode(code)
                                                        : ErrorCode::Internal;
    out.message = toQString(e.message);
    out.packetIndex = e.packet_index;
    out.byteOffset = e.byte_offset;
    return out;
}

Interface toInterface(const ffi::InterfaceInfo &i)
{
    Interface out;
    out.section = i.section_index;
    out.id = i.interface_id;
    out.linkType = i.link_type;
    out.snapLen = i.snaplen;
    out.tsBase = i.ts_base;
    out.tsExponent = i.ts_exponent;
    out.tsOffsetSeconds = i.ts_offset_seconds;
    out.fcsLen = i.fcs_len;
    out.name = toQString(i.name);
    return out;
}

PacketMeta toPacketMeta(const ffi::PacketMeta &p)
{
    PacketMeta out;
    out.index = p.packet_index;
    out.section = p.section_index;
    out.interfaceId = p.interface_id;
    out.capturedLen = p.captured_len;
    out.originalLen = p.original_len;
    out.hasTimestamp = p.timestamp_present;
    out.ticks = p.ts_ticks;
    out.seconds = p.ts_seconds;
    out.nanos = p.ts_nanos;
    out.dataOffset = p.data_offset;
    return out;
}

Batch failedBatch(const Error &error)
{
    Batch b;
    b.status = BatchStatus::Failed;
    b.error = error;
    return b;
}

} // namespace
} // namespace OstCapture

using namespace OstCapture;

struct RustCaptureReader::Impl
{
    // rust::Box has no default constructor
    std::optional<rust::Box<ffi::CaptureReader>> reader;
    // Set by an exception of the bridge: the bridge is not called again
    bool bridgeFailed = false;
    Error failure;

    Error fail(const std::exception &e)
    {
        bridgeFailed = true;
        failure = internalError(QString::fromUtf8(e.what()));
        return failure;
    }
};

RustCaptureReader::RustCaptureReader() : d_(std::make_unique<Impl>()) {}

RustCaptureReader::~RustCaptureReader() = default;

bool RustCaptureReader::open(const QString &fileName, const OpenOptions &options,
                             Error &error)
{
    d_ = std::make_unique<Impl>();
    error = Error();

    try {
        if (ffi::ffi_version() != kCaptureFfiVersion) {
            d_->bridgeFailed = true;
            d_->failure = internalError(
                QStringLiteral("capture library version %1, expected %2")
                    .arg(ffi::ffi_version())
                    .arg(kCaptureFfiVersion));
            error = d_->failure;
            return false;
        }

        // rust::Str throws std::invalid_argument if it is not valid UTF-8, and
        // toUtf8() would change a lone surrogate to U+FFFD: another file
        if (!QStringView(fileName).isValidUtf16()) {
            error.code = ErrorCode::Io;
            error.message = QStringLiteral(
                "The file name has a character that cannot be converted to UTF-8");
            return false;
        }
        const QByteArray path = fileName.toUtf8();
        const ffi::OpenOptions bridgeOptions{options.maxPacketBytes,
                                             options.maxDecompressedBytes};
        d_->reader.emplace(ffi::open(
            rust::Str(path.constData(), std::size_t(path.size())), bridgeOptions));

        const ffi::CaptureInfo info = ffi::info(**d_->reader);
        if (info.error.code != ffi::ErrorCode::NoError) {
            error = toError(info.error);
            return false;
        }
        return true;
    } catch (const std::exception &e) {
        error = d_->fail(e);
        return false;
    }
}

Info RustCaptureReader::info() const
{
    Info out;
    if (d_->bridgeFailed) {
        out.error = d_->failure;
        return out;
    }
    if (!d_->reader) {
        out.error = internalError(QStringLiteral("not open"));
        return out;
    }

    try {
        const ffi::CaptureInfo i = ffi::info(**d_->reader);
        out.format = Format(quint32(i.format));
        out.gzip = i.gzip;
        out.fileSize = i.file_size;
        out.hasHeader = i.has_header;
        out.versionMajor = i.version_major;
        out.versionMinor = i.version_minor;
        out.bigEndian = i.big_endian;
        out.sections = i.section_count;
        out.interfaces = i.interface_count;
        out.packets = i.packet_count;
        out.error = toError(i.error);
    } catch (const std::exception &e) {
        out = Info();
        out.error = d_->fail(e);
    }
    return out;
}

Batch RustCaptureReader::nextBatch(quint32 maxPackets, quint32 maxBytes)
{
    if (d_->bridgeFailed)
        return failedBatch(d_->failure);
    if (!d_->reader)
        return failedBatch(internalError(QStringLiteral("not open")));

    try {
        const ffi::PacketBatch b =
            ffi::next_batch(**d_->reader, maxPackets, maxBytes);

        Batch out;
        out.status = BatchStatus(quint32(b.status));
        out.error = toError(b.error);
        out.data = QByteArray(reinterpret_cast<const char *>(b.data.data()),
                              qsizetype(b.data.size()));
        out.packets.reserve(qsizetype(b.packets.size()));
        for (const ffi::PacketMeta &p : b.packets)
            out.packets.append(toPacketMeta(p));
        out.newInterfaces.reserve(qsizetype(b.new_interfaces.size()));
        for (const ffi::InterfaceInfo &i : b.new_interfaces)
            out.newInterfaces.append(toInterface(i));
        out.fileOffset = b.file_offset;
        return out;
    } catch (const std::exception &e) {
        return failedBatch(d_->fail(e));
    }
}
