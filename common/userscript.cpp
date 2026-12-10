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

#include "userscript.h"

#include <QStringList>
#include <QThread>

//
// -------------------- UserScriptContext --------------------
//

// Everything that belongs to one QJSEngine. It is created, used and
// destroyed only in the thread it lives in. Member order matters: the JS
// values and the wrapped userProtocol go before the engine is destroyed.
class UserScriptContext : public QObject
{
public:
    explicit UserScriptContext(AbstractProtocol *protocol);

    QJSEngine engine;
    UserProtocol userProtocol;
    QJSValue protocolValue;     // the 'protocol' global
    QJSValue invoker;           // see kInvokerSource
};

namespace {

// Calls protocol[name](args...) reporting any thrown value: QJSValue::call()
// returns a thrown value as if it were the result, so a thrown non-Error
// value (throw 42) could not be told apart from a returned one
const char *kInvokerSource =
    "(function (name, args) {\n"
    "    try {\n"
    "        return { ok: true,\n"
    "                 value: protocol[name].apply(undefined, args) };\n"
    "    } catch (e) {\n"
    "        return { ok: false, error: e };\n"
    "    }\n"
    "})";

// Longest frame a stream can have (StreamBase::frameLen() is a quint16)
const quint32 kMaxFrameValueSize = 65535;

// QtScript returned an invalid value for properties that were never set;
// QJSEngine returns undefined instead
bool isUnset(const QJSValue &value)
{
    return value.isUndefined() || value.isNull();
}

struct CallResult
{
    bool ok = false;
    QJSValue value;
    QString error;
};

CallResult callProtocolFunction(UserScriptContext *context, const char *name,
                                const QJSValueList &args)
{
    QJSValue jsArgs = context->engine.newArray(uint(args.size()));
    for (int i = 0; i < args.size(); i++)
        jsArgs.setProperty(quint32(i), args.at(i));

    CallResult result;
    QJSValue outcome = context->invoker.call(QJSValueList()
            << QJSValue(QString::fromLatin1(name)) << jsArgs);
    if (outcome.isError()) {    // not expected, the invoker catches all
        result.error = outcome.toString();
        return result;
    }

    result.ok = outcome.property("ok").toBool();
    if (result.ok)
        result.value = outcome.property("value");
    else
        result.error = outcome.property("error").toString();
    return result;
}

// Line of an uncaught exception: Error objects carry it; for other thrown
// values use the innermost frame of the stack trace (function:line:col:file)
int exceptionLineNumber(const QJSValue &thrown, const QStringList &stackTrace)
{
    if (thrown.isError()) {
        QJSValue line = thrown.property("lineNumber");
        if (line.isNumber())
            return line.toInt();
    }
    for (const QString &frame : stackTrace) {
        const QStringList parts = frame.split(QLatin1Char(':'));
        bool isOk = false;
        const int line = (parts.size() > 1) ? parts.at(1).toInt(&isOk) : 0;
        if (isOk && (line > 0))
            return line;
    }
    return 0;
}

} // namespace

UserScriptContext::UserScriptContext(AbstractProtocol *protocol)
    : userProtocol(protocol)
{
    // userProtocol is a member, not heap allocated - keep C++ ownership so
    // that the JS garbage collector never tries to delete it
    QJSEngine::setObjectOwnership(&userProtocol, QJSEngine::CppOwnership);
    protocolValue = engine.newQObject(&userProtocol);
    engine.globalObject().setProperty("protocol", protocolValue);
    engine.globalObject().setProperty("Protocol",
            engine.newQMetaObject(&UserProtocol::staticMetaObject));
    invoker = engine.evaluate(QString::fromLatin1(kInvokerSource));
}

//
// -------------------- UserScriptProtocol --------------------
//

UserScriptProtocol::UserScriptProtocol(StreamBase *stream, AbstractProtocol *parent)
    : AbstractProtocol(stream, parent),
        context_(nullptr)
{
    isScriptValid_ = false;
    errorLineNumber_ = 0;
    sendTimeFailureReported_ = false;
}

UserScriptProtocol::~UserScriptProtocol()
{
    releaseScriptContext();
}

AbstractProtocol* UserScriptProtocol::createInstance(StreamBase *stream,
    AbstractProtocol *parent)
{
    return new UserScriptProtocol(stream, parent);
}

quint32 UserScriptProtocol::protocolNumber() const
{
    return OstProto::Protocol::kUserScriptFieldNumber;
}

void UserScriptProtocol::protoDataCopyInto(OstProto::Protocol &protocol) const
{
    protocol.MutableExtension(OstProto::userScript)->CopyFrom(data);
    protocol.mutable_protocol_id()->set_id(protocolNumber());
}

void UserScriptProtocol::protoDataCopyFrom(const OstProto::Protocol &protocol)
{
    if (protocol.protocol_id().id() == protocolNumber() &&
            protocol.HasExtension(OstProto::userScript))
        data.MergeFrom(protocol.GetExtension(OstProto::userScript));

    evaluateUserScript();
}

QString UserScriptProtocol::name() const
{
    return QString("%1:{UserScript} [EXPERIMENTAL]").arg(
            context_ ? context_->userProtocol.name() : QString());
}

QString UserScriptProtocol::shortName() const
{
    return QString("%1:{Script} [EXPERIMENTAL]").arg(
            context_ ? context_->userProtocol.name() : QString());
}

quint32 UserScriptProtocol::protocolId(ProtocolIdType type) const
{
    if (isScriptValid_) {
        UserScriptContext *context = scriptContext();
        if (isScriptValid_
                && !isUnset(context->protocolValue.property("protocolId"))) {
            CallResult result = callProtocolFunction(context, "protocolId",
                    QJSValueList() << QJSValue(int(type)));
            if (result.ok && result.value.isNumber())
                return result.value.toUInt();
            warnSendTimeFailure("protocolId", int(type), result.ok ?
                    QString("did not return a number") : result.error);
        }
    }

    return AbstractProtocol::protocolId(type);
}

int UserScriptProtocol::fieldCount() const
{
    return userScript_fieldCount;
}

QVariant UserScriptProtocol::fieldData(int index, FieldAttrib attrib,
        int streamIndex) const
{
    switch (index)
    {
    case userScript_program:

        switch(attrib)
        {
        case FieldName:
            return QString("UserProtocol");

        case FieldValue:
        case FieldTextValue:
            return QString().fromStdString(data.program());

        case FieldFrameValue:
        {
            if (!isScriptValid_)
                return QByteArray();

            UserScriptContext *context = scriptContext();
            if (!isScriptValid_)
                return QByteArray();

            CallResult result = callProtocolFunction(context,
                    "protocolFrameValue",
                    QJSValueList() << QJSValue(streamIndex));
            if (!result.ok || !result.value.isArray()) {
                warnSendTimeFailure("protocolFrameValue", streamIndex,
                        result.ok ? QString("did not return an array")
                                  : result.error);
                return QByteArray();
            }

            // The array (and its length) comes from the user script
            quint32 length = result.value.property("length").toUInt();
            if (length > kMaxFrameValueSize) {
                warnSendTimeFailure("protocolFrameValue", streamIndex,
                        QString("returned %1 bytes, truncated to %2")
                            .arg(length).arg(kMaxFrameValueSize));
                length = kMaxFrameValueSize;
            }

            QByteArray fv(int(length), '\0');
            for (quint32 i = 0; i < length; i++)
                fv[int(i)] = char(result.value.property(i).toInt() & 0xFF);

            return fv;
        }
        default:
            break;
        }
        break;

    default:
        qFatal("%s: unimplemented case %d in switch", Q_FUNC_INFO,
            index);
        break;
    }

    return AbstractProtocol::fieldData(index, attrib, streamIndex);
}

bool UserScriptProtocol::setFieldData(int index, const QVariant &value,
        FieldAttrib attrib)
{
    bool isOk = false;

    if (attrib != FieldValue)
        goto _exit;

    switch (index)
    {
        case userScript_program:
        {
            data.set_program(value.toString().toStdString());
            evaluateUserScript();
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

int UserScriptProtocol::protocolFrameSize(int streamIndex) const
{
    if (!isScriptValid_)
        return 0;

    UserScriptContext *context = scriptContext();
    if (!isScriptValid_)
        return 0;

    CallResult result = callProtocolFunction(context, "protocolFrameSize",
            QJSValueList() << QJSValue(streamIndex));
    if (result.ok && result.value.isNumber())
        return result.value.toInt();

    warnSendTimeFailure("protocolFrameSize", streamIndex, result.ok ?
            QString("did not return a number") : result.error);
    return 0;
}

bool UserScriptProtocol::isProtocolFrameSizeVariable() const
{
    return context_ ? context_->userProtocol.isProtocolFrameSizeVariable()
                    : false;
}

int UserScriptProtocol::protocolFrameVariableCount() const
{
    return AbstractProtocol::lcmCount(
            AbstractProtocol::protocolFrameVariableCount(),
            context_ ? context_->userProtocol.protocolFrameVariableCount()
                     : 1);
}

quint32 UserScriptProtocol::protocolFrameCksum(int streamIndex,
        CksumType cksumType, CksumFlags cksumFlags) const
{
    if (isScriptValid_) {
        UserScriptContext *context = scriptContext();
        if (isScriptValid_ && !isUnset(
                    context->protocolValue.property("protocolFrameCksum"))) {
            CallResult result = callProtocolFunction(context,
                    "protocolFrameCksum", QJSValueList()
                        << QJSValue(streamIndex)
                        << QJSValue(int(cksumType))
                        << QJSValue(int(cksumFlags.toInt())));
            if (result.ok && result.value.isNumber())
                return result.value.toUInt();
            warnSendTimeFailure("protocolFrameCksum", streamIndex, result.ok ?
                    QString("did not return a number") : result.error);
        }
    }

    return AbstractProtocol::protocolFrameCksum(
                                streamIndex, cksumType, cksumFlags);
}

void UserScriptProtocol::evaluateUserScript() const
{
    if (context_ && (context_->thread() == QThread::currentThread()))
        validateUserScript(context_);
    else
        scriptContext();    // creates the context and validates the script
}

UserScriptContext* UserScriptProtocol::scriptContext() const
{
    if (context_ && (context_->thread() == QThread::currentThread()))
        return context_;

    // First use, or use from a thread other than the engine's: create a
    // context in this thread and evaluate the script again in it
    releaseScriptContext();
    context_ = new UserScriptContext(const_cast<UserScriptProtocol*>(this));
    validateUserScript(context_);
    return context_;
}

void UserScriptProtocol::releaseScriptContext() const
{
    if (!context_)
        return;

    QThread *owner = context_->thread();
    if ((owner == QThread::currentThread()) || !owner || owner->isFinished())
        delete context_;
    else
        context_->deleteLater();    // destroyed by its own thread
    context_ = nullptr;
}

void UserScriptProtocol::warnSendTimeFailure(const char *function,
        int streamIndex, const QString &error) const
{
    // Once per evaluation - a broken script would otherwise log per packet
    if (sendTimeFailureReported_)
        return;
    sendTimeFailureReported_ = true;
    qWarning("userscript: %s(%d) failed: %s", function, streamIndex,
             qPrintable(error));
}

void UserScriptProtocol::validateUserScript(UserScriptContext *context) const
{
    QJSValue        userFunction;
    QJSValue        userValue;
    QString         property;
    QStringList     stackTrace;

    isScriptValid_ = false;
    errorLineNumber_ = userScriptLineCount();
    sendTimeFailureReported_ = false;

    // Reset all properties including the dynamic ones
    context->userProtocol.reset();
    context->protocolValue.setProperty("protocolFrameValue", QJSValue());
    context->protocolValue.setProperty("protocolFrameSize", QJSValue());
    context->protocolValue.setProperty("protocolFrameCksum", QJSValue());
    context->protocolValue.setProperty("protocolId", QJSValue());

    // Only the stack trace tells an uncaught exception apart from a program
    // or function that merely returns an Error object
    userValue = context->engine.evaluate(
            fieldData(userScript_program, FieldValue).toString(),
            QString(), 1, &stackTrace);
    if (!stackTrace.isEmpty())
        goto _error_exception;

    // Validate protocolFrameValue()
    property = QString("protocolFrameValue");
    userFunction = context->protocolValue.property(property);

    qDebug("userscript property %s: isUnset:%d/isFunc:%d",
            qPrintable(property),
            isUnset(userFunction), userFunction.isCallable());

    if (isUnset(userFunction))
    {
        errorText_ = property + QString(" not set");
        goto _error_exit;
    }

    if (!userFunction.isCallable())
    {
        errorText_ = property + QString(" is not a function");
        goto _error_exit;
    }

    userValue = context->engine.evaluate(
            QString("protocol.%1()").arg(property), QString(), 1, &stackTrace);
    if (!stackTrace.isEmpty())
        goto _error_exception;

    qDebug("userscript property %s return value: isArray:%d",
            qPrintable(property), userValue.isArray());

    if (!userValue.isArray())
    {
        errorText_ = property + QString(" does not return an array");
        goto _error_exit;
    }

    // Validate protocolFrameSize()
    property = QString("protocolFrameSize");
    userFunction = context->protocolValue.property(property);

    qDebug("userscript property %s: isUnset:%d/isFunc:%d",
            qPrintable(property),
            isUnset(userFunction), userFunction.isCallable());

    if (isUnset(userFunction))
    {
        errorText_ = property + QString(" not set");
        goto _error_exit;
    }

    if (!userFunction.isCallable())
    {
        errorText_ = property + QString(" is not a function");
        goto _error_exit;
    }

    userValue = context->engine.evaluate(
            QString("protocol.%1()").arg(property), QString(), 1, &stackTrace);
    if (!stackTrace.isEmpty())
        goto _error_exception;

    qDebug("userscript property %s return value: isNumber:%d",
            qPrintable(property), userValue.isNumber());

    if (!userValue.isNumber())
    {
        errorText_ = property + QString(" does not return a number");
        goto _error_exit;
    }

    // Validate protocolFrameCksum() [optional]
    property = QString("protocolFrameCksum");
    userFunction = context->protocolValue.property(property);

    qDebug("userscript property %s: isUnset:%d/isFunc:%d",
            qPrintable(property),
            isUnset(userFunction), userFunction.isCallable());

    if (isUnset(userFunction))
        goto _skip_cksum;

    if (!userFunction.isCallable())
    {
        errorText_ = property + QString(" is not a function");
        goto _error_exit;
    }

    userValue = context->engine.evaluate(
            QString("protocol.%1()").arg(property), QString(), 1, &stackTrace);
    if (!stackTrace.isEmpty())
        goto _error_exception;

    qDebug("userscript property %s return value: isNumber:%d",
            qPrintable(property), userValue.isNumber());

    if (!userValue.isNumber())
    {
        errorText_ = property + QString(" does not return a number");
        goto _error_exit;
    }


_skip_cksum:
    // Validate protocolId() [optional]
    property = QString("protocolId");
    userFunction = context->protocolValue.property(property);

    qDebug("userscript property %s: isUnset:%d/isFunc:%d",
            qPrintable(property),
            isUnset(userFunction), userFunction.isCallable());

    if (isUnset(userFunction))
        goto _skip_protocol_id;

    if (!userFunction.isCallable())
    {
        errorText_ = property + QString(" is not a function");
        goto _error_exit;
    }

    userValue = context->engine.evaluate(
            QString("protocol.%1()").arg(property), QString(), 1, &stackTrace);
    if (!stackTrace.isEmpty())
        goto _error_exception;

    qDebug("userscript property %s return value: isNumber:%d",
            qPrintable(property), userValue.isNumber());

    if (!userValue.isNumber())
    {
        errorText_ = property + QString(" does not return a number");
        goto _error_exit;
    }


_skip_protocol_id:
    errorText_ = QString("");
    isScriptValid_ = true;
    return;

_error_exception:
    // userValue holds the thrown value
    errorLineNumber_ = exceptionLineNumber(userValue, stackTrace);
    errorText_ = userValue.toString();

_error_exit:
    context->userProtocol.reset();
    return;
}

bool UserScriptProtocol::isScriptValid() const
{
    return isScriptValid_;
}

int UserScriptProtocol::userScriptErrorLineNumber() const
{
    return errorLineNumber_;
}

QString UserScriptProtocol::userScriptErrorText() const
{
    return errorText_;
}

int UserScriptProtocol::userScriptLineCount() const
{
    return fieldData(userScript_program, FieldValue).toString().count(
            QChar('\n')) + 1;
}

//
// -------------------- UserProtocol --------------------
//

UserProtocol::UserProtocol(AbstractProtocol *parent)
    : parent_ (parent)
{
    reset();
}

void UserProtocol::reset()
{
    name_ = QString();
    protocolFrameSizeVariable_ = false;
    protocolFrameVariableCount_ = 1;
}

QString UserProtocol::name() const
{
    return name_;
}

void UserProtocol::setName(QString &name)
{
    name_ = name;
}

bool UserProtocol::isProtocolFrameSizeVariable() const
{
    return protocolFrameSizeVariable_;
}

void UserProtocol::setProtocolFrameSizeVariable(bool variable)
{
    protocolFrameSizeVariable_ = variable;
}

int UserProtocol::protocolFrameVariableCount() const
{
    return protocolFrameVariableCount_;
}

void UserProtocol::setProtocolFrameVariableCount(int count)
{
    protocolFrameVariableCount_ = count;
}

quint32 UserProtocol::payloadProtocolId(UserProtocol::ProtocolIdType type) const
{
    return parent_->payloadProtocolId(
            static_cast<AbstractProtocol::ProtocolIdType>(type));
}

int UserProtocol::protocolFrameOffset(int streamIndex) const
{
    return parent_->protocolFrameOffset(streamIndex);
}

int UserProtocol::protocolFramePayloadSize(int streamIndex) const
{
    return parent_->protocolFramePayloadSize(streamIndex);
}

bool UserProtocol::isProtocolFramePayloadValueVariable() const
{
    return parent_->isProtocolFramePayloadValueVariable();
}

bool UserProtocol::isProtocolFramePayloadSizeVariable() const
{
    return parent_->isProtocolFramePayloadSizeVariable();
}

int UserProtocol::protocolFramePayloadVariableCount() const
{
    return parent_->protocolFramePayloadVariableCount();
}

quint32 UserProtocol::protocolFrameHeaderCksum(int streamIndex,
    UserProtocol::CksumType cksumType) const
{
    return parent_->protocolFrameHeaderCksum(streamIndex,
            static_cast<AbstractProtocol::CksumType>(cksumType));
}

quint32 UserProtocol::protocolFramePayloadCksum(int streamIndex,
    UserProtocol::CksumType cksumType) const
{
    quint32 cksum;

    cksum = parent_->protocolFramePayloadCksum(streamIndex,
            static_cast<AbstractProtocol::CksumType>(cksumType));
    qDebug("UserProto:%s = %d", __FUNCTION__, cksum);
    return cksum;
}

/* vim: set shiftwidth=4 tabstop=8 softtabstop=4 expandtab: */
