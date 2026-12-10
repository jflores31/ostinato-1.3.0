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

#ifndef _RICH_TEXT_ICON_H
#define _RICH_TEXT_ICON_H

#include <QString>
#include <QTextDocument>

// <img> for rich text that shows the image at imagePath (a ":/" resource or
// a file) size x size logical pixels, smoothly scaled to its size in device
// pixels at devicePixelRatio. QLabel draws an <img> scaled without
// smoothing, which gave a small icon stepped edges.
//
// The label showing it serves the scaled image with
//     label->setResourceProvider(richTextIconProvider());
// (QLabel does not ask QTextDocument's default resource provider).
//
// alt is the text alternative of the image, always written as the alt
// attribute: empty (the default) for a decorative icon.
QString richTextIcon(const QString &imagePath, int size, qreal devicePixelRatio,
                     const QString &alt = QString());

// Provides the images of richTextIcon(); nothing for other names
QTextDocument::ResourceProvider richTextIconProvider();

#endif
