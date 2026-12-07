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

#ifndef _FRAME_LEN_FEEDBACK_H
#define _FRAME_LEN_FEEDBACK_H

#include <QObject>

class QComboBox;
class QLabel;
class QLineEdit;

// Shows why the frame length fields of the stream dialog are not valid, in a
// label next to them, once the user leaves a field. The message goes away as
// soon as the values are valid. It also becomes the accessible description of
// the field at fault. It never blocks anything: the dialog's own check still
// runs on OK, Prev and Next.
class FrameLengthFeedback : public QObject
{
    Q_OBJECT
public:
    FrameLengthFeedback(QComboBox *mode, QLineEdit *len, QLineEdit *min,
                        QLineEdit *max, QLabel *message, int minLen,
                        int maxLen, QObject *parent = nullptr);

    // Hides the message and clears the accessible descriptions
    void clear();

    bool eventFilter(QObject *watched, QEvent *event) override;

private slots:
    void recheckIfShown();

private:
    void check();

    QComboBox *mode_;
    QLineEdit *len_;
    QLineEdit *min_;
    QLineEdit *max_;
    QLabel *message_;
    int minLen_;
    int maxLen_;
};

#endif
