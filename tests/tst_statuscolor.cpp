// statusColor() (common/statuscolor.h) colours success and error messages
// shown on labels (user script status, Apply hint). Fixed "green" and "red"
// had too little contrast on some themes; the colours must reach WCAG 2.2 AA
// for text (4.5:1) on every theme and Windows light/dark background.
#include "statuscolor.h"

#include "dirtyport.h"
#include "relativefont.h"

#include <QApplication>
#include <QLabel>
#include <QtTest>

#include <algorithm>
#include <utility>

Q_DECLARE_METATYPE(StatusColor)

namespace {

// WCAG 2.x contrast ratio
double contrast(const QColor &a, const QColor &b)
{
    const double la = relativeLuminance(a), lb = relativeLuminance(b);
    return ((std::max)(la, lb) + 0.05) / ((std::min)(la, lb) + 0.05);
}

} // namespace

class TestStatusColor : public QObject
{
    Q_OBJECT

private slots:
    void aaContrast_data();
    void aaContrast();
    void disabledWidgetKeepsColor();
    void dirtyPortDataRoles();
    void relativeFontStyleSizes();
};

void TestStatusColor::aaContrast_data()
{
    QTest::addColumn<QString>("background");
    QTest::addColumn<QString>("text");
    QTest::addColumn<StatusColor>("status");

    // Window background and text colour of each theme and system palette
    const QList<std::pair<QString, QString>> palettes = {
        {"#f0f0f0", "#000000"}, {"#ffffff", "#000000"},     // Windows light
        {"#202020", "#ffffff"}, {"#2b2b2b", "#ffffff"},     // Windows dark, fluent-dark
        {"#f3f3f3", "#1a1a1a"}, {"#f9f9f9", "#1a1a1a"},     // fluent-light
        {"#31363b", "#ffffff"}, {"#232629", "#ffffff"},     // material-dark
        {"#ffffff", "#555555"},                             // material-light
        {"#19232d", "#e0e1e3"}, {"#fafafa", "#19232d"},     // qds-dark, qds-light
        // saturated text of high contrast palettes: light despite an HSL
        // lightness below 50%
        {"#000000", "#ffff00"}, {"#000000", "#00ff00"},
    };
    for (const auto &p : palettes) {
        QTest::addRow("success, %s on %s", qPrintable(p.second), qPrintable(p.first))
                << p.first << p.second << StatusColor::Success;
        QTest::addRow("error, %s on %s", qPrintable(p.second), qPrintable(p.first))
                << p.first << p.second << StatusColor::Error;
    }
}

void TestStatusColor::aaContrast()
{
    QFETCH(QString, background);
    QFETCH(QString, text);
    QFETCH(StatusColor, status);

    QLabel label;
    QPalette palette = label.palette();
    palette.setColor(QPalette::Window, QColor(background));
    palette.setColor(QPalette::WindowText, QColor(text));
    label.setPalette(palette);

    const QColor color = statusColor(status, &label);
    QVERIFY(color.isValid());
    const double ratio = contrast(color, QColor(background));
    QVERIFY2(ratio >= 4.5, qPrintable(QString("%1 on %2: %3:1")
                                      .arg(color.name(), background)
                                      .arg(ratio, 0, 'f', 2)));
}

// A disabled widget (or one in a disabled window) has grey text that may be
// on the other side of mid grey than its Active text: the background is
// the same, so is the colour
void TestStatusColor::disabledWidgetKeepsColor()
{
    QLabel label;
    QPalette palette = label.palette();
    palette.setColor(QPalette::Window, QColor("#202020"));
    palette.setColor(QPalette::Active, QPalette::WindowText, Qt::white);
    palette.setColor(QPalette::Inactive, QPalette::WindowText, Qt::white);
    palette.setColor(QPalette::Disabled, QPalette::WindowText, QColor("#7a7a7a"));
    label.setPalette(palette);

    const QColor enabled = statusColor(StatusColor::Error, &label);
    label.setEnabled(false);
    QCOMPARE(statusColor(StatusColor::Error, &label), enabled);
    QVERIFY(contrast(enabled, QColor("#202020")) >= 4.5);
}

// A port with changes not applied: its colour and a tooltip that says why
void TestStatusColor::dirtyPortDataRoles()
{
    const QColor c("#c42b1c");

    const QVariant brush = dirtyPortData(true, Qt::ForegroundRole, c);
    QVERIFY(brush.canConvert<QBrush>());
    QCOMPARE(brush.value<QBrush>().color(), c);

    const QVariant tip = dirtyPortData(true, Qt::ToolTipRole, c);
    QVERIFY(tip.toString().contains("click Apply"));

    QVERIFY(!dirtyPortData(false, Qt::ForegroundRole, c).isValid());
    QVERIFY(!dirtyPortData(false, Qt::ToolTipRole, c).isValid());
    QVERIFY(!dirtyPortData(true, Qt::DisplayRole, c).isValid());
}

// Sizes relative to the application font, rounded to one decimal
void TestStatusColor::relativeFontStyleSizes()
{
    QCOMPARE(relativeFontStyle(9, 14.0 / 9.0, 600),
             QString("font-size: 14pt; font-weight: 600;"));
    QCOMPARE(relativeFontStyle(9, 10.0 / 9.0), QString("font-size: 10pt;"));
    QCOMPARE(relativeFontStyle(12, 14.0 / 9.0, 600),
             QString("font-size: 18.7pt; font-weight: 600;"));
}

int main(int argc, char *argv[])
{
    // Widgets are created without showing them; no display needed
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestStatusColor test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_statuscolor.moc"
