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

#ifndef _PORT_LIST_FILTER_H
#define _PORT_LIST_FILTER_H

#include <QRegularExpression>
#include <QString>
#include <QStringList>

// Does the PortList filter of drone.ini (Include and Exclude patterns) accept
// a port known by these names? On Windows a port has two: its name
// (\Device\NPF_{...}) and its description (the name of the connection)
//
// Patterns are shell style wildcards matched against a whole name, case
// sensitive. NonPathWildcardConversion keeps '*' matching '\' too.
// An empty (or missing) include list accepts all ports.
// NOTE: A blank "Include=" is read as a stringlist with one string which is
// empty => treated the same as an empty stringlist
// A port matches a pattern if one of its names does; an empty name (a port
// without description) matches nothing
inline bool portListAccepts(const QStringList &include,
        const QStringList &exclude, const QStringList &names)
{
    auto matches = [&names](const QString &wildcard) {
        const QRegularExpression re(
            QRegularExpression::wildcardToRegularExpression(wildcard,
                QRegularExpression::NonPathWildcardConversion));
        for (const QString &name : names) {
            if (!name.isEmpty() && re.match(name).hasMatch())
                return true;
        }
        return false;
    };

    const bool includeAll = include.isEmpty()
                    || (include.size() == 1 && include.at(0).isEmpty());
    if (!includeAll) {
        bool included = false;
        for (const QString &pattern : include) {
            if (matches(pattern)) {
                included = true;
                break;
            }
        }
        // Include list is not empty and port did not match a pattern
        if (!included)
            return false;
    }

    for (const QString &pattern : exclude) {
        if (matches(pattern))
            return false;
    }

    // Port did not match a pattern in the exclude list
    return true;
}

#endif
