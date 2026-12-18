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

#ifndef _CERT_TRUST_DIALOG_H
#define _CERT_TRUST_DIALOG_H

#include <QByteArray>
#include <QDialog>

// Asks whether to trust the certificate of a drone that the user has not
// trusted yet, showing its fingerprint to compare with the one drone prints
// when it starts. Built in code; colours and sizes come from the theme. Cancel
// is the default button and has the focus: neither Enter nor Space trusts.
class CertTrustDialog : public QDialog
{
    Q_OBJECT

public:
    // 'serverName' is "<host>:<port>"; 'fingerprint' as rpcCertificateFingerprint()
    CertTrustDialog(const QString &serverName, const QByteArray &fingerprint,
                    QWidget *parent = nullptr);

protected:
    void showEvent(QShowEvent *event) override;

private:
    QWidget *cancel_;
};

#endif
