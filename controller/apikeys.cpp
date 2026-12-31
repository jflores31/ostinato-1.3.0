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

#include "apikeys.h"

#include "auditlog.h"
#include "store.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QRandomGenerator>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

#include <algorithm>
#include <cstdio>

namespace {

constexpr char kPrefix[] = "ostk_";
constexpr qsizetype kKeyLength = 5 + 43;    // the prefix, 32 bytes in base64url
constexpr qint64 kDay = 24 * 60 * 60;

#define KEY_COLUMNS "id, role, label, created, expires, revoked"

QByteArray hashOf(const QByteArray &key)
{
    return QCryptographicHash::hash(key, QCryptographicHash::Sha256);
}

bool isKey(const QByteArray &text)
{
    return text.size() == kKeyLength && text.startsWith(kPrefix)
        && std::all_of(text.begin(), text.end(), [](char c) {
               return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
                   || (c >= '0' && c <= '9') || c == '-' || c == '_';
           });
}

// Of a row of KEY_COLUMNS; nothing if its role is not one
std::optional<ApiKey> keyOf(const QSqlQuery &query)
{
    const auto role = roleFromName(query.value(1).toString());
    if (!role)
        return std::nullopt;
    return ApiKey{query.value(0).toString(), *role,
                  query.value(2).toString(), query.value(3).toLongLong(),
                  query.value(4).toLongLong(), query.value(5).toLongLong()};
}

bool failed(const QSqlQuery &query, QString *error)
{
    *error = "controller.db: " + query.lastError().text();
    return false;
}

bool logged(AuditLog &log, const QString &event, const QJsonObject &fields,
            QString *error)
{
    QString why;
    if (log.append(event, fields, &why))
        return true;
    *error = "it cannot be written in the audit log: " + why;
    return false;
}

} // namespace

QString roleName(Role role)
{
    return role == Role::Admin ? QStringLiteral("admin")
        : role == Role::Operator ? QStringLiteral("operator")
                                 : QStringLiteral("viewer");
}

std::optional<Role> roleFromName(const QString &name)
{
    for (const Role role : {Role::Viewer, Role::Operator, Role::Admin})
        if (name == roleName(role))
            return role;
    return std::nullopt;
}

std::optional<QByteArray> createKey(const Store &store, AuditLog &log,
                                    Role role, const QString &label, int days,
                                    ApiKey *made, QString *error)
{
    if (label.isEmpty() || label.size() > kKeyMaxLabel) {
        *error = QString("the label must have 1 to %1 characters")
                     .arg(kKeyMaxLabel);
        return std::nullopt;
    }
    if (days < 1 || days > kKeyMaxDays) {
        *error = QString("a key lasts 1 to %1 days").arg(kKeyMaxDays);
        return std::nullopt;
    }

    QRandomGenerator *random = QRandomGenerator::system();
    quint32 bytes[8];
    random->fillRange(bytes);
    const QByteArray key = kPrefix
        + QByteArray(reinterpret_cast<const char *>(bytes), sizeof bytes)
              .toBase64(QByteArray::Base64UrlEncoding
                        | QByteArray::OmitTrailingEquals);
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    const ApiKey info{QString::asprintf("%08x", random->generate()), role,
                      label, now, now + days * kDay, 0};

    // First the log, then the key: none without its entry
    if (!logged(log, "key_create",
                {{"id", info.id}, {"role", roleName(role)}, {"label", label},
                 {"expires", info.expires}},
                error))
        return std::nullopt;

    QSqlQuery query(store.database());
    query.prepare("INSERT INTO keys (id, hash, role, label, created, expires) "
                  "VALUES (:id, :hash, :role, :label, :created, :expires)");
    query.bindValue(":id", info.id);
    query.bindValue(":hash", hashOf(key));
    query.bindValue(":role", roleName(role));
    query.bindValue(":label", label);
    query.bindValue(":created", info.created);
    query.bindValue(":expires", info.expires);
    if (!query.exec()) {
        failed(query, error);
        return std::nullopt;
    }
    *made = info;
    return key;
}

bool revokeKey(const Store &store, AuditLog &log, const QString &id,
               QString *error)
{
    QSqlQuery query(store.database());
    query.prepare("SELECT id FROM keys WHERE id = :id");
    query.bindValue(":id", id);
    if (!query.exec())
        return failed(query, error);
    if (!query.next()) {
        // Not said back: what was given may be a key
        *error = "no key has that id";
        return false;
    }
    query.finish();

    if (!logged(log, "key_revoke", {{"id", id}}, error))
        return false;
    query.prepare("UPDATE keys SET revoked = :now "
                  "WHERE id = :id AND revoked IS NULL");
    query.bindValue(":now", QDateTime::currentSecsSinceEpoch());
    query.bindValue(":id", id);
    return query.exec() || failed(query, error);
}

std::optional<QList<ApiKey>> listKeys(const Store &store, QString *error)
{
    QSqlQuery query(store.database());
    query.prepare("SELECT " KEY_COLUMNS " FROM keys ORDER BY created, id");
    if (!query.exec()) {
        failed(query, error);
        return std::nullopt;
    }
    QList<ApiKey> keys;
    while (query.next())
        if (const auto key = keyOf(query))
            keys.append(*key);
    return keys;
}

const char *whyNotValid(const ApiKey &key, qint64 now)
{
    return key.revoked ? "revoked"
        : key.expires <= now ? "expired" : nullptr;
}

std::optional<KeyCheck> checkKey(const Store &store,
                                 const QList<QByteArray> &authorization,
                                 qint64 now)
{
    KeyCheck check;
    check.reason = authorization.isEmpty() ? "missing" : "malformed";
    if (authorization.size() != 1)
        return check;
    const QByteArray &value = authorization.first();
    const QByteArray key = value.mid(7);
    if (value.left(7).compare("Bearer ", Qt::CaseInsensitive) != 0
            || !isKey(key))
        return check;

    QSqlQuery query(store.database());
    query.prepare("SELECT " KEY_COLUMNS " FROM keys WHERE hash = :hash");
    query.bindValue(":hash", hashOf(key));
    if (!query.exec()) {
        fprintf(stderr, "controller.db: %s\n",
                qPrintable(query.lastError().text()));
        return std::nullopt;
    }
    if (!query.next()) {
        check.reason = "unknown";
        return check;
    }
    const auto found = keyOf(query);
    if (!found)
        return std::nullopt;
    check.id = found->id;
    check.reason = whyNotValid(*found, now);
    if (!check.reason)
        check.key = found;
    return check;
}
