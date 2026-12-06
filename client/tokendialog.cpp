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

#include "tokendialog.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

TokenDialog::TokenDialog(const QString &serverName, Purpose purpose,
                         bool remember, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Drone Token"));

    auto *info = new QLabel(
        purpose == Purpose::Change
            ? tr("The token is sent to the drone at %1 from the next "
                 "connection.").arg(serverName)
            : tr("The drone at %1 needs a token to accept this connection.")
                  .arg(serverName));
    info->setTextFormat(Qt::PlainText);
    info->setWordWrap(true);

    tokenEdit_ = new QLineEdit;
    tokenEdit_->setObjectName("tokenEdit");
    tokenEdit_->setEchoMode(QLineEdit::Password);
    tokenEdit_->setAccessibleName(tr("Token"));

    auto *tokenLabel = new QLabel(tr("&Token:"));
    tokenLabel->setBuddy(tokenEdit_);

    rememberCheck_ = new QCheckBox(tr("&Remember the token for this drone"));
    rememberCheck_->setObjectName("rememberCheck");
    rememberCheck_->setChecked(remember);

    buttons_ = new QDialogButtonBox(QDialogButtonBox::Ok
                                    | QDialogButtonBox::Cancel);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(info);
    layout->addWidget(tokenLabel);
    layout->addWidget(tokenEdit_);
    layout->addWidget(rememberCheck_);
    layout->addWidget(buttons_);

    connect(tokenEdit_, &QLineEdit::textChanged,
            this, &TokenDialog::updateOkButton);
    connect(buttons_, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);

    updateOkButton();
}

QByteArray TokenDialog::token() const
{
    return tokenEdit_->text().toUtf8();
}

bool TokenDialog::remember() const
{
    return rememberCheck_->isChecked();
}

void TokenDialog::updateOkButton()
{
    buttons_->button(QDialogButtonBox::Ok)->setEnabled(
        !tokenEdit_->text().isEmpty());
}
