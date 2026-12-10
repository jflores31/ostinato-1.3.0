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

#include "framelenfeedback.h"

#include "framelencheck.h"
#include "statuscolor.h"

#include <QComboBox>
#include <QFocusEvent>
#include <QLabel>
#include <QLineEdit>

FrameLengthFeedback::FrameLengthFeedback(QComboBox *mode, QLineEdit *len,
        QLineEdit *min, QLineEdit *max, QLabel *message, int minLen,
        int maxLen, QObject *parent)
    : QObject(parent), mode_(mode), len_(len), min_(min), max_(max),
      message_(message), minLen_(minLen), maxLen_(maxLen)
{
    message_->hide();

    for (QLineEdit *field : {len_, min_, max_}) {
        field->installEventFilter(this);
        connect(field, &QLineEdit::textChanged,
                this, &FrameLengthFeedback::recheckIfShown);
    }
    connect(mode_, &QComboBox::currentIndexChanged,
            this, &FrameLengthFeedback::recheckIfShown);
}

void FrameLengthFeedback::clear()
{
    message_->hide();
    len_->setAccessibleDescription(QString());
    min_->setAccessibleDescription(QString());
    max_->setAccessibleDescription(QString());
}

bool FrameLengthFeedback::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::FocusOut
            && (watched == len_ || watched == min_ || watched == max_)
            && static_cast<QFocusEvent*>(event)->reason()
                    != Qt::PopupFocusReason)
        check();
    return QObject::eventFilter(watched, event);
}

void FrameLengthFeedback::recheckIfShown()
{
    if (!message_->isHidden())
        check();
}

void FrameLengthFeedback::check()
{
    const FrameLengthCheck result = checkFrameLengthInput(
            mode_->currentIndex(), len_->text(), min_->text(), max_->text(),
            minLen_, maxLen_);

    if (result.field == FrameLengthField::None) {
        clear();
        return;
    }

    message_->setText(QString("<font color=\"%1\">%2</font>")
            .arg(statusColor(StatusColor::Error, message_).name(),
                 result.error.toHtmlEscaped()));
    message_->show();

    len_->setAccessibleDescription(
            result.field == FrameLengthField::Length ? result.error
                                                     : QString());
    min_->setAccessibleDescription(
            result.field == FrameLengthField::Min ? result.error : QString());
    max_->setAccessibleDescription(
            result.field == FrameLengthField::Max ? result.error : QString());
}
