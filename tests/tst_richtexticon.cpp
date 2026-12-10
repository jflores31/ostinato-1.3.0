// richTextIcon() (client/richtexticon.cpp): <img> for rich text labels with
// the image smoothly scaled to its size in device pixels. QLabel draws an
// <img> scaled without smoothing: the 32x32 transmit icon of the Apply hint,
// at the text height, had stepped edges.
#include "richtexticon.h"

#include <QApplication>
#include <QImage>
#include <QLabel>
#include <QPainter>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTextDocument>
#include <QtTest>

namespace {

const QColor kGreen("#3eb56b");

// A 32x32 antialiased triangle, like control_play.png
QImage triangle()
{
    QImage image(32, 32, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(kGreen);
    p.drawPolygon(QPolygonF({QPointF(8, 4), QPointF(28, 16), QPointF(8, 28)}));
    return image;
}

QString attribute(const QString &html, const QString &name)
{
    const QRegularExpression re(name + "='([^']*)'");
    return re.match(html).captured(1);
}

int greenPixels(const QImage &image)
{
    int count = 0;
    for (int y = 0; y < image.height(); y++)
        for (int x = 0; x < image.width(); x++)
            if (image.pixelColor(x, y) == kGreen)
                count++;
    return count;
}

} // namespace

class TestRichTextIcon : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void smoothlyScaled_data();
    void smoothlyScaled();
    void escapedPaths_data();
    void escapedPaths();
    void otherResourcesUntouched();
    void altText();
    void labelShowsIcon();

private:
    QTemporaryDir dir_;
    QString imagePath_;
};

void TestRichTextIcon::initTestCase()
{
    QVERIFY(dir_.isValid());
    imagePath_ = dir_.filePath("play.png");
    QVERIFY(triangle().save(imagePath_));
}

void TestRichTextIcon::smoothlyScaled_data()
{
    QTest::addColumn<int>("size");
    QTest::addColumn<qreal>("dpr");

    QTest::newRow("100%") << 17 << 1.0;
    QTest::newRow("125%") << 17 << 1.25;
    QTest::newRow("150%") << 18 << 1.5;
    QTest::newRow("200%") << 18 << 2.0;
}

void TestRichTextIcon::smoothlyScaled()
{
    QFETCH(int, size);
    QFETCH(qreal, dpr);

    const QString html = richTextIcon(imagePath_, size, dpr);
    // Laid out at its logical size
    QCOMPARE(attribute(html, "width"), QString::number(size));
    QCOMPARE(attribute(html, "height"), QString::number(size));

    // Served smoothly scaled to the device pixels, for the src as written:
    // QLabel asks for it without decoding HTML entities
    const QString src = attribute(html, "src");
    QVERIFY2(!src.contains('&'), qPrintable(src));
    QTextDocument document;
    document.setResourceProvider(richTextIconProvider());
    const QVariant resource = document.resource(QTextDocument::ImageResource,
                                                QUrl(src));
    QVERIFY2(resource.canConvert<QImage>(), "image not served");
    const QImage image = resource.value<QImage>();
    const int pixels = qRound(size * dpr);
    QCOMPARE(image.size(), QSize(pixels, pixels));
    // the image file, smoothly scaled
    QCOMPARE(image, QImage(imagePath_).scaled(pixels, pixels,
                                              Qt::KeepAspectRatio,
                                              Qt::SmoothTransformation));
}

// Characters that the URL percent-encodes, or that delimit its query, the
// attribute or HTML: the image is still served and the size kept (an escape
// such as "%2B" must not be taken for the "%2" of the size)
void TestRichTextIcon::escapedPaths_data()
{
    QTest::addColumn<QString>("fileName");

    QTest::newRow("plus") << "a+b.png";
    QTest::newRow("query delimiters") << "a;b=c&d.png";
    QTest::newRow("quote") << "it's.png";
    QTest::newRow("percent") << "100%2B.png";
    QTest::newRow("space, hash") << "a b#c.png";
    QTest::newRow("non-ASCII") << QString::fromUtf8("ñandú 测试.png");
}

void TestRichTextIcon::escapedPaths()
{
    QFETCH(QString, fileName);

    const QString path = dir_.filePath(fileName);
    QVERIFY(QFile::copy(imagePath_, path));
    const QString html = richTextIcon(path, 17, 1.25);
    QCOMPARE(attribute(html, "width"), QString("17"));
    QCOMPARE(attribute(html, "height"), QString("17"));

    const QString src = attribute(html, "src");
    QVERIFY2(!src.contains('&') && !src.contains('\''), qPrintable(src));
    QTextDocument document;
    document.setResourceProvider(richTextIconProvider());
    const QVariant resource = document.resource(QTextDocument::ImageResource,
                                                QUrl(src));
    QVERIFY2(resource.canConvert<QImage>(), qPrintable("not served: " + src));
    QCOMPARE(resource.value<QImage>().size(), QSize(21, 21));
}

void TestRichTextIcon::otherResourcesUntouched()
{
    const QTextDocument::ResourceProvider provider = richTextIconProvider();
    QVERIFY(!provider(QUrl("ostinato-other:x")).isValid());
    QVERIFY(!provider(QUrl::fromLocalFile(imagePath_)).isValid());
}

// The <img> always has an alt attribute: empty when the icon is decorative,
// escaped when it holds a quote or '<'
void TestRichTextIcon::altText()
{
    QVERIFY(richTextIcon(":/icons/x.png", 16, 1.0, "Start Tx")
            .contains("alt='Start Tx'"));
    QVERIFY(richTextIcon(":/icons/x.png", 16, 1.0).contains("alt=''"));

    const QString html = richTextIcon(":/icons/x.png", 16, 1.0, "it's <b>");
    QVERIFY2(html.contains("alt='it&#39;s &lt;b&gt;'"), qPrintable(html));
    QVERIFY(!html.contains("<b>"));
}

// What the Apply hint does: without the provider the label shows Qt's
// "image not found" placeholder instead of the icon
void TestRichTextIcon::labelShowsIcon()
{
    const QString html = "Click " + richTextIcon(imagePath_, 24, 1.0) + " to go";

    QLabel withProvider;
    withProvider.setResourceProvider(richTextIconProvider());
    withProvider.setText(html);
    withProvider.adjustSize();
    QVERIFY(greenPixels(withProvider.grab().toImage()) > 20);

    QLabel without;
    without.setText(html);
    without.adjustSize();
    QCOMPARE(greenPixels(without.grab().toImage()), 0);
}

int main(int argc, char *argv[])
{
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestRichTextIcon test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_richtexticon.moc"
