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

#ifndef _DELETE_BOX_H
#define _DELETE_BOX_H

#include <QAction>
#include <QCoreApplication>
#include <QKeySequence>
#include <QMessageBox>
#include <QPushButton>
#include <QString>

struct DeleteBoxButtons
{
    QPushButton *del;
    QPushButton *cancel;
};

// Fills box with a delete confirmation: Warning icon, the texts, "Delete" and
// "Cancel". "Cancel" is the default and Escape button, so Return and Escape
// keep the data. The caller runs box.exec() and deletes only when
// box.clickedButton() == del.
inline DeleteBoxButtons setupDeleteBox(QMessageBox &box, const QString &title,
        const QString &text, const QString &informative)
{
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(title);
    box.setText(text);
    box.setInformativeText(informative);

    DeleteBoxButtons buttons;
    buttons.del = box.addButton(
        QCoreApplication::translate("DeleteBox", "Delete"),
        QMessageBox::AcceptRole);
    buttons.cancel = box.addButton(
        QCoreApplication::translate("DeleteBox", "Cancel"),
        QMessageBox::RejectRole);
    box.setDefaultButton(buttons.cancel);
    box.setEscapeButton(buttons.cancel);
    return buttons;
}

// Delete Stream confirmation for 'count' selected streams
inline DeleteBoxButtons setupDeleteStreamsBox(QMessageBox &box, int count)
{
    return setupDeleteBox(box,
        QCoreApplication::translate("StreamsWidget", "Delete Streams"),
        count == 1
            ? QCoreApplication::translate("StreamsWidget",
                "Delete the selected stream?")
            : QCoreApplication::translate("StreamsWidget",
                "Delete the %1 selected streams?").arg(count),
        QCoreApplication::translate("StreamsWidget", "You cannot undo this."));
}

// Delete Device Group confirmation for 'count' selected device groups
inline DeleteBoxButtons setupDeleteDeviceGroupsBox(QMessageBox &box, int count)
{
    return setupDeleteBox(box,
        QCoreApplication::translate("DevicesWidget", "Delete Device Groups"),
        count == 1
            ? QCoreApplication::translate("DevicesWidget",
                "Delete the selected device group?")
            : QCoreApplication::translate("DevicesWidget",
                "Delete the %1 selected device groups?").arg(count),
        QCoreApplication::translate("DevicesWidget", "You cannot undo this."));
}

// Delete Port Group confirmation; 'portGroup' names it, e.g. "[host]:port"
inline DeleteBoxButtons setupDeletePortGroupBox(QMessageBox &box,
        const QString &portGroup)
{
    return setupDeleteBox(box,
        QCoreApplication::translate("PortsWindow", "Delete Port Group"),
        QCoreApplication::translate("PortsWindow",
            "Delete the port group %1?").arg(portGroup),
        QCoreApplication::translate("PortsWindow",
            "The port group is disconnected and removed from the list, with "
            "the changes not applied yet. Its drone keeps the configuration "
            "already applied."));
}

// Gives a Delete action the Delete key, only while the widget the action was
// added to has the focus (not its cell editor, nor the rest of the window)
inline void setDeleteShortcut(QAction *action)
{
    action->setShortcut(QKeySequence(QKeySequence::Delete));
    action->setShortcutContext(Qt::WidgetShortcut);
}

#endif
