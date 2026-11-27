/*
Copyright (C) 2016 Srivats P.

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

#ifndef _MAC_EDIT_H
#define _MAC_EDIT_H

#include <QLineEdit>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QStringList>

class MacEdit: public QLineEdit
{
public:
    MacEdit(QWidget *parent = 0);

    quint64 value() const;
    void setValue(quint64 val);

protected:
    void focusOutEvent(QFocusEvent *e) override;
};

inline MacEdit::MacEdit(QWidget *parent)
    : QLineEdit(parent)
{
    // Accept any common MAC format, with at most 12 hex digits:
    //   AA:BB:CC:DD:EE:FF  AA-BB-CC-DD-EE-FF  AA.BB.CC.DD.EE.FF
    //   AABB.CCDD.EEFF (Cisco)  AA BB CC DD EE FF  AABBCCDDEEFF
    QRegularExpression reMac("[:.\\- ]*(?:[0-9a-fA-F][:.\\- ]*){0,12}");
    setValidator(new QRegularExpressionValidator(reMac, this));
}

// Groups typed with fewer digits are padded on the left - to 4 digits for
// the 3 group Cisco format, to 2 otherwise - so "1" is 00:00:00:00:00:01
// and "0:1:2:3:4:5" is 00:01:02:03:04:05. Longer input keeps its first 12
// hex digits.
inline quint64 MacEdit::value() const
{
    const QStringList groups = text()
            .remove(QRegularExpression("[^0-9a-fA-F:.\\- ]"))
            .split(QRegularExpression("[:.\\- ]+"), Qt::SkipEmptyParts);
    const int width = (groups.size() == 3) ? 4 : 2;

    QString hex;
    for (const QString &group : groups)
        hex += group.rightJustified(width, QLatin1Char('0'));
    hex.truncate(12);

    return hex.toULongLong(nullptr, 16);
}

inline void MacEdit::setValue(quint64 val)
{
    setText(QString("%1").arg(val, 6*2, 16, QChar('0'))
        .replace(QRegularExpression("([0-9a-fA-F]{2}\\B)"), "\\1:").toUpper());
}

inline void MacEdit::focusOutEvent(QFocusEvent *e)
{
    // be helpful and show a well-formatted value on focus out
    setValue(value());
    QLineEdit::focusOutEvent(e);
}

#endif

