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

#include "rpctls.h"

#include <QCryptographicHash>
#include <QFile>
#include <QMetaType>
#include <QSslKey>
#include <QSslSocket>

bool rpcTlsModeFromSetting(const QVariant &value, RpcTlsMode *mode,
                           QString *problem)
{
    *mode = RpcTlsMode::Off;

    if (value.metaType().id() == QMetaType::QStringList) {
        *problem = "contains a comma: put the whole value in double quotes";
        return false;
    }

    const QString text = value.isValid() ? value.toString().trimmed()
                                         : QString();
    if (text.isEmpty() || text.compare("off", Qt::CaseInsensitive) == 0)
        return true;
    if (text.compare("optional", Qt::CaseInsensitive) == 0) {
        *mode = RpcTlsMode::Optional;
        return true;
    }
    if (text.compare("required", Qt::CaseInsensitive) == 0) {
        *mode = RpcTlsMode::Required;
        return true;
    }

    *problem = QString("%1 is not valid: use off, optional or required")
                   .arg(text);
    return false;
}

bool loadRpcTlsCertificate(const QString &path, QSslConfiguration *config,
                           QString *problem)
{
    if (!QSslSocket::supportsSsl()) {
        *problem = "this build of Qt has no TLS backend";
        return false;
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *problem = QString("cannot open the file: %1").arg(file.errorString());
        return false;
    }

    QSslKey key;
    QSslCertificate certificate;
    QList<QSslCertificate> chain;
    if (!QSslCertificate::importPkcs12(&file, &key, &certificate, &chain,
                                       QByteArray())
            || certificate.isNull() || key.isNull()) {
        *problem = "not a PKCS#12 file with no passphrase that holds a "
                   "certificate and its RSA key";
        return false;
    }

    if (key.algorithm() != QSsl::Rsa) {
        *problem = "the key is not RSA: only RSA keys of 2048 bits or more "
                   "are accepted";
        return false;
    }
    if (key.length() < 2048) {
        *problem = QString("the RSA key has %1 bits: 2048 or more are needed")
                       .arg(key.length());
        return false;
    }

    if (config->isNull())
        *config = QSslConfiguration::defaultConfiguration();
    config->setLocalCertificate(certificate);
    config->setPrivateKey(key);
    config->setProtocol(QSsl::TlsV1_2OrLater);
    return true;
}

QByteArray rpcCertificateFingerprint(const QSslCertificate &certificate)
{
    if (certificate.isNull())
        return QByteArray();

    return certificate.digest(QCryptographicHash::Sha256).toHex(':').toUpper();
}
