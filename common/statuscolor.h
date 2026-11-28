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

#ifndef _STATUS_COLOR_H
#define _STATUS_COLOR_H

#include <QColor>
#include <QPalette>
#include <QWidget>

#include <cmath>

enum class StatusColor {
    Success,
    Error,
};

// WCAG 2.x relative luminance
inline double relativeLuminance(const QColor &color)
{
    auto channel = [](double c) {
        return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * channel(color.redF()) + 0.7152 * channel(color.greenF())
            + 0.0722 * channel(color.blueF());
}

// Colour for the text of a success or error message shown on widget, e.g.
// in a rich text <font color=...>: the Fluent 2 status colour, light or dark
// variant after the widget's background (a theme's or the Windows light or
// dark palette), with WCAG 2.2 AA contrast (4.5:1) on all of them. The text
// must still say what happened: colour is not the only cue.
//
// The background is told by the widget's text colour, light on a dark
// background: themes and system palettes always set it opaque, while a
// label's own background is often transparent. widget is polished first,
// so that a theme style sheet has set its palette; the Active colour is
// used because the grey of a disabled widget says nothing about the
// background. Text is light when it contrasts more with black than with
// white: relative luminance above 0.179.
inline QColor statusColor(StatusColor status, const QWidget *widget)
{
    widget->ensurePolished();
    const QColor text = widget->palette().color(QPalette::Active,
                                                widget->foregroundRole());
    const bool darkBackground = relativeLuminance(text) > 0.179;
    switch (status) {
    case StatusColor::Success:
        return darkBackground ? QColor::fromRgb(0x6c, 0xcb, 0x5f)
                              : QColor::fromRgb(0x0f, 0x7b, 0x0f);
    case StatusColor::Error:
        return darkBackground ? QColor::fromRgb(0xff, 0x99, 0xa4)
                              : QColor::fromRgb(0xc4, 0x2b, 0x1c);
    }
    return QColor();
}

#endif
