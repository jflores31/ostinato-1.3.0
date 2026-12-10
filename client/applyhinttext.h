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

#ifndef _APPLY_HINT_TEXT_H
#define _APPLY_HINT_TEXT_H

#include <QCoreApplication>
#include <QString>
#include <QTextDocumentFragment>

// Accessible name of the Apply hint of the ports window. hintTemplate is the
// hint as PortsWindow keeps it, with {transmit} where the Start Tx icon goes
// and {error} as the colour in a style attribute. The icon is an <img> with
// alt text, but a screen reader still gets it as U+FFFC: it is named in
// words, and the HTML is dropped.
inline QString applyHintAccessibleText(const QString &hintTemplate)
{
    if (hintTemplate.isEmpty())
        return QString();

    QString html = hintTemplate;
    html.replace("{transmit}",
                 QCoreApplication::translate("PortsWindow",
                                             "the Start Tx button"));
    // A valid colour, so the HTML parser does not warn about '{error}'
    // (toPlainText() drops it)
    html.replace("{error}", "#000000");
    return QTextDocumentFragment::fromHtml(html).toPlainText();
}

#endif
