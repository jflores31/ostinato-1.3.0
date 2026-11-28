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

#include "docklayout.h"

#include <QDockWidget>
#include <QMainWindow>

// Only what is out of place is docked again. Adding a dock that is already
// tabified takes it out of its tab group and puts it back, and Qt 6.8 then
// leaves an empty dock tab bar visible over the real one: painted with the
// opaque QWidget background of some themes (material, qds), the dock tabs
// looked blank (tst_docklayout).
void arrangeBottomTabbedDocks(QMainWindow *window, QDockWidget *top,
                              const QList<QDockWidget*> &tabbed, int height)
{
    if (top->isFloating())
        top->setFloating(false);
    if (window->dockWidgetArea(top) != Qt::BottomDockWidgetArea)
        window->addDockWidget(Qt::BottomDockWidgetArea, top);

    for (QDockWidget *dock : tabbed) {
        if (dock->isFloating())
            dock->setFloating(false);
        if (!window->tabifiedDockWidgets(top).contains(dock))
            window->tabifyDockWidget(top, dock);
    }

    top->show();
    top->raise();
    window->resizeDocks({top}, {height}, Qt::Vertical);
}
