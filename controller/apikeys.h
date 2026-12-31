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

#ifndef _CONTROLLER_API_KEYS_H
#define _CONTROLLER_API_KEYS_H

// The keys that let a client in: "ostk_" and 32 random bytes in base64url.
// The database keeps their SHA-256, never the key. Times in seconds, UTC

#include <QByteArray>
#include <QList>
#include <QString>

#include <optional>

class AuditLog;
class Store;

// Each one may do what the one before it may
enum class Role { Viewer, Operator, Admin };

struct ApiKey
{
    QString id;             // 8 hexadecimal digits, not a secret
    Role role = Role::Viewer;
    QString label;
    qint64 created = 0;
    qint64 expires = 0;
    qint64 revoked = 0;     // 0: it is not
};

inline constexpr int kKeyDays = 90;
inline constexpr int kKeyMaxDays = 3650;
inline constexpr int kKeyMaxLabel = 64;

QString roleName(Role role);
std::optional<Role> roleFromName(const QString &name);

// Writes it in 'log' and only then makes it: the key, shown this once, and its
// data in *made. Nothing, and why in *error
std::optional<QByteArray> createKey(const Store &store, AuditLog &log,
                                    Role role, const QString &label, int days,
                                    ApiKey *made, QString *error);
bool revokeKey(const Store &store, AuditLog &log, const QString &id,
               QString *error);
std::optional<QList<ApiKey>> listKeys(const Store &store, QString *error);
// Why it does not let in any more: "revoked", "expired", or nullptr
const char *whyNotValid(const ApiKey &key, qint64 now);

// The key of the Authorization headers of a request, or why not: for the log,
// never for the client
struct KeyCheck
{
    std::optional<ApiKey> key;
    const char *reason = nullptr;
    QString id;             // of a key that is there, valid or not
};

// Nothing: the database could not be read
std::optional<KeyCheck> checkKey(const Store &store,
                                 const QList<QByteArray> &authorization,
                                 qint64 now);

#endif
