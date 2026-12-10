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

#ifndef _COUNT_CHECK_H
#define _COUNT_CHECK_H

#include <QCoreApplication>
#include <QLocale>
#include <QString>

// Checks of the packet and burst counts the stream dialog reads: a whole
// number from 1 to 4294967295 (the stream stores them in 32 bits)

enum class CountField { Packets, Bursts, PacketsPerBurst };

struct CountCheck {
    bool ok = false;
    quint32 value = 0;  // when ok
    QString error;      // empty when ok
};

// The reason shown for a count that is not valid, with the limit in 'locale'
inline QString countInputError(CountField field, const QLocale &locale)
{
    const QString limit = locale.toString(quint64(0xFFFFFFFFu));

    switch (field) {
    case CountField::Packets:
        return QCoreApplication::translate("StreamConfigDialog",
                "Number of packets must be a whole number from 1 to %1.")
                .arg(limit);
    case CountField::Bursts:
        return QCoreApplication::translate("StreamConfigDialog",
                "Number of bursts must be a whole number from 1 to %1.")
                .arg(limit);
    case CountField::PacketsPerBurst:
        return QCoreApplication::translate("StreamConfigDialog",
                "Packets per burst must be a whole number from 1 to %1.")
                .arg(limit);
    }
    return QString();
}

// A count typed in a field: a whole number in 'locale' (QLocale::toULongLong,
// which ignores spaces at the ends and only accepts correctly placed group
// separators; never XLocale) from 1 to 4294967295
inline CountCheck checkCountInput(const QString &text, CountField field,
                                  const QLocale &locale = QLocale())
{
    CountCheck check;
    bool ok = false;
    const quint64 value = locale.toULongLong(text, &ok);

    if (ok && value >= 1 && value <= 0xFFFFFFFFu) {
        check.ok = true;
        check.value = quint32(value);
    } else {
        check.error = countInputError(field, locale);
    }
    return check;
}

#endif
