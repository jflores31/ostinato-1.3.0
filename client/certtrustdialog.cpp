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

#include "certtrustdialog.h"

#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QLabel>
#include <QPushButton>
#include <QShowEvent>
#include <QVBoxLayout>

CertTrustDialog::CertTrustDialog(const QString &serverName,
                                 const QByteArray &fingerprint, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Trust Drone Certificate"));

    auto *info = new QLabel(
        tr("The drone at %1 presents a certificate this computer has not "
           "trusted yet. Compare its SHA-256 fingerprint with the one drone "
           "prints when it starts:").arg(serverName));
    info->setTextFormat(Qt::PlainText);
    info->setWordWrap(true);

    auto *print = new QLabel(QString::fromLatin1(fingerprint));
    print->setObjectName("fingerprintLabel");
    print->setTextFormat(Qt::PlainText);
    print->setWordWrap(true);
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    mono.setFixedPitch(true);
    print->setFont(mono);
    // A theme sets the family of every widget ("*"): the label's own style
    // sheet wins over it
    print->setStyleSheet(QString("font-family: \"%1\";").arg(mono.family()));
    print->setTextInteractionFlags(Qt::TextSelectableByMouse
                                   | Qt::TextSelectableByKeyboard);
    print->setAccessibleName(tr("Fingerprint"));

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto *trust = buttons->addButton(tr("Trust and Connect"),
                                     QDialogButtonBox::AcceptRole);
    trust->setAutoDefault(false);
    auto *cancel = buttons->button(QDialogButtonBox::Cancel);
    cancel->setAutoDefault(true);
    cancel->setDefault(true);
    cancel_ = cancel;

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(info);
    layout->addWidget(print);
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

// No key trusts by accident: Space presses the button with the focus, which
// QDialog gives to the first button of the tab chain ("Trust and Connect" on
// Windows). A hidden widget takes no focus: here, not in the constructor.
void CertTrustDialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    if (!event->spontaneous())
        cancel_->setFocus();
}
