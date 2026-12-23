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

#ifndef _RPC_TLS_H
#define _RPC_TLS_H

// Optional TLS of the RPC, on the same port (ADR-0004, decision 7): drone looks
// at the first byte of a connection (0x16 starts a TLS handshake; a frame of
// the RPC starts with 0x00), and the GUI pins the SHA-256 fingerprint of the
// certificate of drone.

#include <QByteArray>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QString>
#include <QVariant>

enum class RpcTlsMode {
    Off,        // no TLS: the first byte is not looked at
    Optional,   // TLS or clear text
    Required    // TLS only
};

// Reads the RpcServer/Tls setting: "off", "optional" or "required", whatever
// the case; a missing or empty value is Off. Otherwise false and 'problem'
// says why (QSettings gives a QStringList for an INI value with an unquoted
// comma).
bool rpcTlsModeFromSetting(const QVariant &value, RpcTlsMode *mode,
                           QString *problem);

// Loads a PKCS#12 file with no passphrase that holds a certificate and its RSA
// key of 2048 bits or more, as RpcServer/TlsCertificate says, and sets them in
// 'config' (the local certificate, the key and TlsV1_2OrLater; the rest of it
// stays: a null one is replaced by QSslConfiguration::defaultConfiguration()).
// Qt's schannel backend loads RSA keys only. On failure 'problem' says why (in
// English) and 'config' is not changed.
bool loadRpcTlsCertificate(const QString &path, QSslConfiguration *config,
                           QString *problem);

// SHA-256 of the certificate, in upper case hexadecimal, bytes separated by
// ':', as "openssl x509 -noout -fingerprint -sha256" prints it. Empty for a
// null certificate.
QByteArray rpcCertificateFingerprint(const QSslCertificate &certificate);

// What a drone that requires TLS answers (an ERROR) to a client in clear text
inline constexpr char kRpcTlsRequiredError[] = "TLS required by this drone";

// A TLS handshake that does not end within this time closes the connection
inline constexpr int kRpcTlsHandshakeTimeoutMs = 10000;

#endif
