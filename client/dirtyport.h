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

#ifndef _DIRTY_PORT_H
#define _DIRTY_PORT_H

#include <QBrush>
#include <QColor>
#include <QCoreApplication>
#include <QVariant>

// What PortModel gives for a port in the list: when its configuration has
// changes not applied (dirty), the text in dirtyColor (Qt::ForegroundRole) and
// a tooltip that says what the colour means, so colour is not the only cue
// (Qt::ToolTipRole). Nothing for a port without changes, or another role.
inline QVariant dirtyPortData(bool dirty, int role, const QColor &dirtyColor)
{
    if (!dirty)
        return QVariant();

    switch (role) {
    case Qt::ForegroundRole:
        return QBrush(dirtyColor);
    case Qt::ToolTipRole:
        return QCoreApplication::translate(
                    "PortModel",
                    "Configuration changed: click Apply to send it to drone");
    default:
        return QVariant();
    }
}

#endif
