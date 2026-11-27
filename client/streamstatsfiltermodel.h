/*
Copyright (C) 2017 Srivats P.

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

#ifndef _STREAM_STATS_FILTER_MODEL_H
#define _STREAM_STATS_FILTER_MODEL_H

#include <QRegularExpression>
#include <QSortFilterProxyModel>

class StreamStatsFilterModel : public QSortFilterProxyModel
{
    Q_OBJECT
public:
    StreamStatsFilterModel(QObject *parent = 0)
        : QSortFilterProxyModel(parent)
    {
        setColumnFilter(".*");
    }

    // Shows only the columns whose header title fully matches pattern.
    // Kept apart from filterRegularExpression() because in Qt 6
    // setFilterRegularExpression() re-filters rows only.
    void setColumnFilter(const QString &pattern)
    {
        // The titles contain newlines ("Total\nTx Pkts") and
        // QRegExp::exactMatch() let '.' match them
        columnFilter_ = QRegularExpression(
                QRegularExpression::anchoredPattern(pattern),
                QRegularExpression::DotMatchesEverythingOption);
        invalidateColumnsFilter();
    }

protected:
    bool filterAcceptsColumn(int sourceColumn,
                             const QModelIndex &/*sourceParent*/) const override
    {
        QString title = sourceModel()->headerData(sourceColumn, Qt::Horizontal)
                                            .toString();
        return columnFilter_.match(title).hasMatch();
    }
    bool filterAcceptsRow(int /*sourceRow*/,
                          const QModelIndex &/*sourceParent*/) const override
    {
        return true;
    }
private:
    QRegularExpression columnFilter_;
};

#endif

