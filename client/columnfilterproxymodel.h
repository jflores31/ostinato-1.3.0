/*
Copyright (C) 2010 Srivats P.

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

#ifndef _COLUMN_FILTER_PROXY_MODEL_H
#define _COLUMN_FILTER_PROXY_MODEL_H

#include <QRegularExpression>
#include <QSortFilterProxyModel>

// Base of the stats proxies that show only the columns whose text (chosen
// by the subclass in columnFilterText()) fully matches a pattern.
//
// The pattern is kept apart from filterRegularExpression() because in Qt 6
// setFilterRegularExpression() re-filters rows only. QSortFilterProxyModel
// re-filters columns only on resets and column inserts, not on dataChanged()
// or headerDataChanged(), so a horizontal headerDataChanged() of the source
// (how PortStatsModel signals a port config change, its user included)
// re-filters them here.
class ColumnFilterProxyModel : public QSortFilterProxyModel
{
    Q_OBJECT
public:
    explicit ColumnFilterProxyModel(QObject *parent = nullptr)
        : QSortFilterProxyModel(parent)
    {
        setColumnFilter(".*");
    }

    void setColumnFilter(const QString &pattern)
    {
        // QRegExp::exactMatch() also let '.' match newlines, which stream
        // stats titles contain ("Total\nTx Pkts")
        beginFilterChange();
        columnFilter_ = QRegularExpression(
                QRegularExpression::anchoredPattern(pattern),
                QRegularExpression::DotMatchesEverythingOption);
        endFilterChange(QSortFilterProxyModel::Direction::Columns);
    }

    void setSourceModel(QAbstractItemModel *model) override
    {
        if (sourceModel())
            disconnect(sourceModel(), &QAbstractItemModel::headerDataChanged,
                       this, &ColumnFilterProxyModel::onSourceHeaderDataChanged);
        QSortFilterProxyModel::setSourceModel(model);
        if (model)
            connect(model, &QAbstractItemModel::headerDataChanged,
                    this, &ColumnFilterProxyModel::onSourceHeaderDataChanged);
    }

protected:
    // Text of sourceColumn that the column filter is matched against
    virtual QString columnFilterText(int sourceColumn,
                                     const QModelIndex &sourceParent) const = 0;

    bool filterAcceptsColumn(int sourceColumn,
                             const QModelIndex &sourceParent) const override
    {
        return columnFilter_.match(columnFilterText(sourceColumn, sourceParent))
                    .hasMatch();
    }

private slots:
    void onSourceHeaderDataChanged(Qt::Orientation orientation,
                                   int /*first*/, int /*last*/)
    {
        if (orientation == Qt::Horizontal) {
            beginFilterChange();
            endFilterChange(QSortFilterProxyModel::Direction::Columns);
        }
    }

private:
    QRegularExpression columnFilter_;
};

#endif
