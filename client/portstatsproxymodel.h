/*
Copyright (C) 2015 Srivats P.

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

#ifndef _PORT_STATS_PROXY_MODEL_H
#define _PORT_STATS_PROXY_MODEL_H

#include "columnfilterproxymodel.h"
#include "portstatsmodel.h"

#include <QSet>

// setColumnFilter() shows only the port columns whose user (row
// e_INFO_USER) fully matches the pattern
class PortStatsProxyModel : public ColumnFilterProxyModel
{
    Q_OBJECT
public:
    PortStatsProxyModel(QSet<int> hiddenRows = QSet<int>(),
                        QObject *parent = 0)
        : ColumnFilterProxyModel(parent), hiddenRows_(hiddenRows)
    {
    }

protected:
    QString columnFilterText(int sourceColumn,
                             const QModelIndex &sourceParent) const override
    {
        return sourceModel()->data(sourceModel()->index(e_INFO_USER,
                                                        sourceColumn,
                                                        sourceParent))
                    .toString();
    }
    bool filterAcceptsRow(int sourceRow,
                          const QModelIndex &/*sourceParent*/) const override
    {
        return !hiddenRows_.contains(sourceRow);
    }
private:
    QSet<int> hiddenRows_;
};

#endif

