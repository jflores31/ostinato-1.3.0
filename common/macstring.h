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

#ifndef _MAC_STRING_H
#define _MAC_STRING_H

#include <QString>

// "00:01:02:03:04:AB": at least 12 upper case hex digits, a ':' after every
// 2 counted from the left. Used by table data() and protocol fields, which
// run often: the QRegularExpression replace it replaces compiled its
// pattern on every call (QRegExp kept a cache of compiled patterns).
inline QString macToString(quint64 mac)
{
    QString str = QString("%1").arg(mac, 6*2, 16, QChar('0')).toUpper();
    for (int i = 2; i < str.size(); i += 3)
        str.insert(i, QChar(':'));
    return str;
}

#endif
