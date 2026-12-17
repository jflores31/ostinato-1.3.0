/*
Copyright (C) 2010, 2014 Srivats P.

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

#ifndef _USER_SCRIPT_H
#define _USER_SCRIPT_H

#include "abstractprotocol.h"
#include "userscript.pb.h"

class UserScriptContext;
class UserScriptProtocol;

// What user scripts reach through the global 'protocol' object (userscript.cpp
// binds these members to it); its enums are the constants of 'Protocol', e.g.
// Protocol.ProtocolIdIp
class UserProtocol
{
public:
    enum ProtocolIdType
    {
        ProtocolIdLlc = AbstractProtocol::ProtocolIdLlc,
        ProtocolIdEth = AbstractProtocol::ProtocolIdEth,
        ProtocolIdIp = AbstractProtocol::ProtocolIdIp,
        ProtocolIdTcpUdp = AbstractProtocol::ProtocolIdTcpUdp
    };

    enum CksumType
    {
        CksumIp = AbstractProtocol::CksumIp,
        CksumIpPseudo = AbstractProtocol::CksumIpPseudo,
        CksumTcpUdp = AbstractProtocol::CksumTcpUdp
    };

    enum CksumFlag
    {
        IncludeCksumField = AbstractProtocol::IncludeCksumField
    };
    Q_DECLARE_FLAGS(CksumFlags, CksumFlag);

    UserProtocol(AbstractProtocol *parent);

    void reset();

    QString name() const;
    void setName(const QString &name);

    bool isProtocolFrameSizeVariable() const;
    void setProtocolFrameSizeVariable(bool variable);
    int protocolFrameVariableCount() const;
    void setProtocolFrameVariableCount(int count);

    quint32 payloadProtocolId(UserProtocol::ProtocolIdType type) const;
    int protocolFrameOffset(int streamIndex = 0) const;
    int protocolFramePayloadSize(int streamIndex = 0) const;

    bool isProtocolFramePayloadValueVariable() const;
    bool isProtocolFramePayloadSizeVariable() const;
    int protocolFramePayloadVariableCount() const;

    // Same numeric values as AbstractProtocol::CksumType
    quint32 protocolFrameHeaderCksum(int streamIndex = 0,
        UserProtocol::CksumType cksumType = UserProtocol::CksumIp) const;
    quint32 protocolFramePayloadCksum(int streamIndex = 0,
        UserProtocol::CksumType cksumType = UserProtocol::CksumIp) const;

private:
    AbstractProtocol *parent_;

    QString name_;
    bool protocolFrameSizeVariable_;
    int protocolFrameVariableCount_;
};

class UserScriptProtocol : public AbstractProtocol
{
public:
    enum userScriptfield
    {
        // Frame Fields
        userScript_program = 0,

        userScript_fieldCount
    };

    UserScriptProtocol(StreamBase *stream, AbstractProtocol *parent = 0);
    virtual ~UserScriptProtocol();

    static AbstractProtocol* createInstance(StreamBase *stream,
        AbstractProtocol *parent = 0);
    virtual quint32 protocolNumber() const;

    virtual void protoDataCopyInto(OstProto::Protocol &protocol) const;
    virtual void protoDataCopyFrom(const OstProto::Protocol &protocol);

    virtual quint32 protocolId(ProtocolIdType type) const;

    virtual QString name() const;
    virtual QString shortName() const;

    virtual int fieldCount() const;

    virtual QVariant fieldData(int index, FieldAttrib attrib,
            int streamIndex = 0) const;
    virtual bool setFieldData(int index, const QVariant &value, 
            FieldAttrib attrib = FieldValue);

    virtual int protocolFrameSize(int streamIndex = 0) const;

    virtual bool isProtocolFrameSizeVariable() const;
    virtual int protocolFrameVariableCount() const;

    virtual quint32 protocolFrameCksum(int streamIndex = 0,
            CksumType cksumType = CksumIp, CksumFlags cksumFlags = CksumFlags()) const;

    void evaluateUserScript() const;
    bool isScriptValid() const;
    int userScriptErrorLineNumber() const;
    QString userScriptErrorText() const;

private:
    int userScriptLineCount() const;
    UserScriptContext* scriptContext() const;
    void releaseScriptContext() const;
    void validateUserScript(UserScriptContext *context) const;
    void warnSendTimeFailure(const char *function, int streamIndex,
                             const QString &error) const;
    void failSendTime(UserScriptContext *context, const char *function,
                      int streamIndex, const QString &error) const;

    OstProto::UserScript    data;

    // The JS engine, its objects and its limits are kept in a context that
    // is re-created (and the script re-evaluated) when the protocol is used
    // from another thread: drone serves each RPC client in its own thread
    mutable UserScriptContext   *context_;

    mutable bool            isScriptValid_;
    mutable int             errorLineNumber_;
    mutable QString         errorText_;
    mutable bool            sendTimeFailureReported_;
};

#endif
