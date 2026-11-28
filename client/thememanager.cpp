/*
Copyright (C) 2021 Srivats P.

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

#include "thememanager.h"

#include "settings.h"

#include <QApplication>
#include <QColor>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFont>
#include <QPalette>
#include <QRegularExpression>
#include <QResource>
#include <QStyle>

ThemeManager *ThemeManager::instance_{nullptr};

namespace {

QString defaultThemeDir()
{
    QString themeDir = QCoreApplication::applicationDirPath() + "/themes/";
#if defined(Q_OS_MAC)
    /*
     * Executable and Theme directory location inside app bundle -
     * Ostinato.app/Contents/MacOS/
     * Ostinato.app/Contents/SharedSupport/themes/
     */
    themeDir.replace("/MacOS/", "/SharedSupport/");
#elif defined(Q_OS_UNIX)
    /*
     * Possible (but not comprehensive) locations for Ostinato executable
     * and theme directory locations
     *
     * non-install-dir/
     * non-install-dir/themes/
     *
     * /usr/[local]/bin/
     * /usr/[local]/share/ostinato-controller/themes/
     *
     * /opt/ostinato/bin/
     * /opt/ostinato/share/themes/
     */
    if (themeDir.contains(QRegularExpression("^/usr/.*/bin/")))
        themeDir.replace("/bin/", "/share/ostinato-controller/");
    else if (themeDir.contains(QRegularExpression("^/opt/.*/bin/")))
        themeDir.replace("/bin/", "/share/");
#endif
    return themeDir;
}

} // namespace

ThemeManager::ThemeManager(const QString &themeDir)
    : themeDir_(themeDir.isEmpty() ? defaultThemeDir() : themeDir + "/")
{
    qDebug("Themes directory: %s", qUtf8Printable(themeDir_));
}

QStringList ThemeManager::themeList()
{
    QDir themeDir(themeDir_);

    themeDir.setFilter(QDir::Files);
    themeDir.setNameFilters(QStringList() << "*.qss");
    themeDir.setSorting(QDir::Name);

    QStringList themes = themeDir.entryList();
    for (QString& theme : themes)
        theme.remove(".qss");
    themes.prepend("default");

    return themes;
}

void ThemeManager::setTheme(QString theme)
{
    // Already on (Preferences OK without a change): applying it again would
    // repolish every widget, 0.2-0.45 s with many of them. Applied again if
    // the application style sheet was changed from elsewhere since.
    if (!appliedTheme_.isEmpty() && (theme == appliedTheme_)
            && (qApp->styleSheet() == appliedStyleSheet_)
            && (QApplication::font().pointSizeF() == appliedFontSize_))
        return;
    appliedTheme_.clear();
    appliedStyleSheet_.clear();

    // Remove stylesheet first so that there are no references to resources
    // when unregistering 'em - and so that QApplication::style() is the base
    // style again, not the style sheet's proxy (which has no name). The
    // application style sheet belongs to the themes: one given on the
    // command line (-stylesheet) is replaced too.
    qApp->setStyleSheet("");

    // Remove current theme, if we have one
    QString oldTheme = appSettings->value(kThemeKey).toString();
    if (!oldTheme.isEmpty() || !registeredRcc_.isEmpty()) {
        // Only the resource this process registered: at startup the saved
        // theme is not registered yet
        if (!registeredRcc_.isEmpty()
                && !QResource::unregisterResource(registeredRcc_)) {
            qDebug("Unable to unregister theme rccFile %s",
                   qUtf8Printable(registeredRcc_));
        }
        registeredRcc_.clear();
        appSettings->setValue(kThemeKey, QVariant());
    }

    if (theme.isEmpty() || (theme == "default")) {
        applyNativeLook();
        return;
    }

    // Apply new theme
    QFile qssFile(themeDir_ + theme + ".qss");
    if (!qssFile.open(QFile::ReadOnly)) {
        qDebug("Unable to open theme qssFile %s",
               qUtf8Printable(qssFile.fileName()));
        applyNativeLook();
        return;
    }

    // Register theme resource before applying theme style sheet
    QString rccFile = themeDir_ + theme + ".rcc";
    if (QResource::registerResource(rccFile))
        registeredRcc_ = rccFile;
    else
        qDebug("Unable to register theme rccFile %s", qUtf8Printable(rccFile));

#if 0 // FIXME: debug only
    QDirIterator it(":", QDirIterator::Subdirectories);
    while (it.hasNext()) {
        qDebug() << it.next();
    }
#endif

    // Font sizes follow the system's, which the application font keeps
    // (main.cpp) and which on Windows includes the text size of the
    // accessibility settings: a theme writes "font-size: system-font-size"
    const qreal fontSize = QApplication::font().pointSizeF();
    const QString styleSheet = QString::fromUtf8(qssFile.readAll())
            .replace(QLatin1String("system-font-size"),
                     QString::number(fontSize) + QLatin1String("pt"));
    applyThemeLook(theme, styleSheet);
    qApp->setStyleSheet(styleSheet);
    appSettings->setValue(kThemeKey, theme);
    appliedTheme_ = theme;
    appliedStyleSheet_ = styleSheet;
    appliedFontSize_ = fontSize;
}

// The theme style sheets are written for the Fusion style: the Windows 11
// style draws its own item view and focus decorations under a style sheet.
// Style sheets cannot set the colour of links in labels either, so a theme
// declares it in a comment - "ostinato-link-color: <colour>", any colour
// QColor accepts, the last one wins - and it goes to the application palette.
void ThemeManager::applyThemeLook(const QString &theme,
                                  const QString &styleSheet)
{
    // No style sheet is set here, so style() is the base style: the one to
    // restore without a theme
    const QString style = QApplication::style()->name();
    if (style.compare(QLatin1String("fusion"), Qt::CaseInsensitive) != 0) {
        if (nativeStyle_.isEmpty())
            nativeStyle_ = style;
        QApplication::setStyle(QStringLiteral("Fusion"));
    }

    static const QRegularExpression linkColorDeclaration(
            QStringLiteral("ostinato-link-color:\\s*([^\\s;*]+)"));
    QString value;
    for (auto it = linkColorDeclaration.globalMatch(styleSheet); it.hasNext(); )
        value = it.next().captured(1);

    QPalette palette;   // only the link roles set, the rest from the system
    if (!value.isEmpty()) {
        const QColor color = QColor::fromString(value);
        if (color.isValid()) {
            palette.setColor(QPalette::Link, color);
            palette.setColor(QPalette::LinkVisited, color);
        } else {
            qDebug("Theme %s: invalid ostinato-link-color %s",
                   qUtf8Printable(theme), qUtf8Printable(value));
        }
    }

    // Only when needed: the application palette replaces the class specific
    // palettes of the platform (and Qt advises against it with style sheets)
    const bool hasLinkColor = (palette.resolveMask() != 0);
    if (hasLinkColor || linkColorSet_) {
        QApplication::setPalette(palette);
        linkColorSet_ = hasLinkColor;
    }
}

// Back to the system palette and to the style that Fusion replaced, in the
// reverse order of applyThemeLook(). Without a theme ever applied this does
// nothing, so the application palette stays as the platform sets it up.
void ThemeManager::applyNativeLook()
{
    if (linkColorSet_) {
        QApplication::setPalette(QPalette());
        linkColorSet_ = false;
    }
    if (!nativeStyle_.isEmpty()
            && (QApplication::style()->name() != nativeStyle_)
            && !QApplication::setStyle(nativeStyle_)) {
        qDebug("Unable to restore style %s", qUtf8Printable(nativeStyle_));
    }
}

ThemeManager* ThemeManager::instance()
{
    if (!instance_)
        instance_ = new ThemeManager();
    return instance_;
}
