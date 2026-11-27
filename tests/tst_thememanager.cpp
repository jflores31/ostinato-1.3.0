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
#include <QFile>
#include <QLoggingCategory>
#include <QPalette>
#include <QScopeGuard>
#include <QSettings>
#include <QStyle>
#include <QTemporaryDir>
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
