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

#include "tokenpromptqueue.h"

TokenPromptQueue::TokenPromptQueue(QObject *parent)
    : QObject(parent)
{
}

void TokenPromptQueue::request(quint32 portGroupId)
{
    if ((busy_ && current_ == portGroupId) || queue_.contains(portGroupId))
        return;

    if (busy_) {
        queue_.append(portGroupId);
        return;
    }

    busy_ = true;
    current_ = portGroupId;
    emit promptNeeded(portGroupId);
}

void TokenPromptQueue::finished()
{
    busy_ = false;
    if (queue_.isEmpty())
        return;

    busy_ = true;
    current_ = queue_.takeFirst();
    emit promptNeeded(current_);
}
