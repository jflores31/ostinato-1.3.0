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
#include <QStyle>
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
