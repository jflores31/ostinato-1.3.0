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

#include <QApplication>
#include <QIcon>
#include <QPainter>
#include <QStyle>
#include <QStyledItemDelegate>

// Draws only the decoration of an item - e.g. the composite port status
// pixmap of PortStatsModel - scaled down to fit the cell (keeping its aspect
// ratio) and centered. The item's text is neither drawn nor taken into
// account by sizeHint().
class IconOnlyDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        QStyleOptionViewItem opt = option;
        initStyleOption(&opt, index);   // QPixmap/QImage/QIcon -> opt.icon

        const QIcon icon = opt.icon;
        const QSize natural = opt.decorationSize;

        // Background, selection and focus only (initStyleOption() has
        // already dropped the text)
        opt.features &= ~QStyleOptionViewItem::HasDecoration;
        opt.icon = QIcon();
        const QWidget *widget = opt.widget;
        QStyle *style = widget ? widget->style() : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, widget);

        if (icon.isNull() || natural.isEmpty())
            return;

        const QRect room = opt.rect.adjusted(2, 2, -2, -2);
        QSize size = natural;
        if ((size.width() > room.width()) || (size.height() > room.height()))
            size = natural.scaled(room.size(), Qt::KeepAspectRatio);
        if (size.isEmpty())
            return;

        const QIcon::Mode mode = !(opt.state & QStyle::State_Enabled)
                ? QIcon::Disabled
                : (opt.state & QStyle::State_Selected) ? QIcon::Selected
                                                       : QIcon::Normal;
        // QIcon::paint() honours the device pixel ratio of the painter
        icon.paint(painter, QStyle::alignedRect(opt.direction, Qt::AlignCenter,
                                                size, opt.rect),
                   Qt::AlignCenter, mode);
    }

protected:
    // Without the text here, sizeHint() - used to fit the column to its
    // contents, e.g. on a double click on the header handle - ignores it too
    void initStyleOption(QStyleOptionViewItem *option,
                         const QModelIndex &index) const override
    {
        QStyledItemDelegate::initStyleOption(option, index);
        option->features &= ~QStyleOptionViewItem::HasDisplay;
        option->text.clear();
    }
};

#endif

