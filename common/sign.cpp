/*
Copyright (C) 2016 Srivats P.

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

#include "sign.h"

#include "../common/streambase.h"

SignProtocol::SignProtocol(StreamBase *stream, AbstractProtocol *parent)
    : AbstractProtocol(stream, parent)
{
}

SignProtocol::~SignProtocol()
{
}

AbstractProtocol* SignProtocol::createInstance(StreamBase *stream,
    AbstractProtocol *parent)
{
    return new SignProtocol(stream, parent);
}

quint32 SignProtocol::protocolNumber() const
{
    return OstProto::Protocol::kSignFieldNumber;
}

void SignProtocol::protoDataCopyInto(OstProto::Protocol &protocol) const
{
    protocol.MutableExtension(OstProto::sign)->CopyFrom(data);
    protocol.mutable_protocol_id()->set_id(protocolNumber());
}

void SignProtocol::protoDataCopyFrom(const OstProto::Protocol &protocol)
{
    if (protocol.protocol_id().id() == protocolNumber() &&
            protocol.HasExtension(OstProto::sign))
        data.MergeFrom(protocol.GetExtension(OstProto::sign));
}

QString SignProtocol::name() const
{
    return QString("Signature");
}

QString SignProtocol::shortName() const
{
    return QString("SIGN");
}

int SignProtocol::fieldCount() const
{
    return sign_fieldCount;
}

AbstractProtocol::FieldFlags SignProtocol::fieldFlags(int index) const
{
    AbstractProtocol::FieldFlags flags;

    flags = AbstractProtocol::fieldFlags(index);

    switch (index)
    {
        case sign_magic:
        case sign_tlv_tx_port:
        case sign_tlv_guid:
        case sign_tlv_ttag:
        case sign_tlv_end:
            break;

        case sign_tlv_sequence:
            if (!data.sequence_numbers())
                flags &= ~FrameField;
            break;

        default:
            qFatal("%s: unimplemented case %d in switch", Q_FUNC_INFO,
                index);
            break;
    }

    return flags;
}

QVariant SignProtocol::fieldData(int index, FieldAttrib attrib,
        int streamIndex) const
{
    switch (index)
    {
        case sign_magic:
        {
            switch(attrib)
            {
                case FieldName:
                    return QString("Magic");
                case FieldValue:
                    return kSignMagic;
                case FieldTextValue:
                    return QString("%1").arg(kSignMagic);
                case FieldFrameValue:
                {
                    QByteArray fv;
                    fv.resize(4);
                    qToBigEndian(kSignMagic, (uchar*) fv.data());
                    return fv;
                }
                default:
                    break;
            }
            break;
        }
        case sign_tlv_ttag:
        {
            switch(attrib)
            {
                case FieldName:
                    return QString("T-Tag");
                case FieldValue:
                    return 0;
                case FieldTextValue:
                    return QString("%1").arg(0);
                case FieldFrameValue:
                {
                    QByteArray fv;
                    fv.resize(2);
                    fv[0] = 0;
                    fv[1] = kTypeLenTtagPlaceholder;
                    return fv;
                }
                default:
                    break;
            }
            break;
        }
        case sign_tlv_tx_port:
        {
            switch(attrib)
            {
                case FieldName:
                    return QString("TxPort");
                case FieldValue:
                    return mpStream->portId();
                case FieldTextValue:
                    return QString("%1").arg(mpStream->portId());
                case FieldFrameValue:
                {
                    QByteArray fv;
                    fv.resize(2);
                    fv[0] = mpStream->portId() & 0xFF;
                    fv[1] = kTypeLenTxPort;
                    return fv;
                }
                default:
                    break;
            }
            break;
        }
        case sign_tlv_guid:
        {
            quint32 guid = data.stream_guid() & 0xFFFFFF;
            switch(attrib)
            {
                case FieldName:
                    return QString("Stream GUID");
                case FieldValue:
                    return guid;
                case FieldTextValue:
                    return QString("%1").arg(guid);
                case FieldFrameValue:
                {
                    QByteArray fv;
                    fv.resize(4);
                    fv[0] = (guid >> 16) & 0xff;
                    fv[1] = (guid >>  8) & 0xff;
                    fv[2] = (guid >>  0) & 0xff;
                    fv[3] = kTypeLenGuid;
                    return fv;
                }
                default:
                    break;
            }
            break;
        }
        case sign_tlv_sequence:
        {
            switch(attrib)
            {
                case FieldName:
                    return QString("Sequence");
                case FieldValue:
                    return 0;
                case FieldTextValue:
                    return QString("%1").arg(0);
                case FieldFrameValue:
                {
                    // An empty slot: drone fills it in when it sends
                    QByteArray fv(5, '\0');
                    fv[4] = char(kTypeLenSequencePlaceholder);
                    return fv;
                }
                default:
                    break;
            }
            break;
        }
        case sign_tlv_end:
        {
            switch(attrib)
            {
                case FieldName:
                    return QString("End TLV");
                case FieldValue:
                    return 0;
                case FieldTextValue:
                    return QString("NA");
                case FieldFrameValue:
                    return QByteArray(1, kTypeLenEnd);
                default:
                    break;
            }
            break;
        }
        default:
            qFatal("%s: unimplemented case %d in switch", Q_FUNC_INFO,
                index);
            break;
    }

    return AbstractProtocol::fieldData(index, attrib, streamIndex);
}

bool SignProtocol::setFieldData(int index, const QVariant &value,
        FieldAttrib attrib)
{
    bool isOk = false;

    if (attrib != FieldValue)
        goto _exit;

    switch (index)
    {
        case sign_tlv_guid:
        {
            uint guid = value.toUInt(&isOk);
            if (isOk)
                data.set_stream_guid(guid & 0xFFFFFF);
            break;
        }
        default:
            qFatal("%s: unimplemented case %d in switch", Q_FUNC_INFO,
                index);
            break;
    }

_exit:
    return isOk;
}

quint32 SignProtocol::magic()
{
    return kSignMagic;
}

// Returns true and sets *guid if the packet ends with a valid signature
// trailer (TLVs terminated by an End marker, like packetTtagId) that has a
// GUID TLV; *guid is not touched otherwise. Never reads outside
// [pkt, pkt + pktLen).
bool SignProtocol::packetGuid(const uchar *pkt, int pktLen, uint *guid)
{
    // magic (4) + TypeLen of the last TLV (1)
    if (pktLen < int(sizeof(kSignMagic)) + 1)
        return false;

    quint32 magic = qFromBigEndian<quint32>(pkt + pktLen - sizeof(kSignMagic));
    if (magic != kSignMagic)
        return false;

    // TLVs are walked backwards; the value precedes its TypeLen byte and Len
    // (3 high bits) doesn't include the TypeLen byte itself
    bool found = false;
    uint foundGuid = 0;
    int i = pktLen - int(sizeof(kSignMagic)) - 1;
    while (i >= 0) {
        const uchar t = pkt[i];
        if (t == kTypeLenEnd) {
            if (!found)
                return false; // valid trailer, but no GUID
            *guid = foundGuid;
            return true;
        }
        const int len = t >> 5;
        if (i - len < 0)
            return false; // value would start before the packet
        if (t == kTypeLenGuid && !found) {
            foundGuid = (uint(pkt[i - 3]) << 16) | (uint(pkt[i - 2]) << 8)
                        | uint(pkt[i - 1]);
            found = true;
        }
        i -= 1 + len; // move to next TLV
    }
    return false; // no End marker inside the packet
}

// Returns true and sets the outputs if the signature trailer has a GUID TLV
// and a sequence TLV (not the placeholder); touches nothing otherwise. Never
// reads outside [pkt, pkt + pktLen).
bool SignProtocol::packetSequence(const uchar *pkt, int pktLen, uint *guid,
                                  quint32 *seq, quint8 *job, quint8 *txPort)
{
    uint foundGuid;
    if (!packetGuid(pkt, pktLen, &foundGuid))
        return false;

    // The walk of packetGuid(), which has checked the TLVs up to the End
    const uchar *sequence = nullptr;
    quint8 port = 0;
    for (int i = pktLen - int(sizeof(kSignMagic)) - 1; pkt[i] != kTypeLenEnd;
            i -= 1 + (pkt[i] >> 5)) {
        if (pkt[i] == kTypeLenSequence && !sequence)
            sequence = pkt + i - 4;
        else if (pkt[i] == kTypeLenTxPort)
            port = pkt[i - 1];
    }
    if (!sequence)
        return false;

    const quint32 value = qFromBigEndian<quint32>(sequence);
    *guid = foundGuid;
    *job = quint8(value >> 24);
    *seq = value & 0xFFFFFF;
    if (txPort)
        *txPort = port;
    return true;
}

// Returns true if the packet ends with a valid signature trailer that has a
// T-Tag TLV. Always sets *guid (kInvalidGuid if there is no valid trailer or
// no GUID) and *ttagId (0 if there is no T-Tag). Never reads outside
// [pkt, pkt + pktLen).
bool SignProtocol::packetTtagId(const uchar *pkt, int pktLen, uint *ttagId, uint *guid)
{
    bool ret = false;

    *guid = kInvalidGuid;
    *ttagId = 0;

    // magic (4) + TypeLen of the last TLV (1)
    if (pktLen < int(sizeof(kSignMagic)) + 1)
        return false;

    quint32 magic = qFromBigEndian<quint32>(pkt + pktLen - sizeof(kSignMagic));
    if (magic != kSignMagic)
        return false;

    uint foundGuid = kInvalidGuid;
    uint foundTtag = 0;
    bool end = false;
    int i = pktLen - int(sizeof(kSignMagic)) - 1;
    while (i >= 0) {
        const uchar t = pkt[i];
        if (t == kTypeLenEnd) {
            end = true;
            break;
        }
        const int len = t >> 5;
        if (i - len < 0)
            break; // value would start before the packet
        if (t == kTypeLenTtag) {
            foundTtag = pkt[i - 1];
            ret = true;
        } else if (t == kTypeLenGuid) {
            foundGuid = (uint(pkt[i - 3]) << 16) | (uint(pkt[i - 2]) << 8)
                        | uint(pkt[i - 1]);
        } else if (t == kTypeLenTxPort) {
#ifdef Q_OS_WIN32
            foundTtag |= uint(pkt[i - 1]) << 8;
#endif
        }
        i -= 1 + len; // move to next TLV
    }

    if (!end)
        return false; // malformed or no End marker: not a valid trailer

    *guid = foundGuid;
    *ttagId = foundTtag;
    return ret;
}
