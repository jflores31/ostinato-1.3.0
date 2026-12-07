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

#include <QString>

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
};

#endif
