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

#ifndef _CAPTURE_TYPES_H
#define _CAPTURE_TYPES_H

// Qt types of the capture reader and writer contract (version 2) of
// rust/crates/ost-ffi.
// The enums have the numbers of the bridge: rustcapturereader.cpp checks them
// at compile time. Only Qt is used here, so the header needs no CXX.

#include <QByteArray>
#include <QList>
#include <QString>

namespace OstCapture {

// Version of the bridge contract this code was written for: both sides check it
constexpr quint32 kCaptureFfiVersion = 2;

enum class Format : quint32 { Unknown = 0, Pcap = 1, PcapNg = 2 };

enum class ErrorCode : quint32 {
    NoError = 0,
    Io = 1,
    NoMagic = 2,
    TruncatedFileHeader = 3,
    NotACapture = 4,
    UnsupportedVersion = 5,
    TruncatedPacketHeader = 6,
    TruncatedPacketData = 7,
    PacketTooLarge = 8,
    CapturedAboveSnapLen = 9,
    MalformedBlock = 10,
    DecompressedLimit = 11,
    CorruptCompressed = 12,
    Internal = 13, // only the C++ side makes it: a caught exception, a bad version
    OutOfMemory = 14,
    InvalidExportPacket = 15, // the writer refuses a packet or an unknown format
};

enum class BatchStatus : quint32 { More = 0, Eof = 1, Failed = 2 };

// The name of a code in the corpus .expect files ("Io", "NotACapture"...)
inline const char *errorCodeName(ErrorCode code)
{
    switch (code) {
    case ErrorCode::NoError: return "NoError";
    case ErrorCode::Io: return "Io";
    case ErrorCode::NoMagic: return "NoMagic";
    case ErrorCode::TruncatedFileHeader: return "TruncatedFileHeader";
    case ErrorCode::NotACapture: return "NotACapture";
    case ErrorCode::UnsupportedVersion: return "UnsupportedVersion";
    case ErrorCode::TruncatedPacketHeader: return "TruncatedPacketHeader";
    case ErrorCode::TruncatedPacketData: return "TruncatedPacketData";
    case ErrorCode::PacketTooLarge: return "PacketTooLarge";
    case ErrorCode::CapturedAboveSnapLen: return "CapturedAboveSnapLen";
    case ErrorCode::MalformedBlock: return "MalformedBlock";
    case ErrorCode::DecompressedLimit: return "DecompressedLimit";
    case ErrorCode::CorruptCompressed: return "CorruptCompressed";
    case ErrorCode::Internal: return "Internal";
    case ErrorCode::OutOfMemory: return "OutOfMemory";
    case ErrorCode::InvalidExportPacket: return "InvalidExportPacket";
    }
    return "Unknown";
}

struct Error
{
    ErrorCode code = ErrorCode::NoError;
    QString message;
    quint64 packetIndex = 0; // valid packets read before the error
    quint64 byteOffset = 0;  // start of the record or block, decompressed
};

struct OpenOptions
{
    quint32 maxPacketBytes = 262144;
    quint64 maxDecompressedBytes = 4294967296ULL;
};

struct Info
{
    Format format = Format::Unknown;
    bool gzip = false;
    quint64 fileSize = 0;
    bool hasHeader = false;
    quint16 versionMajor = 0;
    quint16 versionMinor = 0;
    bool bigEndian = false;
    quint32 sections = 0;
    quint32 interfaces = 0;
    quint64 packets = 0;
    Error error;
};

struct Interface
{
    quint32 section = 0;
    quint32 id = 0;
    quint32 linkType = 0;
    quint32 snapLen = 0;
    quint8 tsBase = 10;
    quint8 tsExponent = 6;
    qint64 tsOffsetSeconds = 0;
    int fcsLen = -1; // -1: not declared
    QString name;
};

struct PacketMeta
{
    quint64 index = 0; // counts from 0 in the whole file
    quint32 section = 0;
    quint32 interfaceId = 0;
    quint32 capturedLen = 0;
    quint32 originalLen = 0;
    bool hasTimestamp = false; // false for a Simple Packet Block
    quint64 ticks = 0;
    qint64 seconds = 0;
    quint32 nanos = 0;
    quint32 dataOffset = 0; // where the packet starts in Batch::data
};

struct Batch
{
    BatchStatus status = BatchStatus::Failed;
    Error error;
    QByteArray data;
    QList<PacketMeta> packets;
    QList<Interface> newInterfaces;
    quint64 fileOffset = 0;
};

} // namespace OstCapture

#endif
