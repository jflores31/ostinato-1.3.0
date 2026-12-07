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

#include "ratefeedback.h"

#include "ratecalc.h"
#include "statuscolor.h"

#include <QEvent>
#include <QFocusEvent>
#include <QLabel>
#include <QLineEdit>

RateFeedback::RateFeedback(QLabel *message, QObject *parent)
    : QObject(parent), message_(message)
{
    message_->hide();
}

void RateFeedback::addField(QLineEdit *field, const ExactRate *shown)
{
    fields_.append({field, shown});
    field->installEventFilter(this);
    connect(field, &QLineEdit::textChanged, this,
            [this, field]() { recheckIfOwner(field); });
}

void RateFeedback::clear()
{
    owner_ = nullptr;
    message_->hide();
    for (const Watched &w : std::as_const(fields_))
        w.field->setAccessibleDescription(QString());
}

bool RateFeedback::eventFilter(QObject *watched, QEvent *event)
{
    for (const Watched &w : std::as_const(fields_)) {
        if (w.field != watched)
            continue;

        if (event->type() == QEvent::FocusOut && w.field->isEnabled()
                && static_cast<QFocusEvent*>(event)->reason()
                        != Qt::PopupFocusReason)
            check(w);
        else if (event->type() == QEvent::EnabledChange
                && !w.field->isEnabled() && owner_ == w.field)
            clear();
        break;
    }
    return QObject::eventFilter(watched, event);
}

void RateFeedback::recheckIfOwner(QLineEdit *field)
{
    if (owner_ != field || message_->isHidden())
        return;
    for (const Watched &w : std::as_const(fields_)) {
        if (w.field == field) {
            check(w);
            return;
        }
    }
}

void RateFeedback::check(const Watched &w)
{
    const RateCheck result = w.shown->check(w.field->text());

    if (result.ok) {
        if (owner_ == w.field)
            clear();
        return;
    }

    owner_ = w.field;
    message_->setText(QString("<font color=\"%1\">%2</font>")
            .arg(statusColor(StatusColor::Error, message_).name(),
                 result.error.toHtmlEscaped()));
    message_->show();

    for (const Watched &other : std::as_const(fields_))
        other.field->setAccessibleDescription(
                other.field == w.field ? result.error : QString());
}
