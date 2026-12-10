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

#ifndef _RELATIVE_FONT_H
#define _RELATIVE_FONT_H

#include <QString>

#include <cmath>

// Style sheet with a font size that is basePointSize * factor (rounded to one
// decimal) and, if weight > 0, that font weight: a size relative to the
// application font follows the text size of the system (WCAG 1.4.4), which
// a fixed "14pt" does not.
inline QString relativeFontStyle(qreal basePointSize, qreal factor,
                                 int weight = 0)
{
    const qreal size = std::round(basePointSize * factor * 10.0) / 10.0;
    QString style = QStringLiteral("font-size: %1pt;").arg(QString::number(size));
    if (weight > 0)
        style += QStringLiteral(" font-weight: %1;").arg(weight);
    return style;
}

#endif
