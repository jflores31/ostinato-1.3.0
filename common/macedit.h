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
#include <QStringList>
#include <QValidator>

class MacEdit: public QLineEdit
{
public:
    MacEdit(QWidget *parent = 0);

    quint64 value() const;
    void setValue(quint64 val);

protected:
    void focusOutEvent(QFocusEvent *e) override;

private:
    class Validator;

    static QString hexDigits(const QString &text);
};

// Accepts any common MAC format:
//   AA:BB:CC:DD:EE:FF  AA-BB-CC-DD-EE-FF  AA.BB.CC.DD.EE.FF
//   AABB.CCDD.EEFF (Cisco)  AA BB CC DD EE FF  AABBCCDDEEFF
// as long as it stands for at most 12 hex digits once short groups are
// padded, so that value() never drops a digit the user typed
class MacEdit::Validator : public QValidator
{
public:
    using QValidator::QValidator;

    State validate(QString &input, int &/*pos*/) const override
    {
        static const QRegularExpression macChars(
                QRegularExpression::anchoredPattern("[0-9a-fA-F:.\\- ]*"));
        if (!macChars.match(input).hasMatch())
            return Invalid;
        return (MacEdit::hexDigits(input).size() <= 12) ? Acceptable : Invalid;
    }
};

inline MacEdit::MacEdit(QWidget *parent)
    : QLineEdit(parent)
{
    setValidator(new Validator(this));
}

// Groups typed with fewer digits are padded on the left - to 4 digits for
// the Cisco format (3 groups separated by dots only), to 2 otherwise - so
// "1" is 00:00:00:00:00:01, "0:1:2:3:4:5" is 00:01:02:03:04:05 and "1.2.3"
// is 00:01:00:02:00:03. Anything but hex digits and separators is ignored.
inline QString MacEdit::hexDigits(const QString &text)
{
    static const QRegularExpression notMacChars("[^0-9a-fA-F:.\\- ]");
    static const QRegularExpression separators("[:.\\- ]+");
    static const QRegularExpression byteSeparators("[:\\- ]");

    const QString mac = QString(text).remove(notMacChars).trimmed();
    const QStringList groups = mac.split(separators, Qt::SkipEmptyParts);
    const bool cisco = (groups.size() == 3) && !mac.contains(byteSeparators);
    const int width = cisco ? 4 : 2;

    QString hex;
    for (const QString &group : groups)
        hex += group.rightJustified(width, QLatin1Char('0'));
    return hex;
}

// The validator does not check text set with setText(): if that is longer,
// its first 12 hex digits are used
inline quint64 MacEdit::value() const
{
    return hexDigits(text()).left(12).toULongLong(nullptr, 16);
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

