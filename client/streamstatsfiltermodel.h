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

#include "columnfilterproxymodel.h"

// setColumnFilter() shows only the columns whose header title fully matches
// the pattern
class StreamStatsFilterModel : public ColumnFilterProxyModel
{
    Q_OBJECT
public:
    StreamStatsFilterModel(QObject *parent = 0)
        : ColumnFilterProxyModel(parent)
    {
    }

protected:
    QString columnFilterText(int sourceColumn,
                             const QModelIndex &/*sourceParent*/) const override
    {
        return sourceModel()->headerData(sourceColumn, Qt::Horizontal)
                    .toString();
    }
    bool filterAcceptsRow(int /*sourceRow*/,
                          const QModelIndex &/*sourceParent*/) const override
    {
        return true;
    }
};

#endif

