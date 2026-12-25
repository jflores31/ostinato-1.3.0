// ThemeManager (client/thememanager.cpp) applies the themes that CMake builds
// next to the executables (themes/<name>.qss + .rcc): while a theme is on, the
// Fusion style and the link colour the theme declares; without one, the
// native style and palettes back. Only the theme's own resource is registered,
// and a theme saved in the settings gives no warning at startup.
//
// The class specific palettes come from the platform theme. Neither
// offscreen, the default here, nor windows (QT_QPA_PLATFORM=windows) set up
// any for these classes at the time of writing: that check guards platforms
// that do.
#include "thememanager.h"
#include "settings.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QGroupBox>
#include <QLabel>
#include <QFontDatabase>
#include <QHeaderView>
#include <QLineEdit>
#include <QListWidget>
#include <QLoggingCategory>
#include <QPalette>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSettings>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QStyle>
#include <QTableView>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QToolBox>
#include <QToolButton>
#include <QtTest>

QSettings *appSettings = nullptr;

namespace {

QStringList messages;

void recordMessage(QtMsgType, const QMessageLogContext &, const QString &msg)
{
    messages << msg;
}

// Records the log messages - qDebug() included - while in scope
class MessageRecorder
{
public:
    MessageRecorder()
    {
        messages.clear();
        previous_ = qInstallMessageHandler(recordMessage);
    }
    ~MessageRecorder() { qInstallMessageHandler(previous_); }

private:
    QtMessageHandler previous_;
};

const char *const kPaletteClasses[] = {
    "QAbstractButton", "QPushButton", "QToolButton", "QComboBox", "QMenu",
    "QMenuBar", "QHeaderView", "QAbstractItemView", "QLabel", "QLineEdit",
    "QTextEdit", "QTabBar", "QDockWidget", "QToolTip", "QMessageBox"};

bool writeFile(const QString &path, const QByteArray &contents)
{
    QFile file(path);
    return file.open(QFile::WriteOnly) && (file.write(contents) == contents.size());
}

// Counts the StyleChange events of the widgets it is installed on: setting
// the application style sheet sends one to every widget, which is repolished
class StyleChangeCounter : public QObject
{
public:
    int count = 0;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::StyleChange)
            count++;
        return QObject::eventFilter(watched, event);
    }
};

double contrastRatio(const QColor &a, const QColor &b)
{
    auto luminance = [](const QColor &color) {
        auto channel = [](double c) {
            return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * channel(color.redF()) + 0.7152 * channel(color.greenF())
                + 0.0722 * channel(color.blueF());
    };
    const double la = luminance(a), lb = luminance(b);
    return (qMax(la, lb) + 0.05) / (qMin(la, lb) + 0.05);
}

// How well the boundary of rect (in image) stands out: for each side, the
// background just outside the middle of that side against the first pixels
// inside it (a border, or the fill), the best of them - a field underlined
// only, or with a strong bottom stroke, is told apart by that side
double boundaryContrast(const QImage &image, const QRect &rect)
{
    struct Side { QPoint edge; QPoint inward; };
    const QPoint c = rect.center();
    const Side sides[] = {
        {QPoint(rect.left(), c.y()), QPoint(1, 0)},
        {QPoint(rect.right(), c.y()), QPoint(-1, 0)},
        {QPoint(c.x(), rect.top()), QPoint(0, 1)},
        {QPoint(c.x(), rect.bottom()), QPoint(0, -1)},
    };
    double best = 1.0;
    for (const Side &side : sides) {
        const QColor outside = image.pixelColor(side.edge - 2 * side.inward);
        for (int i = 0; i < 4; i++)
            best = qMax(best, contrastRatio(
                    outside, image.pixelColor(side.edge + i * side.inward)));
    }
    return best;
}

// What widget draws, on the same background whatever its parent: grab()
// would first fill with the Window colour of the widget's palette, which
// it inherits from the parent
QImage drawn(QWidget *widget)
{
    QImage image(widget->size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::magenta);
    widget->render(&image, QPoint(), QRegion(), QWidget::DrawChildren);
    return image;
}

} // namespace

class TestThemeManager : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void init();
    void cleanup();
    void listsShippedThemes();
    void appliesThemeLook_data();
    void appliesThemeLook();
    void registersOnlyCurrentTheme();
    void defaultRestoresNativeLook();
    void missingThemeRestoresNativeLook();
    void linkColorDeclarations();
    void savedThemeAtStartupGivesNoWarning();
    void sameThemeIsNotAppliedAgain();
    void themesFollowSystemFontSize_data();
    void themesFollowSystemFontSize();
    void toolBoxPagesLookAsElsewhere_data();
    void toolBoxPagesLookAsElsewhere();
    void inputBoundariesContrast_data();
    void inputBoundariesContrast();
    void streamStatsHeadersFit_data();
    void streamStatsHeadersFit();

private:
    QTemporaryDir dir_;
    QString nativeStyle_;
    QColor nativeLink_;
    QHash<QByteArray, QPalette> nativeClassPalettes_;
};

void TestThemeManager::initTestCase()
{
    // ThemeManager logs with qDebug(): make sure the checks see it
    QLoggingCategory::setFilterRules(QStringLiteral("default.debug=true"));
    QVERIFY(dir_.isValid());
    appSettings = new QSettings(dir_.filePath("ostinato.ini"),
                                QSettings::IniFormat);
    // Any style but Fusion stands for the native one
    QApplication::setStyle("Windows");
    nativeStyle_ = QApplication::style()->name();
    nativeLink_ = QApplication::palette().color(QPalette::Link);
    for (const char *className : kPaletteClasses)
        nativeClassPalettes_.insert(className, QApplication::palette(className));
    QVERIFY(QFile::exists(QCoreApplication::applicationDirPath()
                          + "/themes/fluent-dark.rcc"));
}

void TestThemeManager::cleanupTestCase()
{
    delete appSettings;
    appSettings = nullptr;
}

void TestThemeManager::init()
{
    appSettings->remove(kThemeKey);
}

// Back to a known state even after a failed check, so that it does not
// fail the next tests too
void TestThemeManager::cleanup()
{
    qApp->setStyleSheet(QString());
    if (QApplication::palette().resolveMask() != 0)
        QApplication::setPalette(QPalette());
    if (QApplication::style()->name() != nativeStyle_)
        QApplication::setStyle(nativeStyle_);
}

void TestThemeManager::listsShippedThemes()
{
    ThemeManager themes;
    QCOMPARE(themes.themeList(),
             QStringList({"default", "fluent-dark", "fluent-light",
                          "material-dark", "material-light",
                          "qds-dark", "qds-light"}));
}

void TestThemeManager::appliesThemeLook_data()
{
    QTest::addColumn<QString>("theme");
    QTest::addColumn<QString>("link");

    QTest::newRow("fluent-dark") << "fluent-dark" << "#60cdff";
    QTest::newRow("fluent-light") << "fluent-light" << "#0067b8";
    QTest::newRow("material-dark") << "material-dark" << "#ffd740";
    QTest::newRow("material-light") << "material-light" << "#1565c0";
    QTest::newRow("qds-dark") << "qds-dark" << "#37aefe";
    QTest::newRow("qds-light") << "qds-light" << "#1a72bb";
}

void TestThemeManager::appliesThemeLook()
{
    QFETCH(QString, theme);
    QFETCH(QString, link);

    ThemeManager themes;
    const auto removeTheme = qScopeGuard([&themes] { themes.setTheme("default"); });
    themes.setTheme(theme);
    const QString styleSheet = qApp->styleSheet();
    QVERIFY(!styleSheet.isEmpty());
    QCOMPARE(QApplication::palette().color(QPalette::Link), QColor(link));
    // With a style sheet, QApplication::style() is its (nameless) proxy
    qApp->setStyleSheet(QString());
    QCOMPARE(QApplication::style()->name(), QString("fusion"));
    qApp->setStyleSheet(styleSheet);
    QCOMPARE(appSettings->value(kThemeKey).toString(), theme);
}

// Preferences OK applies the selected theme again: with that theme already
// on nothing is done (repolishing every widget took 0.2-0.45 s with all the
// forms loaded). Another theme, or the same after the style sheet was
// changed from elsewhere, is still applied.
void TestThemeManager::sameThemeIsNotAppliedAgain()
{
    ThemeManager themes;
    const auto removeTheme = qScopeGuard([&themes] { themes.setTheme("default"); });
    QWidget widget;
    StyleChangeCounter counter;
    widget.installEventFilter(&counter);
    widget.ensurePolished();

    themes.setTheme("fluent-dark");
    const int applied = counter.count;
    QVERIFY(applied > 0);

    themes.setTheme("fluent-dark");
    QCOMPARE(counter.count, applied);
    QCOMPARE(appSettings->value(kThemeKey).toString(), QString("fluent-dark"));
    QVERIFY(!qApp->styleSheet().isEmpty());

    themes.setTheme("qds-light");
    QVERIFY(counter.count > applied);

    const int beforeReset = counter.count;
    qApp->setStyleSheet(QString());
    themes.setTheme("qds-light");
    QVERIFY(counter.count > beforeReset + 1);
    QVERIFY(!qApp->styleSheet().isEmpty());
}

// The application font has the system size, which on Windows follows the
// text size of the accessibility settings (main.cpp keeps it): the themes
// must not fix their own (material had 9pt everywhere, qds 13px headers)
void TestThemeManager::themesFollowSystemFontSize_data()
{
    QTest::addColumn<QString>("theme");
    for (const char *theme : {"fluent-dark", "fluent-light", "material-dark",
                              "material-light", "qds-dark", "qds-light"})
        QTest::newRow(theme) << QString(theme);
}

void TestThemeManager::themesFollowSystemFontSize()
{
    QFETCH(QString, theme);

    const QFont systemFont = QApplication::font();
    QFont large = systemFont;
    large.setPointSizeF(13.5);              // e.g. Windows text size 150%
    QApplication::setFont(large);
    ThemeManager themes;
    const auto restore = qScopeGuard([&themes, systemFont] {
        themes.setTheme("default");
        QApplication::setFont(systemFont);
    });

    themes.setTheme(theme);
    QVERIFY(!qApp->styleSheet().contains("system-font-size"));
    QLabel label("text");
    label.ensurePolished();
    QCOMPARE(label.font().pointSizeF(), 13.5);
    // Header sections are drawn with the font of their rule: the last one
    // that sets a size (later rules win) must use the system size
    QString headerSize;
    const QRegularExpression headerRule(
            "QHeaderView::section\\s*\\{[^}]*font-size:\\s*([^;]+);");
    for (auto it = headerRule.globalMatch(qApp->styleSheet()); it.hasNext(); )
        headerSize = it.next().captured(1).trimmed();
    QVERIFY2(headerSize.isEmpty() || (headerSize == "13.5pt"),
             qPrintable("header sections: font-size " + headerSize));
}

// The stream dialog shows the protocol widgets as pages of a QToolBox, which
// puts each page in a QScrollArea: a theme must draw the controls there as
// anywhere else. QDarkStyle's "QToolBox QScrollArea QWidget QWidget" rule
// took the frame, background and padding of every widget on a page, so the
// address fields had no visible box.
void TestThemeManager::toolBoxPagesLookAsElsewhere_data()
{
    QTest::addColumn<QString>("theme");
    for (const char *theme : {"fluent-dark", "fluent-light", "material-dark",
                              "material-light", "qds-dark", "qds-light"})
        QTest::newRow(theme) << QString(theme);
}

void TestThemeManager::toolBoxPagesLookAsElsewhere()
{
    QFETCH(QString, theme);

    ThemeManager themes;
    const auto removeTheme = qScopeGuard([&themes] { themes.setTheme("default"); });
    themes.setTheme(theme);

    // The controls of the protocol forms (common/*.ui), one below the other
    auto addControls = [](QWidget *parent) {
        auto *combo = new QComboBox(parent);
        combo->addItems({"Fixed", "Increment"});
        auto *list = new QListWidget(parent);
        list->addItems({"Option 1", "Option 2"});
        auto *edit = new QTextEdit("text", parent);
        auto *spin = new QSpinBox(parent);
        spin->setValue(16);
        auto *tool = new QToolButton(parent);
        tool->setText("...");
        const QList<QWidget*> controls{
            new QLineEdit("00:11:22:33:44:55", parent),
            new QLabel("Destination", parent),
            new QCheckBox("Override Length", parent),
            new QRadioButton("Fixed", parent),
            combo, spin, tool,
            new QPushButton("Compile", parent),
            new QGroupBox("Source", parent),
            edit, list,
            combo->view()};
        int y = 0;
        for (QWidget *control : controls) {
            control->setFocusPolicy(Qt::NoFocus);   // no focus frame
            if (control == combo->view())
                continue;
            control->ensurePolished();
            QSize size = control->sizeHint().expandedTo(QSize(180, 0));
            if (qobject_cast<QAbstractScrollArea*>(control)
                    || qobject_cast<QGroupBox*>(control))
                size = QSize(220, 90);
            control->setGeometry(QRect(QPoint(0, y), size));
            y += size.height() + 8;
        }
        combo->view()->resize(180, 60);
        return controls;
    };

    QWidget plain;
    const QList<QWidget*> outside = addControls(&plain);
    QToolBox toolBox;
    auto *page = new QWidget;
    toolBox.addItem(page, "Protocol");
    const QList<QWidget*> inside = addControls(page);
    plain.resize(400, 900);
    toolBox.resize(400, 940);
    plain.show();
    toolBox.show();
    QVERIFY(QTest::qWaitForWindowExposed(&toolBox));
    // The cursor may be on a control of either window: no hover state
    for (QWidget *control : outside + inside)
        control->setAttribute(Qt::WA_UnderMouse, false);

    QStringList differ;
    for (int i = 0; i < outside.size(); i++) {
        const char *name = outside.at(i)->metaObject()->className();
        if (inside.at(i)->sizeHint() != outside.at(i)->sizeHint()) {
            differ << QString("%1 size hint").arg(name);
            continue;
        }
        if (drawn(inside.at(i)) != drawn(outside.at(i)))
            differ << QString(name);
    }
    QVERIFY2(differ.isEmpty(), qPrintable("drawn otherwise on a tool box page: "
                                          + differ.join(", ")));
}

// WCAG 2.2 AA 1.4.11: what identifies an input - its border, its underline
// or its fill - contrasts at least 3:1 with the background around it. A
// combo box that is not editable is a button, told by its text and its
// arrow: the arrow contrasts at least 3:1 with the combo box.
void TestThemeManager::inputBoundariesContrast_data()
{
    QTest::addColumn<QString>("theme");
    for (const char *theme : {"fluent-dark", "fluent-light", "material-dark",
                              "material-light", "qds-dark", "qds-light"})
        QTest::newRow(theme) << QString(theme);
}

void TestThemeManager::inputBoundariesContrast()
{
    QFETCH(QString, theme);

    ThemeManager themes;
    const auto removeTheme = qScopeGuard([&themes] { themes.setTheme("default"); });
    themes.setTheme(theme);

    QWidget window;
    auto *editableCombo = new QComboBox(&window);
    editableCombo->setEditable(true);
    auto *combo = new QComboBox(&window);
    combo->addItem("Fixed");
    auto *checkBox = new QCheckBox("Override Length", &window);
    const QList<QWidget*> inputs{new QLineEdit(&window), new QSpinBox(&window),
                                 editableCombo, new QTextEdit(&window),
                                 checkBox, combo};
    int y = 12;
    for (QWidget *input : inputs) {
        input->setFocusPolicy(Qt::NoFocus);
        input->ensurePolished();
        const QSize size = qobject_cast<QTextEdit*>(input)
                ? QSize(200, 60) : input->sizeHint().expandedTo(QSize(160, 0));
        input->setGeometry(QRect(QPoint(12, y), size));
        y += size.height() + 12;
    }
    window.resize(240, y);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    for (QWidget *input : inputs)
        input->setAttribute(Qt::WA_UnderMouse, false);
    const QImage image = window.grab().toImage();
    QCOMPARE(image.devicePixelRatio(), 1.0);

    // The best contrast of a pixel of area (an arrow) with the fill of input
    auto arrowContrast = [&image](QWidget *input, const QRect &area) {
        const QRect rect = input->geometry();
        const QColor fill = image.pixelColor(rect.left() + 3, rect.center().y());
        const QRect pixels = area.translated(input->pos());
        double best = 1.0;
        for (int y = pixels.top(); y <= pixels.bottom(); y++)
            for (int x = pixels.left(); x <= pixels.right(); x++)
                best = qMax(best, contrastRatio(fill, image.pixelColor(x, y)));
        return best;
    };

    QStringList low;
    for (QWidget *input : inputs) {
        QRect rect = input->geometry();
        double ratio = 1.0;
        QString name = input->metaObject()->className();
        if (auto *spinBox = qobject_cast<QSpinBox*>(input)) {
            // value 0 of 0-99: the up arrow is enabled
            QStyleOptionSpinBox option;
            option.initFrom(spinBox);
            option.subControls = QStyle::SC_SpinBoxUp;
            const double up = arrowContrast(spinBox, spinBox->style()->subControlRect(
                    QStyle::CC_SpinBox, &option, QStyle::SC_SpinBoxUp, spinBox));
            if (up < 3.0)
                low << QString("QSpinBox up arrow %1:1").arg(up, 0, 'f', 2);
        }
        if (input == combo) {       // the arrow, on the combo box's fill
            QStyleOptionComboBox option;
            option.initFrom(combo);
            option.editable = false;
            option.currentText = combo->currentText();
            ratio = arrowContrast(combo, combo->style()->subControlRect(
                    QStyle::CC_ComboBox, &option, QStyle::SC_ComboBoxArrow, combo));
            name += " arrow";
        } else {
            if (input == checkBox) {    // the indicator box
                QStyleOptionButton option;
                option.initFrom(checkBox);
                option.text = checkBox->text();
                rect = checkBox->style()->subElementRect(
                        QStyle::SE_CheckBoxIndicator, &option, checkBox)
                        .translated(checkBox->pos());
                name += " indicator";
            } else if (input == editableCombo) {
                name += " (editable)";
            }
            ratio = boundaryContrast(image, rect);
        }
        if (ratio < 3.0)
            low << QString("%1 %2:1").arg(name).arg(ratio, 0, 'f', 2);
    }
    QVERIFY2(low.isEmpty(), qPrintable("input boundaries below 3:1: "
                                       + low.join(", ")));
}

void TestThemeManager::streamStatsHeadersFit_data()
{
    inputBoundariesContrast_data();
}

// The titles of the stream statistics, of two lines, are not cut at the width
// that resizeColumnsToContents() gives them nor at the height of the header
void TestThemeManager::streamStatsHeadersFit()
{
    QFETCH(QString, theme);

    // Inter at the system size, as main.cpp sets it
    const QFont systemFont = QApplication::font();
    const auto restoreFont = qScopeGuard([&] { QApplication::setFont(systemFont); });
    const int inter = QFontDatabase::addApplicationFont(
            QCoreApplication::applicationDirPath() + "/fonts/Inter-Regular.ttf");
    QVERIFY(inter >= 0);
    QFont font = systemFont;
    font.setFamily(QFontDatabase::applicationFontFamilies(inter).value(0));
    QApplication::setFont(font);

    ThemeManager themes;
    const auto removeTheme = qScopeGuard([&themes] { themes.setTheme("default"); });
    themes.setTheme(theme);

    // Those of client/streamstatsmodel.cpp
    QStringList titles{
        "Total\nTx Pkts", "Total\nRx Pkts", "Total\nPkt Loss",
        "Total\nDuplicates", "Total\nReordered", "Total\nLate",
        "Duration\n(secs)", "Avg\nTx PktRate", "Avg\nRx PktRate",
        "Avg\nTx BitRate", "Avg\nRx BitRate", "Avg\nLatency",
        "Avg\nJitter", "p99\nLatency", "Max\nIPDV"};
    for (const char *stat : {"Tx Pkts", "Rx Pkts", "Tx Bytes", "Rx Bytes"})
        titles << QString("Port 0-0\n%1").arg(stat);
    QStandardItemModel model(1, int(titles.size()));
    model.setHorizontalHeaderLabels(titles);
    for (int i = 0; i < titles.size(); i++)
        model.setItem(0, i, new QStandardItem("0"));

    QTableView view;
    view.setObjectName("streamStats");
    view.setModel(&model);
    view.resize(4000, 200);
    view.show();
    view.resizeColumnsToContents();
    QHeaderView *header = view.horizontalHeader();

    // The size of what the title paints: where the section differs from
    // itself without a title
    const auto ink = [&](int i) {
        const auto section = [&] {
            return drawn(header->viewport()).copy(
                    header->sectionViewportPosition(i), 0,
                    header->sectionSize(i), header->height());
        };
        const QImage titled = section();
        model.setHeaderData(i, Qt::Horizontal, QStringLiteral(" "));
        const QImage blank = section();
        model.setHeaderData(i, Qt::Horizontal, titles.at(i));
        int left = titled.width(), right = -1;
        int top = titled.height(), bottom = -1;
        for (int y = 0; y < titled.height(); y++) {
            for (int x = 0; x < titled.width(); x++) {
                if (titled.pixel(x, y) != blank.pixel(x, y)) {
                    left = qMin(left, x);
                    right = qMax(right, x);
                    top = qMin(top, y);
                    bottom = qMax(bottom, y);
                }
            }
        }
        return QSize(right - left + 1, bottom - top + 1);
    };

    QStringList cut;
    for (int i = 0; i < titles.size(); i++) {
        const int width = header->sectionSize(i);
        const QSize shown = ink(i);
        header->resizeSection(i, width + 200);
        header->setFixedHeight(100);
        view.resize(4000, 300);     // the view gives the header its height
        const QSize whole = ink(i);
        header->resizeSection(i, width);
        header->setMinimumHeight(0);
        header->setMaximumHeight(QWIDGETSIZE_MAX);
        view.resize(4000, 200);
        QVERIFY(shown.width() > 0);
        if (whole != shown) {
            cut << QString("%1: %2x%3 of %4x%5 px").arg(
                    QString(titles.at(i)).replace('\n', ' '))
                    .arg(shown.width()).arg(shown.height())
                    .arg(whole.width()).arg(whole.height());
        }
    }
    QVERIFY2(cut.isEmpty(), qPrintable(cut.join("; ")));
}

void TestThemeManager::registersOnlyCurrentTheme()
{
    const QString fluentIcon(":/ostinato.org/themes/fluent-dark/check.svg");
    const QString qdsIcon(
            ":/ostinato.org/themes/qds-light/rc/toolbar_separator_horizontal.png");

    ThemeManager themes;
    const auto removeTheme = qScopeGuard([&themes] { themes.setTheme("default"); });
    themes.setTheme("fluent-dark");
    QVERIFY(QFile::exists(fluentIcon));
    themes.setTheme("qds-light");
    QVERIFY(!QFile::exists(fluentIcon));
    QVERIFY(QFile::exists(qdsIcon));
    themes.setTheme("default");
    QVERIFY(!QFile::exists(qdsIcon));
}

void TestThemeManager::defaultRestoresNativeLook()
{
    ThemeManager themes;
    themes.setTheme("fluent-light");
    themes.setTheme("default");
    QVERIFY(qApp->styleSheet().isEmpty());
    QCOMPARE(QApplication::style()->name(), nativeStyle_);
    QCOMPARE(QApplication::palette().color(QPalette::Link), nativeLink_);
    QCOMPARE(QApplication::palette().resolveMask(), QPalette::ResolveMask(0));
    for (const char *className : kPaletteClasses)
        QVERIFY2(QApplication::palette(className)
                    == nativeClassPalettes_.value(className), className);
    QVERIFY(appSettings->value(kThemeKey).toString().isEmpty());
}

// A theme saved in the settings that no longer exists, for instance
void TestThemeManager::missingThemeRestoresNativeLook()
{
    ThemeManager themes;
    themes.setTheme("fluent-dark");
    {
        MessageRecorder recorder;
        themes.setTheme("no-such-theme");
    }
    QCOMPARE(messages.filter("Unable to open theme").size(), 1);
    QVERIFY(qApp->styleSheet().isEmpty());
    QCOMPARE(QApplication::style()->name(), nativeStyle_);
    QCOMPARE(QApplication::palette().resolveMask(), QPalette::ResolveMask(0));
    QVERIFY(appSettings->value(kThemeKey).toString().isEmpty());
}

// Themes added by the user: any colour QColor accepts, the last declaration
// wins, an invalid one is reported, and none leaves the system colour
void TestThemeManager::linkColorDeclarations()
{
    QTemporaryDir themesDir;
    QVERIFY(themesDir.isValid());
    QVERIFY(writeFile(themesDir.filePath("twice.qss"),
                      "/* ostinato-link-color: #123456 */\nQWidget {}\n"
                      "/* ostinato-link-color: #abcdef */\n"));
    QVERIFY(writeFile(themesDir.filePath("argb.qss"),
                      "/* ostinato-link-color: #80123456 */ QWidget {}"));
    QVERIFY(writeFile(themesDir.filePath("plain.qss"), "QWidget {}"));
    QVERIFY(writeFile(themesDir.filePath("invalid.qss"),
                      "/* ostinato-link-color: #12345g */ QWidget {}"));

    ThemeManager themes(themesDir.path());
    const auto removeTheme = qScopeGuard([&themes] { themes.setTheme("default"); });
    themes.setTheme("twice");
    QCOMPARE(QApplication::palette().color(QPalette::Link), QColor("#abcdef"));
    themes.setTheme("argb");
    QCOMPARE(QApplication::palette().color(QPalette::Link),
             QColor::fromString("#80123456"));

    // No colour of the previous theme left behind
    themes.setTheme("plain");
    QCOMPARE(QApplication::palette().color(QPalette::Link), nativeLink_);
    QCOMPARE(QApplication::palette().resolveMask(), QPalette::ResolveMask(0));

    {
        MessageRecorder recorder;
        themes.setTheme("invalid");
    }
    QCOMPARE(messages.filter("invalid ostinato-link-color #12345g").size(), 1);
    QCOMPARE(QApplication::palette().color(QPalette::Link), nativeLink_);
}

// main.cpp applies the theme saved by the last run, which this process has
// not registered yet
void TestThemeManager::savedThemeAtStartupGivesNoWarning()
{
    appSettings->setValue(kThemeKey, "fluent-dark");
    {
        MessageRecorder recorder;
        ThemeManager themes;
        themes.setTheme(appSettings->value(kThemeKey).toString());
        themes.setTheme("default");
    }
    // The constructor's message shows that qDebug() reaches the recorder
    QCOMPARE(messages.filter("Themes directory").size(), 1);
    QCOMPARE(messages.filter("Unable to"), QStringList());
}

int main(int argc, char *argv[])
{
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestThemeManager test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_thememanager.moc"
