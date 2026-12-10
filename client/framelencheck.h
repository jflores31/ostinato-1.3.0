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

#ifndef _FRAME_LEN_CHECK_H
#define _FRAME_LEN_CHECK_H

// Check of the frame length fields of the stream dialog, as a pure helper

#include "streambase.h"

#include <QCoreApplication>
#include <QString>

enum class FrameLengthField { None, Length, Min, Max };

struct FrameLengthCheck {
    FrameLengthField field = FrameLengthField::None;
    QString error;   // empty when field == None
};

// Checks the frame length fields for the length mode 'lenMode' (a
// StreamBase::FrameLengthMode value): the fields the mode uses must be whole
// numbers (base 10) within minLen..maxLen and, for a range, the minimum must
// not be greater than the maximum. Fields the mode does not use are ignored.
// Returns the first field at fault, with the reason; None if all is fine.
inline FrameLengthCheck checkFrameLengthInput(int lenMode,
        const QString &len, const QString &min, const QString &max,
        int minLen, int maxLen)
{
    FrameLengthCheck check;

    auto parse = [=](const QString &text, int *value) {
        bool ok = false;
        const int v = text.toInt(&ok, 10);
        if (ok && v >= minLen && v <= maxLen) {
            *value = v;
            return true;
        }
        return false;
    };

    int value = 0;

    if (lenMode == StreamBase::e_fl_fixed) {
        if (!parse(len, &value)) {
            check.field = FrameLengthField::Length;
            check.error = QCoreApplication::translate("StreamConfigDialog",
                    "Frame length must be a whole number from %1 to %2 bytes.")
                    .arg(minLen).arg(maxLen);
        }
        return check;
    }

    if (lenMode == StreamBase::e_fl_inc || lenMode == StreamBase::e_fl_dec
            || lenMode == StreamBase::e_fl_random) {
        int minValue = 0, maxValue = 0;

        if (!parse(min, &minValue)) {
            check.field = FrameLengthField::Min;
            check.error = QCoreApplication::translate("StreamConfigDialog",
                    "Minimum frame length must be a whole number from %1 to "
                    "%2 bytes.").arg(minLen).arg(maxLen);
            return check;
        }
        if (!parse(max, &maxValue)) {
            check.field = FrameLengthField::Max;
            check.error = QCoreApplication::translate("StreamConfigDialog",
                    "Maximum frame length must be a whole number from %1 to "
                    "%2 bytes.").arg(minLen).arg(maxLen);
            return check;
        }
        if (minValue > maxValue) {
            check.field = FrameLengthField::Min;
            check.error = QCoreApplication::translate("StreamConfigDialog",
                    "Minimum frame length (%1 bytes) must not be greater "
                    "than maximum frame length (%2 bytes).")
                    .arg(minValue).arg(maxValue);
        }
    }

    return check;
}

struct FrameLengthFieldsEnabled {
    bool len = false;
    bool min = false;
    bool max = false;
};

// Which frame length fields the mode 'lenMode' (a StreamBase::FrameLengthMode
// value) uses; none for an unknown mode
inline FrameLengthFieldsEnabled frameLengthFieldsEnabled(int lenMode)
{
    FrameLengthFieldsEnabled e;

    switch (lenMode) {
    case StreamBase::e_fl_fixed:
        e.len = true;
        break;
    case StreamBase::e_fl_inc:
    case StreamBase::e_fl_dec:
    case StreamBase::e_fl_random:
        e.min = true;
        e.max = true;
        break;
    default:    // e_fl_imix and unknown modes use no field
        break;
    }
    return e;
}

#endif
