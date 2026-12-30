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

#include "store.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <optional>
#endif

namespace {

#ifdef Q_OS_WIN
constexpr DWORD kUserBytes = sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE;

// The user of this process, written in 'buffer'; nullptr if it cannot be told
PSID userSid(unsigned char (&buffer)[kUserBytes])
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return nullptr;
    DWORD size = 0;
    const bool known =
        GetTokenInformation(token, TokenUser, buffer, kUserBytes, &size);
    CloseHandle(token);
    return known ? reinterpret_cast<TOKEN_USER *>(buffer)->User.Sid : nullptr;
}

// The user, the administrators or the system
bool isOurs(PSID sid, PSID user)
{
    return EqualSid(sid, user)
        || IsWellKnownSid(sid, WinBuiltinAdministratorsSid)
        || IsWellKnownSid(sid, WinLocalSystemSid);
}

// The SID an entry gives access to; nullptr if it denies; nothing if it is of
// a type that is not known
std::optional<PSID> allowedBy(void *entry)
{
    switch (static_cast<const ACE_HEADER *>(entry)->AceType) {
    case ACCESS_DENIED_ACE_TYPE:
    case ACCESS_DENIED_OBJECT_ACE_TYPE:
    case ACCESS_DENIED_CALLBACK_ACE_TYPE:
    case ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE:
        return nullptr;
    case ACCESS_ALLOWED_ACE_TYPE:
    case ACCESS_ALLOWED_CALLBACK_ACE_TYPE:
        return &static_cast<ACCESS_ALLOWED_ACE *>(entry)->SidStart;
    case ACCESS_ALLOWED_OBJECT_ACE_TYPE:
    case ACCESS_ALLOWED_CALLBACK_OBJECT_ACE_TYPE: {
        // The SID comes after the GUIDs the entry has
        auto *object = static_cast<ACCESS_ALLOWED_OBJECT_ACE *>(entry);
        auto *sid = reinterpret_cast<unsigned char *>(&object->ObjectType);
        if (object->Flags & ACE_OBJECT_TYPE_PRESENT)
            sid += sizeof(GUID);
        if (object->Flags & ACE_INHERITED_OBJECT_TYPE_PRESENT)
            sid += sizeof(GUID);
        return sid;
    }
    default:
        return std::nullopt;
    }
}

bool onlyOurs(PSID owner, PACL list, PSID user)
{
    // With no list everyone has access
    if (!owner || !list || !isOurs(owner, user))
        return false;
    for (DWORD i = 0; i < list->AceCount; ++i) {
        void *entry = nullptr;
        if (!GetAce(list, i, &entry))
            return false;
        const std::optional<PSID> sid = allowedBy(entry);
        if (!sid)
            return false;
        // CREATOR OWNER and OWNER RIGHTS are the owner, not somebody else
        if (*sid && !isOurs(*sid, user)
                && !IsWellKnownSid(*sid, WinCreatorOwnerSid)
                && !IsWellKnownSid(*sid, WinCreatorOwnerRightsSid))
            return false;
    }
    return true;
}

// Whether nobody else owns or may reach a file or folder; false too if it
// cannot be read. Of the handle: what a link leads to, not the link
bool keptFromOthers(const QString &path)
{
    alignas(TOKEN_USER) unsigned char buffer[kUserBytes];
    const PSID user = userSid(buffer);
    if (!user)
        return false;
    const HANDLE handle = CreateFileW(
        reinterpret_cast<const wchar_t *>(
            QDir::toNativeSeparators(path).utf16()),
        READ_CONTROL,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    PSID owner = nullptr;
    PACL list = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    const bool read = GetSecurityInfo(handle, SE_FILE_OBJECT,
        OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner,
        nullptr, &list, nullptr, &descriptor) == ERROR_SUCCESS;
    CloseHandle(handle);
    if (!read)
        return false;
    const bool kept = onlyOurs(owner, list, user);
    LocalFree(descriptor);
    return kept;
}

// A folder with only the user in its list, and what is made inside inherits it.
// Not with Qt's permissions: they still let Everyone read its attributes
bool makePrivateFolder(const QString &folder)
{
    alignas(TOKEN_USER) unsigned char user[kUserBytes];
    const PSID userId = userSid(user);
    LPWSTR sid = nullptr;
    if (!userId || !ConvertSidToStringSidW(userId, &sid))
        return false;
    // P: nothing of the parent. OICI: for its files and folders too. FA: all
    const QString list =
        "D:P(A;OICI;FA;;;" + QString::fromWCharArray(sid) + ")";
    LocalFree(sid);

    SECURITY_ATTRIBUTES attributes{sizeof attributes, nullptr, FALSE};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            reinterpret_cast<const wchar_t *>(list.utf16()), SDDL_REVISION_1,
            &attributes.lpSecurityDescriptor, nullptr))
        return false;
    const bool made = CreateDirectoryW(
        reinterpret_cast<const wchar_t *>(
            QDir::toNativeSeparators(folder).utf16()),
        &attributes);
    LocalFree(attributes.lpSecurityDescriptor);
    return made;
}
#else
bool makePrivateFolder(const QString &folder)
{
    return QDir().mkdir(folder, QFile::ReadOwner | QFile::WriteOwner
                                    | QFile::ExeOwner);
}
#endif

// Tables may be added to it until the first release
constexpr int kSchemaVersion = 1;

const char *const kTables[] = {
    "CREATE TABLE IF NOT EXISTS meta "
    "(name TEXT PRIMARY KEY, value TEXT NOT NULL)",
    "CREATE TABLE IF NOT EXISTS keys (id TEXT PRIMARY KEY, "
    "hash BLOB NOT NULL UNIQUE, role TEXT NOT NULL, label TEXT NOT NULL, "
    "created INTEGER NOT NULL, expires INTEGER NOT NULL, revoked INTEGER)",
    // Empty token: the drone takes none; empty pin: no TLS
    "CREATE TABLE IF NOT EXISTS agents (id TEXT PRIMARY KEY, "
    "address TEXT NOT NULL UNIQUE, token TEXT NOT NULL, pin TEXT NOT NULL, "
    "created INTEGER NOT NULL)",
    // state: 'draft', 'running' or how it ended; the phase of one that runs is
    // in memory. options, issues, warnings, files and targets (its ports, for
    // the log) are JSON; asked is what the request said, to compare a repeated
    // one; bytes is that of its files
    "CREATE TABLE IF NOT EXISTS jobs (id TEXT PRIMARY KEY, "
    "created INTEGER NOT NULL, created_by TEXT NOT NULL, state TEXT NOT NULL, "
    "sha256 TEXT NOT NULL, options TEXT NOT NULL, asked TEXT NOT NULL, "
    "targets TEXT NOT NULL, issues TEXT NOT NULL, warnings TEXT NOT NULL, "
    "files TEXT NOT NULL, bytes INTEGER NOT NULL, idempotency_key TEXT, "
    "started INTEGER, started_by TEXT, ended INTEGER, "
    "stop_requested INTEGER NOT NULL DEFAULT 0, error TEXT, "
    "UNIQUE (created_by, idempotency_key))",
};

} // namespace

Store::~Store()
{
    if (!connection_.isEmpty())
        QSqlDatabase::removeDatabase(connection_);
}

QSqlDatabase Store::database() const
{
    return QSqlDatabase::database(connection_);
}

bool Store::open(const QString &folder, QString *error)
{
    const auto failed = [&folder, error](const QString &why) {
        *error = QDir::toNativeSeparators(folder) + ": " + why;
        return false;
    };
    const QString path = folder + "/controller.db";
    folder_ = folder;

    const QFileInfo info(folder);
    if (info.exists()) {
        if (!info.isDir())
            return failed("it is not a folder");
    } else if (!QDir().mkpath(info.path())
               || (!makePrivateFolder(folder) && !QFileInfo(folder).isDir())) {
        return failed("the folder cannot be made");
    }
    // Looked at even if it was not there: another may have made it meanwhile
#ifdef Q_OS_WIN
    if (!keptFromOthers(folder)
            || (QFile::exists(path) && !keptFromOthers(path)))
        return failed("others have access to the folder or to controller.db: "
                      "let the Controller make the folder, or remove the "
                      "others from its permissions");
#else
    if (QFileInfo(folder).permissions() & (QFile::ReadGroup | QFile::WriteGroup
            | QFile::ExeGroup | QFile::ReadOther | QFile::WriteOther
            | QFile::ExeOther))
        return failed("others have access to the folder: give it the mode "
                      "700");
#endif

    // Before SQLite opens it, which on Linux would make it for others to read.
    // On Windows it takes the list of the folder
    QFile file(path);
    const QIODevice::OpenMode mode = QIODevice::WriteOnly | QIODevice::NewOnly;
#ifdef Q_OS_WIN
    const bool made = file.open(mode);
#else
    const bool made = file.open(mode, QFile::ReadOwner | QFile::WriteOwner);
#endif
    if (!made && !file.exists())
        return failed("controller.db cannot be made: " + file.errorString());
    file.close();

    connection_ = QUuid::createUuid().toString();
    QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", connection_);
    db.setDatabaseName(path);
    if (!db.open())
        return failed(db.lastError().text());

    QSqlQuery query(db);
    // A token that is changed or removed must not stay in the file
    if (!query.exec("PRAGMA secure_delete = ON") || !query.next()
            || query.value(0).toInt() != 1)
        return failed("controller.db cannot be made to erase what is deleted");
    query.finish();
    if (db.tables().contains("meta")) {
        query.prepare("SELECT value FROM meta WHERE name = :name");
        query.bindValue(":name", "schema_version");
        if (!query.exec())
            return failed(query.lastError().text());
        if (query.next() && query.value(0).toInt() > kSchemaVersion)
            return failed("controller.db is of a newer version of the "
                          "Controller");
        query.finish();
    }
    for (const char *table : kTables)
        if (!query.exec(QString::fromLatin1(table)))
            return failed(query.lastError().text());
    query.prepare("INSERT OR IGNORE INTO meta VALUES (:name, :value)");
    query.bindValue(":name", "schema_version");
    query.bindValue(":value", kSchemaVersion);
    if (!query.exec())
        return failed(query.lastError().text());
    return true;
}
