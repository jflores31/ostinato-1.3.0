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

#ifndef _FIELD_FEEDBACK_H
#define _FIELD_FEEDBACK_H

#include <QList>
#include <QObject>
#include <QPointer>

#include <functional>

class QLabel;
class QLineEdit;

// Shows why a number field is not valid, in a label below the group of fields,
// once the user leaves the field. The message goes away as soon as the field is
// valid, or when its field is disabled. It also becomes the accessible
// description of the field at fault. It never blocks anything: the dialog's own
// check still runs on OK, Prev and Next.
// Used by the rate and number groups of the stream dialog and by the rate bar
// of the port.
class FieldFeedback : public QObject
{
    Q_OBJECT
public:
    // The reason 'text' is not valid; empty when it is valid
    using Check = std::function<QString(const QString &text)>;

    explicit FieldFeedback(QLabel *message, QObject *parent = nullptr);

    // Watches 'field' and checks it with 'check' when the user leaves it
    void addField(QLineEdit *field, Check check);

    // Shows 'error' for any field, watched or not, and makes it the one the
    // message is about
    void showError(QLineEdit *field, const QString &error);

    // Hides the message and empties the accessible descriptions
    void clear();

    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct Watched {
        QLineEdit *field;
        Check check;
    };

    void checkField(const Watched &w);
    void recheckIfOwner(QLineEdit *field);

    QLabel *message_;
    QList<Watched> fields_;
    QPointer<QLineEdit> owner_;   // the field the message is about
};

#endif
