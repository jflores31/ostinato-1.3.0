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

#ifndef _PORT_RATE_CHECK_H
#define _PORT_RATE_CHECK_H

#include "ratecalc.h"

#include <QCoreApplication>
#include <QLocale>
#include <QRegularExpression>
#include <QString>

#include <cmath>

// Check of the Frame Rate and Bit Rate fields of the port bar: a number in the
// user's locale with an optional unit, finite and greater than 0

enum class PortRateKind { Frame, Bit };

// The reason shown for a port rate that is not valid, with examples in 'locale'
inline QString portRateInputError(PortRateKind kind, const QLocale &locale)
{
    if (kind == PortRateKind::Frame)
        return QCoreApplication::translate("PortWidget",
                "Frame rate must be a number greater than 0, such as %1, %2 "
                "or %3.")
                .arg(locale.toString(2.5, 'f', 1),
                     locale.toString(1500.0, 'f', 0),
                     locale.toString(1.5, 'f', 1) + " Mpps");

    return QCoreApplication::translate("PortWidget",
            "Bit rate must be a number greater than 0, such as %1, %2 or %3.")
            .arg(locale.toString(1500.0, 'f', 0),
                 locale.toString(2.5, 'f', 1) + " Mbps",
                 locale.toString(1.0, 'f', 0) + " Gbps");
}

// The multiplier of a unit; 0 if the unit is not known for 'kind'
inline double portRateUnitMultiplier(PortRateKind kind, const QString &unit)
{
    if (kind == PortRateKind::Frame) {
        if (unit == "mpps" || unit == "m")
            return 1e6;
        if (unit == "kpps" || unit == "k")
            return 1e3;
        if (unit == "pps")
            return 1;
        return 0;
    }

    if (unit == "gbps" || unit == "gb/s" || unit == "g")
        return 1e9;
    if (unit == "mbps" || unit == "mb/s" || unit == "m")
        return 1e6;
    if (unit == "kbps" || unit == "kb/s" || unit == "k")
        return 1e3;
    if (unit == "bps" || unit == "b/s")
        return 1;
    return 0;
}

// A rate typed in a port field: the number (checkRateInput(), in 'locale'),
// then an optional unit made of letters and '/' at the end (any case, with or
// without a space before it). A number alone is not multiplied; an unknown
// unit is not valid. The result has to be finite and greater than 0. Never
// XLocale: it drops every group separator, "1,5" would be 15.
inline RateCheck checkPortRateInput(const QString &text, PortRateKind kind,
                                    const QLocale &locale = QLocale())
{
    static const QRegularExpression unitRegex("[a-zA-Z/]+$");

    QString number = text;
    double multiplier = 1;
    bool unitOk = true;

    const QRegularExpressionMatch match = unitRegex.match(text);
    if (match.hasMatch()) {
        multiplier = portRateUnitMultiplier(kind,
                match.captured(0).toCaseFolded());
        unitOk = multiplier != 0;
        number = text.left(match.capturedStart(0));
    }

    if (unitOk) {
        const RateCheck n = checkRateInput(number, locale);
        const double value = n.value * multiplier;

        if (n.ok && std::isfinite(value) && value > 0) {
            RateCheck check;
            check.ok = true;
            check.value = value;
            return check;
        }
    }

    RateCheck check;
    check.error = portRateInputError(kind, locale);
    return check;
}

#endif
