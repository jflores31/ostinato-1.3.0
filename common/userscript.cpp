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

#include <QDeadlineTimer>
#include <QRegularExpression>
#include <QStringList>
#include <QThread>

#include "quickjs.h"

//
// -------------------- UserScriptContext --------------------
//

namespace {

// Limits of one script entry (see ScriptEntry)
const int kScriptTimeLimitMs = 1000;
const int kScriptMemoryLimit = 64 * 1024 * 1024;
const int kScriptStackLimit = 256 * 1024;

// Longest frame a stream can have (StreamBase::frameLen() is a quint16)
const quint32 kMaxFrameValueSize = 65535;

QString timeLimitText()
{
    return QString("Script stopped after %1 ms (time limit)")
            .arg(kScriptTimeLimitMs);
}

QString memoryLimitText()
{
    return QString("Script stopped: out of memory (limit %1 MiB)")
            .arg(kScriptMemoryLimit / (1024 * 1024));
}

} // namespace

// Everything that belongs to one JS runtime: the engine, the objects of the
// script, its limits and the state of the entry that is running. Created,
// used and destroyed by one thread at a time, and only by the thread that
// created it (owner): another thread gets a context of its own
class UserScriptContext
{
public:
    enum class Stop { None, TimeLimit, MemoryLimit };

    explicit UserScriptContext(AbstractProtocol *protocol);
    ~UserScriptContext();
    UserScriptContext(const UserScriptContext &) = delete;
    UserScriptContext &operator=(const UserScriptContext &) = delete;

    JSRuntime *rt = nullptr;
    JSContext *ctx = nullptr;       // null if the engine could not start
    UserProtocol userProtocol;
    JSValue protocolObj = JS_UNDEFINED;     // the 'protocol' global
    QThread *owner;
    QDeadlineTimer deadline;
    int depth = 0;                  // entries into the script, see ScriptEntry
    Stop stop = Stop::None;         // why the running entry was stopped
};

namespace {

// One entry into the script: a validation, or a call at send time together
// with the conversion of its result. The outermost entry starts the time
// limit and the stack; one made while another is running (a script calls
// C++, and that calls the same script) shares them, so that it can neither
// extend the deadline nor get stack of its own
class ScriptEntry
{
public:
    explicit ScriptEntry(UserScriptContext *context) : context_(context)
    {
        if (context_->depth == 0) {
            context_->deadline = QDeadlineTimer(kScriptTimeLimitMs,
                                                Qt::PreciseTimer);
            context_->stop = UserScriptContext::Stop::None;
            JS_UpdateStackTop(context_->rt);
        }
        ++context_->depth;
    }
    ~ScriptEntry() { --context_->depth; }
    ScriptEntry(const ScriptEntry &) = delete;
    ScriptEntry &operator=(const ScriptEntry &) = delete;

private:
    UserScriptContext *context_;
};

// A JSValue that is freed exactly once, wherever the scope is left
class JsValue
{
public:
    explicit JsValue(JSContext *ctx, JSValue value = JS_UNDEFINED)
        : ctx_(ctx), value_(value) {}
    ~JsValue() { JS_FreeValue(ctx_, value_); }
    JsValue(const JsValue &) = delete;
    JsValue &operator=(const JsValue &) = delete;

    void set(JSValue value)
    {
        JS_FreeValue(ctx_, value_);
        value_ = value;
    }
    JSValue get() const { return value_; }
    bool isException() const { return JS_IsException(value_); }
    bool isUnset() const
    {
        return JS_IsUndefined(value_) || JS_IsNull(value_);
    }

private:
    JSContext *ctx_;
    JSValue value_;
};

// Called by the engine every few thousand steps: stops the script once its
// entry has used up the time
int interruptHandler(JSContext *, void *opaque)
{
    UserScriptContext *context = static_cast<UserScriptContext*>(opaque);
    if ((context->depth > 0) && context->deadline.hasExpired()) {
        context->stop = UserScriptContext::Stop::TimeLimit;
        return 1;
    }
    return 0;
}

// Drops the pending exception, for failures that are not reported
void clearException(JSContext *ctx)
{
    JS_FreeValue(ctx, JS_GetException(ctx));
}

// ToString of a value (a script can make that throw, or run for long)
bool toQString(JSContext *ctx, JSValueConst value, QString *out)
{
    size_t length = 0;
    const char *utf8 = JS_ToCStringLen(ctx, &length, value);
    if (!utf8) {
        clearException(ctx);
        return false;
    }
    *out = QString::fromUtf8(utf8, qsizetype(length));
    JS_FreeCString(ctx, utf8);
    return true;
}

bool propertyToQString(JSContext *ctx, JSValueConst object, const char *name,
                       QString *out)
{
    JsValue property(ctx, JS_GetPropertyStr(ctx, object, name));
    if (property.isException()) {
        clearException(ctx);
        return false;
    }
    return toQString(ctx, property.get(), out);
}

struct ErrorInfo
{
    QString text;
    int line = 0;
};

// Takes the exception pending in the context: its text, and the line of the
// innermost frame of its stack. Only Error objects have a stack, so a thrown
// number or string has no line (0). Runs inside the entry: converting a
// hostile object is stopped by the time limit too
ErrorInfo takeException(UserScriptContext *context)
{
    JSContext *ctx = context->ctx;
    JsValue exception(ctx, JS_GetException(ctx));
    ErrorInfo info;
    QString message;
    const bool isError = JS_IsError(exception.get());

    if (isError && propertyToQString(ctx, exception.get(), "message", &message)
            && (message == "out of memory"))
        context->stop = UserScriptContext::Stop::MemoryLimit;

    if (context->stop == UserScriptContext::Stop::None) {
        if (!toQString(ctx, exception.get(), &info.text))
            info.text = "uncaught exception";

        QString stack;
        if (isError && propertyToQString(ctx, exception.get(), "stack", &stack)) {
            const QRegularExpressionMatch match =
                QRegularExpression("userscript:(\\d+):").match(stack);
            if (match.hasMatch())
                info.line = match.captured(1).toInt();
        }
    }

    // The conversions above can have run into the limits themselves
    if (context->stop == UserScriptContext::Stop::TimeLimit)
        info.text = timeLimitText();
    else if (context->stop == UserScriptContext::Stop::MemoryLimit)
        info.text = memoryLimitText();
    if (context->stop != UserScriptContext::Stop::None)
        info.line = 0;
    return info;
}

enum class Call { Done, Unset, Failed };

// Calls protocol[name](args...) with the integers as arguments and no 'this',
// as the script was called before. The function is read from the object C++
// keeps, so a script that assigns to the global 'protocol' changes nothing.
// Failed: 'error' says why. Unset: there is no such function
Call callProtocolFunction(UserScriptContext *context, const char *name,
                          const QList<int> &args, JsValue *result,
                          QString *error)
{
    JSContext *ctx = context->ctx;
    JsValue function(ctx, JS_GetPropertyStr(ctx, context->protocolObj, name));
    if (function.isException()) {
        *error = takeException(context).text;
        return Call::Failed;
    }
    if (function.isUnset())
        return Call::Unset;

    JSValue argv[3];
    const int argc = int(qMin(args.size(), qsizetype(3)));
    for (int i = 0; i < argc; i++)
        argv[i] = JS_NewInt32(ctx, args.at(i));
    result->set(JS_Call(ctx, function.get(), JS_UNDEFINED, argc, argv));
    if (result->isException()) {
        *error = takeException(context).text;
        return Call::Failed;
    }
    return Call::Done;
}

// The bytes of the array a script returned. The array (and its length) comes
// from the script, and so do its getters: a failure is reported in 'error'
bool arrayToBytes(UserScriptContext *context, JSValueConst array,
                  QByteArray *bytes, QString *error, QString *notice)
{
    JSContext *ctx = context->ctx;
    int64_t length = 0;
    if (JS_GetLength(ctx, array, &length) < 0) {
        *error = takeException(context).text;
        return false;
    }
    if (length > int64_t(kMaxFrameValueSize)) {
        *notice = QString("returned %1 bytes, truncated to %2")
                    .arg(length).arg(kMaxFrameValueSize);
        length = kMaxFrameValueSize;
    }

    bytes->fill('\0', int(length));
    for (int i = 0; i < int(length); i++) {
        JsValue item(ctx, JS_GetPropertyUint32(ctx, array, quint32(i)));
        int32_t value = 0;
        if (item.isException() || (JS_ToInt32(ctx, &value, item.get()) < 0)) {
            *error = takeException(context).text;
            return false;
        }
        (*bytes)[i] = char(value & 0xFF);
    }
    return true;
}

//
// What the script sees as 'protocol' and 'Protocol'
//

// Magic number of a function of 'protocol', see protocolBinding()
enum Binding
{
    Reset,
    GetName,
    SetName,
    IsSizeVariable,
    SetSizeVariable,
    GetVariableCount,
    SetVariableCount,
    PayloadProtocolId,
    FrameOffset,
    FramePayloadSize,
    IsPayloadValueVariable,
    IsPayloadSizeVariable,
    PayloadVariableCount,
    HeaderCksum,
    PayloadCksum
};

struct MethodDef
{
    const char *name;
    int argCount;
    Binding binding;
};

const MethodDef kMethods[] = {
    {"reset", 0, Reset},
    {"setName", 1, SetName},
    {"isProtocolFrameSizeVariable", 0, IsSizeVariable},
    {"setProtocolFrameSizeVariable", 1, SetSizeVariable},
    {"setProtocolFrameVariableCount", 1, SetVariableCount},
    {"payloadProtocolId", 1, PayloadProtocolId},
    {"protocolFrameOffset", 1, FrameOffset},
    {"protocolFramePayloadSize", 1, FramePayloadSize},
    {"isProtocolFramePayloadValueVariable", 0, IsPayloadValueVariable},
    {"isProtocolFramePayloadSizeVariable", 0, IsPayloadSizeVariable},
    {"protocolFramePayloadVariableCount", 0, PayloadVariableCount},
    {"protocolFrameHeaderCksum", 2, HeaderCksum},
    {"protocolFramePayloadCksum", 2, PayloadCksum}};

struct PropertyDef
{
    const char *name;
    Binding getter;
    Binding setter;
};

const PropertyDef kProperties[] = {
    {"name", GetName, SetName},
    {"protocolFrameSizeVariable", IsSizeVariable, SetSizeVariable},
    {"protocolFrameVariableCount", GetVariableCount, SetVariableCount}};

struct ConstantDef
{
    const char *name;
    int value;
};

const ConstantDef kConstants[] = {
    {"ProtocolIdLlc", UserProtocol::ProtocolIdLlc},
    {"ProtocolIdEth", UserProtocol::ProtocolIdEth},
    {"ProtocolIdIp", UserProtocol::ProtocolIdIp},
    {"ProtocolIdTcpUdp", UserProtocol::ProtocolIdTcpUdp},
    {"CksumIp", UserProtocol::CksumIp},
    {"CksumIpPseudo", UserProtocol::CksumIpPseudo},
    {"CksumTcpUdp", UserProtocol::CksumTcpUdp},
    {"IncludeCksumField", UserProtocol::IncludeCksumField}};

// An argument as an integer: a missing one is undefined, which is 0, and a
// value that cannot be converted makes the call throw
bool intArgument(JSContext *ctx, int argc, JSValueConst *argv, int index,
                 int32_t *out)
{
    *out = 0;
    return (index >= argc) || (JS_ToInt32(ctx, out, argv[index]) == 0);
}

JSValue newString(JSContext *ctx, const QString &string)
{
    const QByteArray utf8 = string.toUtf8();
    return JS_NewStringLen(ctx, utf8.constData(), size_t(utf8.size()));
}

// The functions of 'protocol' and its properties. The UserProtocol comes from
// the context, never from 'this': they still work when copied to a variable
JSValue protocolBinding(JSContext *ctx, JSValueConst /*thisValue*/, int argc,
                        JSValueConst *argv, int magic)
{
    UserProtocol &protocol =
        static_cast<UserScriptContext*>(JS_GetContextOpaque(ctx))->userProtocol;
    int32_t first = 0, second = 0;

    switch (magic) {
    case Reset:
        protocol.reset();
        return JS_UNDEFINED;
    case GetName:
        return newString(ctx, protocol.name());
    case SetName:
    {
        size_t length = 0;
        const char *utf8 = JS_ToCStringLen(ctx, &length,
                                           (argc > 0) ? argv[0] : JS_UNDEFINED);
        if (!utf8)
            return JS_EXCEPTION;
        protocol.setName(QString::fromUtf8(utf8, qsizetype(length)));
        JS_FreeCString(ctx, utf8);
        return JS_UNDEFINED;
    }
    case IsSizeVariable:
        return JS_NewBool(ctx, protocol.isProtocolFrameSizeVariable());
    case SetSizeVariable:
    {
        const int variable = (argc > 0) ? JS_ToBool(ctx, argv[0]) : 0;
        if (variable < 0)
            return JS_EXCEPTION;
        protocol.setProtocolFrameSizeVariable(variable != 0);
        return JS_UNDEFINED;
    }
    case GetVariableCount:
        return JS_NewInt32(ctx, protocol.protocolFrameVariableCount());
    case SetVariableCount:
        if (!intArgument(ctx, argc, argv, 0, &first))
            return JS_EXCEPTION;
        protocol.setProtocolFrameVariableCount(first);
        return JS_UNDEFINED;
    case IsPayloadValueVariable:
        return JS_NewBool(ctx, protocol.isProtocolFramePayloadValueVariable());
    case IsPayloadSizeVariable:
        return JS_NewBool(ctx, protocol.isProtocolFramePayloadSizeVariable());
    case PayloadVariableCount:
        return JS_NewInt32(ctx, protocol.protocolFramePayloadVariableCount());
    default:
        break;
    }

    // The rest take one or two integers
    if (!intArgument(ctx, argc, argv, 0, &first)
            || !intArgument(ctx, argc, argv, 1, &second))
        return JS_EXCEPTION;
    switch (magic) {
    case PayloadProtocolId:
        return JS_NewUint32(ctx, protocol.payloadProtocolId(
                    UserProtocol::ProtocolIdType(first)));
    case FrameOffset:
        return JS_NewInt32(ctx, protocol.protocolFrameOffset(first));
    case FramePayloadSize:
        return JS_NewInt32(ctx, protocol.protocolFramePayloadSize(first));
    case HeaderCksum:
        return JS_NewUint32(ctx, protocol.protocolFrameHeaderCksum(
                    first, UserProtocol::CksumType(second)));
    case PayloadCksum:
        return JS_NewUint32(ctx, protocol.protocolFramePayloadCksum(
                    first, UserProtocol::CksumType(second)));
    default:
        return JS_UNDEFINED;
    }
}

JSValue newBinding(JSContext *ctx, const char *name, int argCount,
                   Binding binding)
{
    return JS_NewCFunctionMagic(ctx, protocolBinding, name, argCount,
                                JS_CFUNC_generic_magic, binding);
}

// Makes the objects 'protocol' (kept in protocolObj) and 'Protocol' (its
// constants) and puts them in the global object. False if the engine ran out
// of memory on the way
bool defineProtocolObjects(UserScriptContext *context)
{
    JSContext *ctx = context->ctx;
    context->protocolObj = JS_NewObject(ctx);
    JSValue constants = JS_NewObject(ctx);
    JSValue global = JS_GetGlobalObject(ctx);
    bool isOk = !JS_IsException(context->protocolObj)
                && !JS_IsException(constants) && !JS_IsException(global);

    for (const MethodDef &m : kMethods)
        isOk = isOk && (JS_DefinePropertyValueStr(ctx, context->protocolObj,
                    m.name, newBinding(ctx, m.name, m.argCount, m.binding),
                    JS_PROP_C_W_E) >= 0);
    for (const PropertyDef &p : kProperties) {
        const JSAtom atom = JS_NewAtom(ctx, p.name);
        isOk = isOk && (JS_DefinePropertyGetSet(ctx, context->protocolObj,
                    atom, newBinding(ctx, p.name, 0, p.getter),
                    newBinding(ctx, p.name, 1, p.setter),
                    JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE) >= 0);
        JS_FreeAtom(ctx, atom);
    }
    for (const ConstantDef &c : kConstants)
        isOk = isOk && (JS_DefinePropertyValueStr(ctx, constants, c.name,
                    JS_NewInt32(ctx, c.value), JS_PROP_ENUMERABLE) >= 0);

    // SetPropertyStr takes the value it is given: give it its own reference
    isOk = isOk && (JS_SetPropertyStr(ctx, global, "protocol",
                JS_DupValue(ctx, context->protocolObj)) >= 0);
    isOk = isOk && (JS_SetPropertyStr(ctx, global, "Protocol",
                JS_DupValue(ctx, constants)) >= 0);
    if (!isOk)
        clearException(ctx);
    JS_FreeValue(ctx, constants);
    JS_FreeValue(ctx, global);
    return isOk;
}

} // namespace

UserScriptContext::UserScriptContext(AbstractProtocol *protocol)
    : userProtocol(protocol), owner(QThread::currentThread())
{
    rt = JS_NewRuntime();
    if (!rt)
        return;
    JS_SetMemoryLimit(rt, kScriptMemoryLimit);
    JS_SetMaxStackSize(rt, kScriptStackLimit);
    JS_SetInterruptHandler(rt, interruptHandler, this);

    ctx = JS_NewContext(rt);
    if (!ctx)
        return;
    JS_SetContextOpaque(ctx, this);
    if (!defineProtocolObjects(this)) {
        JS_FreeValue(ctx, protocolObj);
        protocolObj = JS_UNDEFINED;
        JS_FreeContext(ctx);
        ctx = nullptr;
    }
}

UserScriptContext::~UserScriptContext()
{
    if (ctx) {
        JS_FreeValue(ctx, protocolObj);
        JS_FreeContext(ctx);
    }
    if (rt)
        JS_FreeRuntime(rt);
}

//
// -------------------- UserScriptProtocol --------------------
//

namespace {

// Calls protocol[name](args...) and converts the result to a number
Call callForNumber(UserScriptContext *context, const char *name,
                   const QList<int> &args, int32_t *number, QString *error)
{
    JsValue value(context->ctx);
    const Call outcome = callProtocolFunction(context, name, args, &value,
                                              error);
    if (outcome != Call::Done)
        return outcome;
    if (!JS_IsNumber(value.get())) {
        *error = "did not return a number";
        return Call::Failed;
    }
    if (JS_ToInt32(context->ctx, number, value.get()) < 0) {
        *error = takeException(context).text;
        return Call::Failed;
    }
    return Call::Done;
}

// What validation asks of the functions of the script, in this order
struct ValidationStep
{
    const char *name;
    bool isOptional;
    bool returnsArray;      // else a number
};

const ValidationStep kValidationSteps[] = {
    {"protocolFrameValue", false, true},
    {"protocolFrameSize", false, false},
    {"protocolFrameCksum", true, false},
    {"protocolId", true, false}};

} // namespace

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
        if (isScriptValid_) {
            ScriptEntry entry(context);
            int32_t id = 0;
            QString error;
            const Call outcome = callForNumber(context, "protocolId",
                    QList<int>() << int(type), &id, &error);

            if ((outcome == Call::Done)
                    && (context->stop == UserScriptContext::Stop::None))
                return quint32(id);
            if (outcome != Call::Unset)     // optional
                failSendTime(context, "protocolId", int(type), error);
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

            ScriptEntry entry(context);
            JsValue value(context->ctx);
            QString error, notice;
            QByteArray fv;
            Call outcome = callProtocolFunction(context, "protocolFrameValue",
                    QList<int>() << streamIndex, &value, &error);

            if (outcome == Call::Unset)
                error = "protocolFrameValue not set";
            else if (outcome == Call::Done) {
                if (!JS_IsArray(value.get())) {
                    error = "did not return an array";
                    outcome = Call::Failed;
                } else if (!arrayToBytes(context, value.get(), &fv, &error,
                                         &notice))
                    outcome = Call::Failed;
            }

            if ((outcome == Call::Done)
                    && (context->stop == UserScriptContext::Stop::None)) {
                if (!notice.isEmpty())
                    warnSendTimeFailure("protocolFrameValue", streamIndex,
                                        notice);
                return fv;
            }
            failSendTime(context, "protocolFrameValue", streamIndex, error);
            return QByteArray();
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

    ScriptEntry entry(context);
    int32_t size = 0;
    QString error;
    Call outcome = callForNumber(context, "protocolFrameSize",
            QList<int>() << streamIndex, &size, &error);
    // The place in the frame of what is behind the script comes from here
    if ((outcome == Call::Done)
            && ((size < 0) || (quint32(size) > kMaxFrameValueSize))) {
        error = QString("returned %1, not a size from 0 to %2")
                    .arg(size).arg(kMaxFrameValueSize);
        outcome = Call::Failed;
    }

    if ((outcome == Call::Done)
            && (context->stop == UserScriptContext::Stop::None))
        return size;
    failSendTime(context, "protocolFrameSize", streamIndex,
            (outcome == Call::Unset) ? QString("protocolFrameSize not set")
                                     : error);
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
        if (isScriptValid_) {
            ScriptEntry entry(context);
            int32_t cksum = 0;
            QString error;
            const Call outcome = callForNumber(context, "protocolFrameCksum",
                    QList<int>() << streamIndex << int(cksumType)
                                 << int(cksumFlags.toInt()),
                    &cksum, &error);

            if ((outcome == Call::Done)
                    && (context->stop == UserScriptContext::Stop::None))
                return quint32(cksum);
            if (outcome != Call::Unset)     // optional
                failSendTime(context, "protocolFrameCksum", streamIndex, error);
        }
    }

    return AbstractProtocol::protocolFrameCksum(
                                streamIndex, cksumType, cksumFlags);
}

void UserScriptProtocol::evaluateUserScript() const
{
    // A new context for every evaluation: the globals of an earlier program
    // do not stay, and a runtime that ran out of memory is never used again
    releaseScriptContext();
    context_ = new UserScriptContext(const_cast<UserScriptProtocol*>(this));
    validateUserScript(context_);
}

UserScriptContext* UserScriptProtocol::scriptContext() const
{
    // First use, or use from a thread other than the context's: make one in
    // this thread and evaluate the script again in it
    if (!context_ || (context_->owner != QThread::currentThread()))
        evaluateUserScript();
    return context_;
}

void UserScriptProtocol::releaseScriptContext() const
{
    // QuickJS does not care which thread frees a runtime, and nobody else
    // uses this context
    delete context_;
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

void UserScriptProtocol::failSendTime(UserScriptContext *context,
        const char *function, int streamIndex, const QString &error) const
{
    if (context->stop == UserScriptContext::Stop::None) {
        warnSendTimeFailure(function, streamIndex, error);
        return;
    }

    // A limit stopped the script. It is off until a new program is set: it
    // would take its whole time again for every packet. The first entry that
    // gets here says so (an entry nested in it gets here too)
    if (!isScriptValid_)
        return;
    isScriptValid_ = false;
    errorText_ = (context->stop == UserScriptContext::Stop::TimeLimit)
            ? timeLimitText() : memoryLimitText();
    errorLineNumber_ = 0;
    qWarning("userscript: %s(%d) failed: %s", function, streamIndex,
             qPrintable(errorText_));
}

void UserScriptProtocol::validateUserScript(UserScriptContext *context) const
{
    isScriptValid_ = false;
    errorLineNumber_ = userScriptLineCount();
    sendTimeFailureReported_ = false;
    context->userProtocol.reset();

    if (!context->ctx) {
        errorText_ = "the script engine could not be started";
        return;
    }

    // The program, and one call of each function, in a single entry
    ScriptEntry entry(context);
    JSContext *ctx = context->ctx;
    const QByteArray source = fieldData(userScript_program, FieldValue)
                                .toString().toUtf8();
    JSEvalOptions options = {JS_EVAL_OPTIONS_VERSION, JS_EVAL_TYPE_GLOBAL,
                             "userscript", 1};
    JsValue result(ctx, JS_Eval2(ctx, source.constData(),
                                 size_t(source.size()), &options));
    if (result.isException())
        goto _error_exception;

    for (const ValidationStep &step : kValidationSteps) {
        const QString property = step.name;
        JsValue function(ctx, JS_GetPropertyStr(ctx, context->protocolObj,
                                                step.name));
        if (function.isException())
            goto _error_exception;

        if (function.isUnset()) {
            if (step.isOptional)
                continue;
            errorText_ = property + QString(" not set");
            goto _error_exit;
        }

        if (!JS_IsFunction(ctx, function.get())) {
            errorText_ = property + QString(" is not a function");
            goto _error_exit;
        }

        result.set(JS_Call(ctx, function.get(), context->protocolObj, 0,
                           nullptr));
        if (result.isException())
            goto _error_exception;

        if (step.returnsArray ? !JS_IsArray(result.get())
                              : !JS_IsNumber(result.get())) {
            errorText_ = property + (step.returnsArray
                    ? QString(" does not return an array")
                    : QString(" does not return a number"));
            goto _error_exit;
        }
    }

    errorText_ = QString("");
    isScriptValid_ = true;
    return;

_error_exception:
    {
        const ErrorInfo info = takeException(context);
        errorLineNumber_ = info.line;
        errorText_ = info.text;
    }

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

void UserProtocol::setName(const QString &name)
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
