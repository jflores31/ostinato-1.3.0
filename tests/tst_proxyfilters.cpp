// Column filters of the stats proxy models after the QRegExp ->
// QRegularExpression port (found by qt-cpp-review, Agent 1):
//  - QRegExp::exactMatch let '.' match '\n'; the stream stats column titles
//    contain newlines ("Total\nTx Pkts"), so the filter must keep that.
//  - Qt 6 setFilterRegularExpression() only re-filters rows; changing the
//    column filter after setSourceModel() must still show/hide columns.
#include "portstatsproxymodel.h"
#include "streamstatsfiltermodel.h"

#include <QRegularExpression>
#include <QStandardItemModel>
#include <QtTest>

class TestProxyFilters : public QObject
{
    Q_OBJECT

private slots:
    void streamStatsTitlesWithNewlines();
    void streamStatsFilterChangeAfterSourceSet();
    void portStatsFilterChangeAfterSourceSet();
    void portStatsFilterFollowsUserChange();
    void streamStatsFilterFollowsTitleChange();
    void portStatNamesMatchRows();
};

namespace {

void setStreamStatsHeaders(QStandardItemModel &model)
{
    model.setColumnCount(4);
    model.setRowCount(1);
    model.setHorizontalHeaderLabels({"Port 0-1\nTx Pkts", "Port 0-1\nRx Pkts",
                                     "Total\nTx Pkts", "Avg\nJitter"});
}

} // namespace

void TestProxyFilters::streamStatsTitlesWithNewlines()
{
    QStandardItemModel source;
    setStreamStatsHeaders(source);

    StreamStatsFilterModel proxy;
    proxy.setColumnFilter("^(?!Port).*");   // StreamStatsWindow default
    proxy.setSourceModel(&source);
    QCOMPARE(proxy.columnCount(), 2);       // only the aggregate columns
}

void TestProxyFilters::streamStatsFilterChangeAfterSourceSet()
{
    QStandardItemModel source;
    setStreamStatsHeaders(source);

    StreamStatsFilterModel proxy;
    proxy.setColumnFilter("^(?!Port).*");
    proxy.setSourceModel(&source);

    proxy.setColumnFilter(".*");            // "Show details"
    QCOMPARE(proxy.columnCount(), 4);
    proxy.setColumnFilter("^(?!Port).*");
    QCOMPARE(proxy.columnCount(), 2);
}

void TestProxyFilters::portStatsFilterChangeAfterSourceSet()
{
    // Same row layout as PortStatsModel: the user is in row e_INFO_USER
    QStandardItemModel source(e_STAT_MAX, 3);
    for (int col = 0; col < 3; col++)
        source.setData(source.index(e_COMBO_STATE, col), "Link Up;Tx Off");
    source.setData(source.index(e_INFO_USER, 0), "alice");
    source.setData(source.index(e_INFO_USER, 1), "bob");
    source.setData(source.index(e_INFO_USER, 2), "alice");

    PortStatsProxyModel proxy;
    proxy.setSourceModel(&source);
    QCOMPARE(proxy.columnCount(), 3);       // default: match all

    proxy.setColumnFilter(QRegularExpression::escape("alice"));
    QCOMPARE(proxy.columnCount(), 2);
    proxy.setColumnFilter(".*");
    QCOMPARE(proxy.columnCount(), 3);
}

// QSortFilterProxyModel re-filters columns only on resets and column
// inserts, not on dataChanged(). PortStatsModel signals a port config change
// (e.g. the port reserved by another user) with headerDataChanged().
void TestProxyFilters::portStatsFilterFollowsUserChange()
{
    QStandardItemModel source(e_STAT_MAX, 3);
    source.setData(source.index(e_INFO_USER, 0), "alice");
    source.setData(source.index(e_INFO_USER, 1), "bob");
    source.setData(source.index(e_INFO_USER, 2), "alice");

    PortStatsProxyModel proxy;
    proxy.setSourceModel(&source);
    proxy.setColumnFilter(QRegularExpression::escape("alice"));
    QCOMPARE(proxy.columnCount(), 2);

    source.setData(source.index(e_INFO_USER, 1), "alice");
    source.setHeaderData(1, Qt::Horizontal, "Port 0-1");
    QCOMPARE(proxy.columnCount(), 3);

    source.setData(source.index(e_INFO_USER, 0), "bob");
    source.setHeaderData(0, Qt::Horizontal, "Port 0-0");
    QCOMPARE(proxy.columnCount(), 2);
}

void TestProxyFilters::streamStatsFilterFollowsTitleChange()
{
    QStandardItemModel source;
    setStreamStatsHeaders(source);

    StreamStatsFilterModel proxy;
    proxy.setColumnFilter("^(?!Port).*");
    proxy.setSourceModel(&source);
    QCOMPARE(proxy.columnCount(), 2);

    source.setHeaderData(2, Qt::Horizontal, "Port 0-2\nTx Pkts");
    QCOMPARE(proxy.columnCount(), 1);
}

void TestProxyFilters::portStatNamesMatchRows()
{
    QCOMPARE(PortStatName.size(), int(e_STAT_MAX));
    QCOMPARE(PortStatName.at(e_STAT_TX_FAILURES), "Send Failures");
}

QTEST_GUILESS_MAIN(TestProxyFilters)
#include "tst_proxyfilters.moc"
