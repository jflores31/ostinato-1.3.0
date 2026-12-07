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

#ifndef _PREFLIGHT_BOX_H
#define _PREFLIGHT_BOX_H

#include <QCoreApplication>
#include <QMessageBox>
#include <QPushButton>
#include <QString>
#include <QStringList>

struct PreflightButtons
{
    QPushButton *goBack;
    QPushButton *continueAnyway;
};

// Fills box with the preflight warning of the stream dialog: the problems as
// a list, and buttons that say what they do. "Go Back" is the default and
// Escape button, so Return and Escape keep the dialog open as the No of the
// Yes/No question did. The caller runs box.exec() and continues only when
// box.clickedButton() == continueAnyway.
inline PreflightButtons setupPreflightBox(QMessageBox &box,
                                          const QStringList &problems)
{
    QString items;
    for (const QString &problem : problems)
        items += "<li>" + problem + "</li>\n";

    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(
        QCoreApplication::translate("StreamConfigDialog", "Preflight Check"));
    box.setText(
        QCoreApplication::translate("StreamConfigDialog",
            "<p>We found possible problems with this stream -</p>")
        + "<ul>" + items + "</ul>"
        + QCoreApplication::translate("StreamConfigDialog",
            "<p>Continue anyway?</p>"));

    PreflightButtons buttons;
    buttons.goBack = box.addButton(
        QCoreApplication::translate("StreamConfigDialog", "Go Back"),
        QMessageBox::RejectRole);
    buttons.continueAnyway = box.addButton(
        QCoreApplication::translate("StreamConfigDialog", "Continue Anyway"),
        QMessageBox::AcceptRole);
    box.setDefaultButton(buttons.goBack);
    box.setEscapeButton(buttons.goBack);
    return buttons;
}

#endif
