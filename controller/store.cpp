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
#include <sddl.h>
#endif

namespace {

#ifdef Q_OS_WIN
// A folder with only the user in its list, and what is made inside inherits it.
// Not with Qt's permissions: they still let Everyone read its attributes
bool makePrivateFolder(const QString &folder)
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    alignas(TOKEN_USER) unsigned char user[sizeof(TOKEN_USER)
                                           + SECURITY_MAX_SID_SIZE];
    DWORD size = 0;
    const bool known =
        GetTokenInformation(token, TokenUser, user, sizeof user, &size);
    CloseHandle(token);
    LPWSTR sid = nullptr;
    if (!known || !ConvertSidToStringSidW(
            reinterpret_cast<TOKEN_USER *>(user)->User.Sid, &sid))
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

bool Store::open(const QString &folder, QString *error,
                 [[maybe_unused]] QString *warning)
{
    const auto failed = [&folder, error](const QString &why) {
        *error = QDir::toNativeSeparators(folder) + ": " + why;
        return false;
    };
    const QString path = folder + "/controller.db";

    const QFileInfo info(folder);
    if (info.exists()) {
        if (!info.isDir())
            return failed("it is not a folder");
#ifdef Q_OS_WIN
        if (warning && !QFile::exists(path))
            *warning = QDir::toNativeSeparators(folder) + ": the Controller "
                "did not make this folder: who may read its database and logs "
                "depends on the permissions it has";
#endif
    } else if (!QDir().mkpath(info.path())
               || (!makePrivateFolder(folder) && !QFileInfo(folder).isDir())) {
        return failed("the folder cannot be made");
    }
#ifndef Q_OS_WIN
    // Looked at even if it was not there: another may have made it meanwhile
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
