/*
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

#include "richtexticon.h"

#include <QImage>
#include <QUrl>
#include <QUrlQuery>

namespace {

const QString kScheme = QStringLiteral("ostinato-icon");

// Query items separated by ';', not '&': QLabel passes the src attribute
// on as written, "&amp;" undecoded, and HTML needs '&' escaped
QUrlQuery iconQuery()
{
    QUrlQuery query;
    query.setQueryDelimiters('=', ';');
    return query;
}

// The rich text engine asks the provider for what it cannot load itself
// (a resource or a file name)
QVariant provideIcon(const QUrl &url)
{
    if (url.scheme() != kScheme)
        return QVariant();

    QUrlQuery query = iconQuery();
    query.setQuery(url.query(QUrl::FullyEncoded));
    const QImage image(query.queryItemValue("image", QUrl::FullyDecoded));
    const int pixels = query.queryItemValue("pixels").toInt();
    if (image.isNull() || (pixels <= 0))
        return QVariant();
    return image.scaled(pixels, pixels, Qt::KeepAspectRatio,
                        Qt::SmoothTransformation);
}

} // namespace

QTextDocument::ResourceProvider richTextIconProvider()
{
    return provideIcon;
}

QString richTextIcon(const QString &imagePath, int size, qreal devicePixelRatio,
                     const QString &alt)
{
    // The device pixel size is part of the name: a document caches the
    // images it loads by name. The path is percent-encoded in full - QUrl
    // would keep a "%2B" of the path as an escape and '&' or a quote as
    // they are - so src holds nothing to escape in HTML or in the query.
    const QString src = kScheme + QLatin1String(":?image=")
            + QString::fromLatin1(QUrl::toPercentEncoding(imagePath))
            + QLatin1String(";pixels=")
            + QString::number(qRound(size * devicePixelRatio));
    // One arg() call: a second one would also replace the "%2" of an
    // escape such as "%2F" in src
    // alt sits in single quotes: toHtmlEscaped() leaves the apostrophe alone
    const QString altText = alt.toHtmlEscaped().replace('\'', "&#39;");
    return QString("<img src='%1' alt='%3' width='%2' height='%2' "
                   "style='vertical-align: middle'/>")
            .arg(src, QString::number(size), altText);
}
