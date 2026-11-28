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

#include "mainwindow.h"
#include "../common/ostprotolib.h"
#include "../common/protocolmanager.h"
#include "../common/protocolwidgetfactory.h"
#include "params.h"
#include "preferences.h"
#include "settings.h"
#include "thememanager.h"

#include <QApplication>
#include <QDateTime>
#include <QFile>
#include <QFontDatabase>
#include <QIcon>
#include <QPixmap>
#include <QSettings>
#include <QSplashScreen>
#include <QTimer>
#include <QtGlobal>

#include <google/protobuf/stubs/common.h>

#include "version.h"
extern ProtocolManager *OstProtocolManager;
extern ProtocolWidgetFactory *OstProtocolWidgetFactory;

Params appParams;
QSettings *appSettings;
QMainWindow *mainWindow;

void NoMsgHandler(QtMsgType type, const QMessageLogContext &context,
                  const QString &msg);

int main(int argc, char* argv[])
{
    // High DPI scaling and pixmaps are always enabled in Qt 6
    QApplication app(argc, argv);
    int exitCode;

    app.setWindowIcon(QIcon(":/icons/logo.ico"));

    // Use the Inter font family shipped in fonts/ next to the executable;
    // without it the system font is kept
    {
        const QString fontsDir = QCoreApplication::applicationDirPath()
                                    + "/fonts/";
        QString family;
        for (const char *file : {"Inter-Regular.ttf", "Inter-Medium.ttf",
                                 "Inter-SemiBold.ttf", "Inter-Bold.ttf"}) {
            const int id = QFontDatabase::addApplicationFont(fontsDir + file);
            if (id < 0)
                qWarning("Unable to load font %s%s", qUtf8Printable(fontsDir),
                         file);
            else if (family.isEmpty())
                family = QFontDatabase::applicationFontFamilies(id).value(0);
        }
        if (!family.isEmpty()) {
            QFont font = QApplication::font();
            font.setFamily(family);
            QApplication::setFont(font);
        }
    }

    app.setApplicationName("Ostinato");
    app.setOrganizationName("Ostinato");
    app.setProperty("version", version);
    app.setProperty("revision", revision);

    // Not argv: on Windows it is in the ANSI code page, and a session file
    // path with characters outside it would arrive as '?'
    appParams.parseCommandLine(QCoreApplication::arguments());

#ifndef QT_DEBUG // Release mode
    if (appParams.optLogsDisabled())
        qInstallMessageHandler(NoMsgHandler);
#endif

    QSplashScreen splash(QPixmap(":/icons/splash.png"));
    splash.show();
    app.processEvents();

    OstProtocolManager = new ProtocolManager();
    OstProtocolWidgetFactory = new ProtocolWidgetFactory();

    Preferences::initDefaults();

    /* (Portable Mode) If we have a .ini file in the same directory as the 
       executable, we use that instead of the platform specific location
       and format for the settings */
    QString portableIni = QCoreApplication::applicationDirPath() 
            + "/ostinato.ini";
    if (QFile::exists(portableIni))
        appSettings = new QSettings(portableIni, QSettings::IniFormat);
    else
        appSettings = new QSettings();
    qDebug("Settings: %s", qPrintable(appSettings->fileName()));

    OstProtoLib::setExternalApplicationPaths(
        appSettings->value(kTsharkPathKey, kTsharkPathDefaultValue).toString(),
        appSettings->value(kGzipPathKey, kGzipPathDefaultValue).toString(),
        appSettings->value(kDiffPathKey, kDiffPathDefaultValue).toString(),
        appSettings->value(kAwkPathKey, kAwkPathDefaultValue).toString());

    ThemeManager::instance()->setTheme(appSettings->value(kThemeKey).toString());


    MainWindow *window = new MainWindow;
    mainWindow = window;
    window->show();
    splash.finish(window);
    // Queued, so that it runs with the splash screen closed and the window
    // up: opening a session can show dialogs
    QTimer::singleShot(0, window, &MainWindow::openCommandLineSession);
    exitCode =  app.exec();

    delete mainWindow;
    delete appSettings;
    delete OstProtocolManager;
    google::protobuf::ShutdownProtobufLibrary();

    return exitCode;
}

void NoMsgHandler(QtMsgType type, const QMessageLogContext &/*context*/,
                const QString &msg)
{
    if (type == QtFatalMsg) {
        fprintf(stderr, "%s\n", qPrintable(msg));
        fflush(stderr);
        abort();
    }
}

