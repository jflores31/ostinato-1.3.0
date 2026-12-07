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

#ifndef _RATE_CALC_H
#define _RATE_CALC_H

#include <QCoreApplication>
#include <QLocale>
#include <QString>

#include <cmath>

// Rate arithmetic of the stream dialog: the packet (or burst) rate, the bit
// rate on the line and the rate the dialog shows rounded

constexpr double kEthFrameOverHead = 20;  // preamble, SFD and IPG per frame

// Bits per second on the line for 'rate' frames per second (burstSize 1) or
// bursts per second
inline double lineBitRate(double rate, double frameLenAvg,
                          double burstSize = 1)
{
    return rate * burstSize * (frameLenAvg + kEthFrameOverHead) * 8;
}

// The inverse of lineBitRate(); 0 if the divisor is 0
inline double rateForLineBitRate(double bitsPerSec, double frameLenAvg,
                                 double burstSize = 1)
{
    const double divisor = burstSize * (frameLenAvg + kEthFrameOverHead) * 8;
    return divisor != 0 ? bitsPerSec / divisor : 0;
}

struct RateCheck {
    bool ok = false;
    double value = 0;   // the rate when ok
    QString error;      // empty when ok
};

// The reason shown for a rate that is not valid, with examples in 'locale'
inline QString rateInputError(const QLocale &locale)
{
    return QCoreApplication::translate("StreamConfigDialog",
            "Rate must be a number greater than 0, such as %1 or %2.")
            .arg(locale.toString(2.5, 'f', 1),
                 locale.toString(1500.0, 'f', 0));
}

// A rate typed in a field: a number in 'locale' (QLocale::toDouble, which only
// accepts correctly placed group separators; never XLocale), finite and > 0
inline RateCheck checkRateInput(const QString &text,
                                const QLocale &locale = QLocale())
{
    RateCheck check;
    bool ok = false;
    const double value = locale.toDouble(text, &ok);

    if (ok && std::isfinite(value) && value > 0) {
        check.ok = true;
        check.value = value;
    } else {
        check.error = rateInputError(locale);
    }
    return check;
}

// A rate the dialog shows rounded (4 decimals) with the exact value behind it
struct ExactRate {
    QString shownText;
    double value = 0;

    // The exact value while the field still shows the text the dialog put
    // there; if the user changed it, what they typed (already converted to
    // parsedFieldText)
    double toStore(const QString &fieldText, double parsedFieldText) const
    {
        return fieldText == shownText ? value : parsedFieldText;
    }

    // The check of what the field shows: the exact value if the field still
    // shows the dialog's text (ok if > 0 and finite), else checkRateInput()
    RateCheck check(const QString &fieldText,
                    const QLocale &locale = QLocale()) const
    {
        if (fieldText != shownText)
            return checkRateInput(fieldText, locale);

        RateCheck result;
        if (std::isfinite(value) && value > 0) {
            result.ok = true;
            result.value = value;
        } else {
            result.error = rateInputError(locale);
        }
        return result;
    }
};

#endif
