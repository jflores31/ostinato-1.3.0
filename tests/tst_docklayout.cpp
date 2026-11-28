// arrangeBottomTabbedDocks() (client/docklayout.cpp) puts the port stats and
// logs docks back in their default place: the constructor docks them, then
// the default layout is applied again once the window is shown, and View >
// Restore Defaults applies it after the user moved them.
//
// Re-adding a dock that was already tabified left, with Qt 6.8, an empty dock
// tab bar visible over the real one: with the themes whose QWidget background
// is opaque (material, qds) the dock tabs looked blank.
#include "docklayout.h"

#include <QApplication>
#include <QDockWidget>
#include <QLabel>
#include <QMainWindow>
#include <QTabBar>
#include <QtTest>

namespace {

void settle()
{
    for (int i = 0; i < 10; i++) {
        QCoreApplication::processEvents();
        QTest::qWait(10);
    }
}

// Visible dock tab bars of window (QMainWindow keeps them as children)
QList<QTabBar*> visibleTabBars(QMainWindow *window)
{
    QList<QTabBar*> bars;
    for (QTabBar *bar : window->findChildren<QTabBar*>(Qt::FindDirectChildrenOnly))
        if (bar->isVisible())
            bars << bar;
    return bars;
}

QString describe(const QList<QTabBar*> &bars)
{
    QStringList list;
    for (QTabBar *bar : bars) {
        QStringList tabs;
        for (int i = 0; i < bar->count(); i++)
            tabs << bar->tabText(i);
        list << QString("[%1 at %2,%3]").arg(tabs.join('|'))
                    .arg(bar->x()).arg(bar->y());
    }
    return list.join(' ');
}

struct Window {
    QMainWindow main;
    QDockWidget *stats;
    QDockWidget *logs;

    // Like the MainWindow constructor
    Window()
    {
        logs = new QDockWidget("Logs", &main);
        logs->setObjectName("logsDock");
        logs->setWidget(new QLabel("logs"));
        stats = new QDockWidget("Port Statistics", &main);
        stats->setObjectName("statsDock");
        stats->setWidget(new QLabel("stats"));
        main.setCentralWidget(new QLabel("ports"));
        main.addDockWidget(Qt::BottomDockWidgetArea, stats);
        main.addDockWidget(Qt::BottomDockWidgetArea, logs);
        main.tabifyDockWidget(stats, logs);
        stats->show();
        stats->raise();
        main.resize(800, 600);
        main.show();
        settle();
    }
};

} // namespace

class TestDockLayout : public QObject
{
    Q_OBJECT

private slots:
    void defaultLayoutAtStartup();
    void restoreDefaultsAfterMove_data();
    void restoreDefaultsAfterMove();
};

// One visible dock tab bar, the one with the tabs, port stats current
static void checkDefaultLayout(Window &w)
{
    const QList<QTabBar*> bars = visibleTabBars(&w.main);
    QVERIFY2(bars.size() == 1, qPrintable("visible dock tab bars: " + describe(bars)));
    QCOMPARE(bars.first()->count(), 2);
    QCOMPARE(bars.first()->tabText(bars.first()->currentIndex()),
             QString("Port Statistics"));
    QCOMPARE(w.main.dockWidgetArea(w.stats), Qt::BottomDockWidgetArea);
    QVERIFY(w.main.tabifiedDockWidgets(w.stats).contains(w.logs));
}

void TestDockLayout::defaultLayoutAtStartup()
{
    Window w;
    arrangeBottomTabbedDocks(&w.main, w.stats, {w.logs}, 200);
    settle();
    checkDefaultLayout(w);
}

void TestDockLayout::restoreDefaultsAfterMove_data()
{
    QTest::addColumn<int>("move");
    QTest::newRow("logs floating") << 0;
    QTest::newRow("logs in the right area") << 1;
    QTest::newRow("stats floating") << 2;
    QTest::newRow("already in place") << 3;
}

void TestDockLayout::restoreDefaultsAfterMove()
{
    QFETCH(int, move);

    Window w;
    arrangeBottomTabbedDocks(&w.main, w.stats, {w.logs}, 200);   // startup
    settle();
    switch (move) {
    case 0: w.logs->setFloating(true); break;
    case 1: w.main.addDockWidget(Qt::RightDockWidgetArea, w.logs); break;
    case 2: w.stats->setFloating(true); break;
    case 3: break;
    }
    settle();

    arrangeBottomTabbedDocks(&w.main, w.stats, {w.logs}, 200);   // Restore Defaults
    settle();
    checkDefaultLayout(w);
}

int main(int argc, char *argv[])
{
    // Real top-level window, without a display
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestDockLayout test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_docklayout.moc"
