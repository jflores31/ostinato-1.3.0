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

#ifndef _PORT_VIEW_ACTIONS_H
#define _PORT_VIEW_ACTIONS_H

// Which actions of the port list are enabled, as pure helpers

#include <QAbstractSocket>
#include <QModelIndex>

// Connect and Disconnect of a port group
struct PortGroupConnectActions {
    bool connect;
    bool disconnect;
};

// From the state of the port group's socket (PortGroup::socketState(), not
// PortGroup::state(), which hides it behind -1 once drone refused the
// connection) and PortGroup::isReconnectPending(): during the wait, Connect
// connects now and Disconnect cancels it
inline PortGroupConnectActions portGroupConnectActions(
        QAbstractSocket::SocketState socketState, bool reconnecting)
{
    // No default: the compiler warns if an enumerator is missing
    switch (socketState) {
    case QAbstractSocket::UnconnectedState:
    case QAbstractSocket::ClosingState:
        return {true, reconnecting};

    case QAbstractSocket::HostLookupState:
    case QAbstractSocket::ConnectingState:
    case QAbstractSocket::ConnectedState:
        return {false, true};

    case QAbstractSocket::BoundState:
    case QAbstractSocket::ListeningState:
        // A client socket is never in these states
        return {false, false};
    }

    // A value outside the enum
    return {false, false};
}

// True if 'index' is valid, belongs to the same model as 'topLeft', has the
// same parent and lies within the rows and columns of topLeft..bottomRight
inline bool indexWithinRange(const QModelIndex &index,
        const QModelIndex &topLeft, const QModelIndex &bottomRight)
{
    return index.isValid()
        && index.model() == topLeft.model()
        && index.parent() == topLeft.parent()
        && index.row() >= topLeft.row()
        && index.row() <= bottomRight.row()
        && index.column() >= topLeft.column()
        && index.column() <= bottomRight.column();
}

#endif
