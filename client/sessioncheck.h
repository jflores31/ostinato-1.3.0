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

#ifndef _SESSION_CHECK_H
#define _SESSION_CHECK_H

// Check of a session read from a file, as a pure helper

#include "fileformat.pb.h"

#include <QString>

// Checks the port groups of a session read from a file, before anything is
// changed. Returns false, with the reason in 'error', if a port group has no
// server port or one outside 1..65535. The reason names the port group by its
// position (from 1) and the port value, never text from the file.
inline bool sessionPortGroupsValid(const OstProto::SessionContent &session,
                                   QString *error)
{
    for (int i = 0; i < session.port_groups_size(); i++) {
        const OstProto::PortGroupContent &pgc = session.port_groups(i);

        if (!pgc.has_server_port()) {
            if (error)
                *error = QString("Port group %1 of the session has no "
                                 "server port").arg(i + 1);
            return false;
        }

        const quint32 port = pgc.server_port();
        if (port < 1 || port > 65535) {
            if (error)
                *error = QString("Port group %1 of the session has server "
                                 "port %2; it must be 1 to 65535")
                                .arg(i + 1).arg(port);
            return false;
        }
    }

    return true;
}

#endif
