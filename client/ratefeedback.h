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

#ifndef _RATE_FEEDBACK_H
#define _RATE_FEEDBACK_H

#include <QList>
#include <QObject>

class QLabel;
class QLineEdit;
struct ExactRate;

// Shows why a rate field of the stream dialog is not valid, in a label below
// the rate group, once the user leaves the field. The message goes away as soon
// as the field is valid, or when its field is disabled. It also becomes the
// accessible description of the field at fault. It never blocks anything: the
// dialog's own check still runs on OK, Prev and Next.
class RateFeedback : public QObject
{
    Q_OBJECT
public:
    explicit RateFeedback(QLabel *message, QObject *parent = nullptr);

    // Watches 'field'; 'shown' holds the text the dialog put there and the
    // exact value behind it, and must outlive this object
    void addField(QLineEdit *field, const ExactRate *shown);

    // Hides the message and empties the accessible descriptions
    void clear();

    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct Watched {
        QLineEdit *field;
        const ExactRate *shown;
    };

    void check(const Watched &w);
    void recheckIfOwner(QLineEdit *field);

    QLabel *message_;
    QList<Watched> fields_;
    QLineEdit *owner_ = nullptr;   // the field the message is about
};

#endif
