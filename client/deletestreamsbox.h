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

#ifndef _DELETE_STREAMS_BOX_H
#define _DELETE_STREAMS_BOX_H

#include <QCoreApplication>
#include <QMessageBox>
#include <QPushButton>
#include <QString>

struct DeleteStreamsButtons
{
    QPushButton *del;
    QPushButton *cancel;
};

// Fills box with the confirmation of Delete Stream for 'count' selected
// streams. "Cancel" is the default and Escape button, so Return and Escape
// keep the streams. The caller runs box.exec() and deletes only when
// box.clickedButton() == del.
inline DeleteStreamsButtons setupDeleteStreamsBox(QMessageBox &box, int count)
{
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(
        QCoreApplication::translate("StreamsWidget", "Delete Streams"));
    box.setText(count == 1
        ? QCoreApplication::translate("StreamsWidget",
            "Delete the selected stream?")
        : QCoreApplication::translate("StreamsWidget",
            "Delete the %1 selected streams?").arg(count));
    box.setInformativeText(
        QCoreApplication::translate("StreamsWidget", "You cannot undo this."));

    DeleteStreamsButtons buttons;
    buttons.del = box.addButton(
        QCoreApplication::translate("StreamsWidget", "Delete"),
        QMessageBox::AcceptRole);
    buttons.cancel = box.addButton(
        QCoreApplication::translate("StreamsWidget", "Cancel"),
        QMessageBox::RejectRole);
    box.setDefaultButton(buttons.cancel);
    box.setEscapeButton(buttons.cancel);
    return buttons;
}

#endif
