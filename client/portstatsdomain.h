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

#ifndef _PORT_STATS_DOMAIN_H
#define _PORT_STATS_DOMAIN_H

#include <QList>
#include <QtGlobal>

// Port group and port of a column of PortStatsModel. 'numPorts' holds the
// running totals of ports per port group, in port group order:
// {2, 2, 5} = 2 ports in group 0, none in group 1, 3 in group 2.
// Returns false, and writes neither output, if 'column' is not a port column.
inline bool portStatsColumnToPort(const QList<quint16> &numPorts, int column,
                                  uint *portGroupIdx, uint *portIdx)
{
    if (column < 0 || numPorts.isEmpty() || column >= numPorts.last())
        return false;

    // TODO(LOW): Optimize using binary search
    for (int i = 0; i < numPorts.size(); i++) {
        if (column < numPorts.at(i)) {
            *portGroupIdx = uint(i);
            *portIdx = uint(column - (i > 0 ? numPorts.at(i - 1) : 0));
            return true;
        }
    }

    return false; // not reached: column < numPorts.last()
}

#endif
