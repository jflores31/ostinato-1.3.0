/*
Copyright (C) 2018 Srivats P.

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

#ifndef _ICON_ONLY_DELEGATE
#define _ICON_ONLY_DELEGATE

#include <QStyledItemDelegate>

class IconOnlyDelegate : public QStyledItemDelegate
{
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const
    {
        QStyledItemDelegate::paint(painter, option, index);
        QIcon icon = qvariant_cast<QIcon>(index.data(Qt::DecorationRole));
        if (icon.isNull())
            return;
        int sz = qMin(option.rect.height(), option.rect.width()) - 4;
        if (sz < 1) sz = 1;
        QPixmap px = icon.pixmap(sz, sz);
        int x = option.rect.left() + (option.rect.width()  - px.width())  / 2;
        int y = option.rect.top()  + (option.rect.height() - px.height()) / 2;
        painter->drawPixmap(x, y, px);
    }

    QString displayText(const QVariant&, const QLocale&) const
    {
        return QString();
    }
};

#endif

