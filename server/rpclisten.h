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

#ifndef _RPC_LISTEN_H
#define _RPC_LISTEN_H

#include <QHostAddress>
#include <QString>

#include <optional>

// Address drone listens on: the -a option, if given, is the only one used
// (even if empty: that is an error); else RpcServer/Address, where empty
// means all interfaces. "localhost" means 127.0.0.1.
// Returns false, leaving *address unchanged, if the text chosen is
// neither "localhost" nor an IPv4 or IPv6 address.
inline bool rpcListenAddress(const std::optional<QString> &cmdLine,
                             const QString &ini, QHostAddress *address)
{
    const QString text = cmdLine ? *cmdLine : ini;

    if (cmdLine && text.isEmpty())
        return false;

    if (text.isEmpty()) {
        *address = QHostAddress::Any;
        return true;
    }

    // Fixed text: no name resolution (DNS or the hosts file) is done
    if (text.compare("localhost", Qt::CaseInsensitive) == 0) {
        *address = QHostAddress::LocalHost;
        return true;
    }

    QHostAddress parsed;
    if (!parsed.setAddress(text))
        return false;

    *address = parsed;
    return true;
}

#endif
