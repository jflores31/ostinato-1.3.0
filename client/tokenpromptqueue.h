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

#ifndef _TOKEN_PROMPT_QUEUE_H
#define _TOKEN_PROMPT_QUEUE_H

#include <QList>
#include <QObject>

// Asks for the token of one drone at a time: a session with several port
// groups that need a token must not open several dialogs at once. The owner
// calls request() for each port group that needs one, shows a prompt on
// promptNeeded() and calls finished() when the prompt is over.
class TokenPromptQueue : public QObject
{
    Q_OBJECT

public:
    explicit TokenPromptQueue(QObject *parent = nullptr);

    // Ignored if the port group is being asked or already waits
    void request(quint32 portGroupId);
    // The prompt in progress is over: asks the next one, if any
    void finished();

    bool isBusy() const { return busy_; }
    int queued() const { return int(queue_.size()); }

signals:
    void promptNeeded(quint32 portGroupId);

private:
    bool busy_ = false;
    quint32 current_ = 0;
    QList<quint32> queue_;
};

#endif
