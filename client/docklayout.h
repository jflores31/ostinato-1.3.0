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

#ifndef _DOCK_LAYOUT_H
#define _DOCK_LAYOUT_H

#include <QList>

class QDockWidget;
class QMainWindow;

// Docks top in the bottom dock area with each of tabbed as a tab of it, top
// the current tab and height pixels high (resizeDocks(): only takes effect
// once window is shown).
void arrangeBottomTabbedDocks(QMainWindow *window, QDockWidget *top,
                              const QList<QDockWidget*> &tabbed, int height);

#endif
