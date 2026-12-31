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

#ifndef _CONTROLLER_STORE_H
#define _CONTROLLER_STORE_H

// The database of the Controller: controller.db, SQLite, in Storage/Folder

#include <QSqlDatabase>
#include <QString>

class Store
{
public:
    Store() = default;
    ~Store();
    Q_DISABLE_COPY_MOVE(Store)

    // Makes the folder and the database for their user only, and takes none
    // that others have access to. false: why in *error
    bool open(const QString &folder, QString *error);
    QSqlDatabase database() const;
    QString folder() const { return folder_; }

private:
    QString folder_;
    QString connection_;
};

#endif
