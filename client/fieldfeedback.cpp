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

#include "fieldfeedback.h"

#include "statuscolor.h"

#include <QEvent>
#include <QFocusEvent>
#include <QLabel>
#include <QLineEdit>

FieldFeedback::FieldFeedback(QLabel *message, QObject *parent)
    : QObject(parent), message_(message)
{
    message_->hide();
}

void FieldFeedback::addField(QLineEdit *field, Check check)
{
    fields_.append({field, std::move(check)});
    field->installEventFilter(this);
    connect(field, &QLineEdit::textChanged, this,
            [this, field]() { recheckIfOwner(field); });
}

void FieldFeedback::showError(QLineEdit *field, const QString &error)
{
    // The previous owner may be a field that is not watched
    if (owner_ && owner_ != field)
        owner_->setAccessibleDescription(QString());

    owner_ = field;
    message_->setText(QString("<font color=\"%1\">%2</font>")
            .arg(statusColor(StatusColor::Error, message_).name(),
                 error.toHtmlEscaped()));
    message_->show();

    for (const Watched &other : std::as_const(fields_))
        other.field->setAccessibleDescription(QString());
    field->setAccessibleDescription(error);
}

void FieldFeedback::clear()
{
    if (owner_)
        owner_->setAccessibleDescription(QString());
    owner_ = nullptr;
    message_->hide();
    for (const Watched &w : std::as_const(fields_))
        w.field->setAccessibleDescription(QString());
}

bool FieldFeedback::eventFilter(QObject *watched, QEvent *event)
{
    for (const Watched &w : std::as_const(fields_)) {
        if (w.field != watched)
            continue;

        if (event->type() == QEvent::FocusOut && w.field->isEnabled()
                && static_cast<QFocusEvent*>(event)->reason()
                        != Qt::PopupFocusReason)
            checkField(w);
        else if (event->type() == QEvent::EnabledChange
                && !w.field->isEnabled() && owner_ == w.field)
            clear();
        break;
    }
    return QObject::eventFilter(watched, event);
}

void FieldFeedback::recheckIfOwner(QLineEdit *field)
{
    if (owner_ != field || message_->isHidden())
        return;
    for (const Watched &w : std::as_const(fields_)) {
        if (w.field == field) {
            checkField(w);
            return;
        }
    }
}

void FieldFeedback::checkField(const Watched &w)
{
    const QString error = w.check(w.field->text());

    if (error.isEmpty()) {
        if (owner_ == w.field)
            clear();
        return;
    }

    showError(w.field, error);
}
