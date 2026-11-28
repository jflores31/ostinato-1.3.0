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

#ifndef _THEME_MANAGER_H
#define _THEME_MANAGER_H

#include <QStringList>

class ThemeManager
{
public:
    // themeDir: where the themes are, by default next to the executable
    explicit ThemeManager(const QString &themeDir = QString());

    QStringList themeList();
    void setTheme(QString theme);

    static ThemeManager* instance();

private:
    void applyThemeLook(const QString &theme, const QString &styleSheet);
    void applyNativeLook();

    QString themeDir_;
    QString registeredRcc_;     // theme resource registered by setTheme()
    QString appliedTheme_;      // theme setTheme() applied, and its style
    QString appliedStyleSheet_; //   sheet: not applied again if still on
    qreal appliedFontSize_ = 0; //   with the same application font size
    QString nativeStyle_;       // style replaced by Fusion, to restore
    bool linkColorSet_ = false; // application palette with a theme link colour

    static ThemeManager *instance_;
};

#endif

