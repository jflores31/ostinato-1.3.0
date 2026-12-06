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

#ifndef _TOKEN_DIALOG_H
#define _TOKEN_DIALOG_H

#include <QByteArray>
#include <QDialog>

class QCheckBox;
class QDialogButtonBox;
class QLineEdit;

// Asks for the token a drone needs. Built in code; colours and sizes come
// from the theme.
class TokenDialog : public QDialog
{
    Q_OBJECT

public:
    // 'serverName' is the full name of the drone shown to the user
    explicit TokenDialog(const QString &serverName, QWidget *parent = nullptr);

    QByteArray token() const;       // UTF-8
    bool remember() const;

private slots:
    void updateOkButton();

private:
    QLineEdit *tokenEdit_;
    QCheckBox *rememberCheck_;
    QDialogButtonBox *buttons_;
};

#endif
