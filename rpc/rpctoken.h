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

#ifndef _RPC_TOKEN_H
#define _RPC_TOKEN_H

// Optional token of the RPC: drone (RpcServer/Token in drone.ini) only accepts
// the clients that send it in the version check. The token travels in clear
// text: it keeps out the clients that do not know it, nothing more.

#include <google/protobuf/descriptor.h>
#include <google/protobuf/message.h>

#include <QByteArray>
#include <QCryptographicHash>
#include <QList>
#include <QRandomGenerator>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <memory>
#include <string>

// Shortest token drone accepts, in characters
constexpr int kMinRpcTokenLength = 16;

// Note of the reply to a client that did not send the token (or sent a wrong
// one)
const char kRpcAuthFailedNote[] =
    "Authentication required: the token is missing or wrong";

// Compares two tokens in constant time: the SHA-256 of both is compared, all
// the bytes, with no early exit, so neither the content nor the length of the
// expected token leaks through the time taken. An empty token is not special
// here: what to do with one is up to the caller.
inline bool rpcTokenMatches(const QByteArray &expected, const QByteArray &given)
{
    const QByteArray a =
        QCryptographicHash::hash(expected, QCryptographicHash::Sha256);
    const QByteArray b =
        QCryptographicHash::hash(given, QCryptographicHash::Sha256);

    unsigned char diff = 0;
    const int n = qMin(a.size(), b.size());
    for (int i = 0; i < n; i++)
        diff |= static_cast<unsigned char>(a.at(i) ^ b.at(i));
    diff |= (a.size() != b.size()) ? 1 : 0;
    return diff == 0;
}

// True if 'given' matches any non-empty entry of 'expected'. It goes through
// all the entries, with no early exit. An empty list, or one with only empty
// entries, matches nothing.
inline bool rpcTokenMatchesAny(const QList<QByteArray> &expected,
                               const QByteArray &given)
{
    bool ok = false;
    for (const QByteArray &token : expected) {
        if (token.isEmpty())
            continue;
        ok |= rpcTokenMatches(token, given);
    }
    return ok;
}

// Environment variable through which the GUI gives drone a random token (an
// environment variable, not an argument: the command line shows in the process
// list)
const char kRpcTokenEnvVar[] = "OSTINATO_DRONE_TOKEN";

// A new random token: 32 bytes from the system generator, as 64 lowercase hex
// characters
inline QByteArray newRpcToken()
{
    quint32 words[8];
    QRandomGenerator::system()->fillRange(words);
    return QByteArray(reinterpret_cast<const char *>(words),
                      sizeof(words)).toHex();
}

// Returns the value of kRpcTokenEnvVar (empty if not set) and removes the
// variable from the environment of the process, so that no child process
// inherits it
inline QString takeRpcTokenEnvironment()
{
    const QString value = qEnvironmentVariable(kRpcTokenEnvVar);
    qunsetenv(kRpcTokenEnvVar);
    return value;
}

// Reads the RpcServer/Token setting. A missing or empty value means no
// authentication (token empty, true). Otherwise false and 'problem' says why:
// QSettings gives a QStringList for an INI value with an unquoted comma, and a
// short token is easy to guess.
inline bool rpcTokenFromSetting(const QVariant &value, QByteArray *token,
                                QString *problem)
{
    token->clear();

    if (value.metaType().id() == QMetaType::QStringList) {
        *problem = "contains a comma: put the whole value in double quotes";
        return false;
    }

    const QString text = value.isValid() ? value.toString() : QString();
    if (text.isEmpty())
        return true;

    if (text.size() < kMinRpcTokenLength) {
        *problem = QString("is too short: use at least %1 characters")
                       .arg(kMinRpcTokenLength);
        return false;
    }

    *token = text.toUtf8();
    return true;
}

// Reads RpcServer/Token and RpcServer/PreviousToken (empty: not set). False:
// 'problem' is the line that stops the start of drone, with no token in it
inline bool rpcTokensFromSettings(const QVariant &tokenValue,
                                  const QVariant &previousValue,
                                  QByteArray *token, QByteArray *previous,
                                  QString *problem)
{
    if (!rpcTokenFromSetting(tokenValue, token, problem)) {
        *problem = QString("RpcServer/Token %1").arg(*problem);
        return false;
    }
    if (!rpcTokenFromSetting(previousValue, previous, problem)) {
        *problem = QString("RpcServer/PreviousToken %1").arg(*problem);
        return false;
    }
    if (previous->isEmpty())
        return true;

    // A change of token that is half done
    if (token->isEmpty()) {
        *problem = "RpcServer/PreviousToken needs RpcServer/Token: it is the "
                   "token that clients may still use after a change";
        return false;
    }
    if (*previous == *token) {
        *problem = "RpcServer/PreviousToken is the same as RpcServer/Token";
        return false;
    }
    return true;
}

// DebugString() of a message with its secrets, the 'auth_token' and 'lease_id'
// fields, if it has them, replaced by "<redacted>" (so no log shows them). The
// message is not modified: the dump is taken from a copy. It looks the fields
// up by name, so the RPC library needs no knowledge of the messages.
inline std::string rpcRedactedDebugString(const google::protobuf::Message &msg)
{
    namespace pb = google::protobuf;

    const pb::Reflection *refl = msg.GetReflection();
    std::unique_ptr<pb::Message> copy;
    for (const char *name : {"auth_token", "lease_id"}) {
        const pb::FieldDescriptor *field =
            msg.GetDescriptor()->FindFieldByName(name);
        if (!field || field->cpp_type() != pb::FieldDescriptor::CPPTYPE_STRING
                || field->is_repeated() || !refl->HasField(msg, field))
            continue;
        if (!copy) {
            copy.reset(msg.New());
            copy->CopyFrom(msg);
        }
        copy->GetReflection()->SetString(copy.get(), field, "<redacted>");
    }
    return copy ? copy->DebugString() : msg.DebugString();
}

#endif
