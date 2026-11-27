// IconOnlyDelegate (client/icononlydelegate.h) draws the port status row
// of the port stats table: PortStatsModel returns a composite QPixmap
// (3 icons side by side, e.g. 96x32) for a 22 px high row. The icon must be
// scaled to fit the cell, keep its aspect ratio, be centered, never paint
// outside the cell and no text must be drawn.
#include "icononlydelegate.h"

#include <QApplication>
#include <QImage>
#include <QPainter>
#include <QPixmap>
#include <QStandardItemModel>
#include <QtTest>

class TestIconOnlyDelegate : public QObject
{
    Q_OBJECT

private slots:
    void fitsAndCentersIcon_data();
    void fitsAndCentersIcon();
    void sizeHintIgnoresText();
};

namespace {

const QRect kCell(0, 0, 130, 22);   // min column width x fixed row height

bool isRed(QRgb pixel)
{
    return (qAlpha(pixel) > 128) && (qRed(pixel) > 150)
            && (qGreen(pixel) < 100) && (qBlue(pixel) < 100);
}

bool isDarkInk(QRgb pixel)          // what drawn text would look like
{
    return (qAlpha(pixel) > 128) && (qRed(pixel) < 128);
}

} // namespace

void TestIconOnlyDelegate::fitsAndCentersIcon_data()
{
    QTest::addColumn<qreal>("dpr");
    QTest::newRow("100%") << qreal(1.0);
    QTest::newRow("150%") << qreal(1.5);
}

void TestIconOnlyDelegate::fitsAndCentersIcon()
{
    QFETCH(qreal, dpr);

    QPixmap composite(96, 32);              // like PortStatsModel::statusIcons
    composite.fill(Qt::red);

    QStandardItemModel model(1, 1);
    model.setData(model.index(0, 0), composite, Qt::DecorationRole);
    model.setData(model.index(0, 0), "Link Up;Tx Off", Qt::DisplayRole);

    // Twice as high as the cell to catch painting below it
    QImage image(qRound(kCell.width() * dpr), qRound(kCell.height() * 2 * dpr),
                 QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(dpr);
    image.fill(Qt::transparent);

    IconOnlyDelegate delegate;
    QStyleOptionViewItem option;
    option.rect = kCell;
    option.state = QStyle::State_Enabled;
    {
        // Through the base class, as QTableView calls it
        QPainter painter(&image);
        static_cast<QAbstractItemDelegate&>(delegate).paint(
                &painter, option, model.index(0, 0));
    }

    // Physical pixel bounds of the red (icon) area, and stray ink
    int left = image.width(), right = -1, top = image.height(), bottom = -1;
    int darkInk = 0;
    for (int y = 0; y < image.height(); y++) {
        for (int x = 0; x < image.width(); x++) {
            const QRgb pixel = image.pixel(x, y);
            if (isRed(pixel)) {
                left = qMin(left, x); right = qMax(right, x);
                top = qMin(top, y); bottom = qMax(bottom, y);
            } else if (isDarkInk(pixel)) {
                darkInk++;
            }
        }
    }

    QVERIFY2(right >= 0, "icon not painted");
    const int cellBottom = qRound(kCell.height() * dpr);
    QVERIFY2(bottom < cellBottom,
             qPrintable(QString("painted below the cell: y=%1").arg(bottom)));
    QVERIFY2(top >= 0, "painted above the cell");

    // Centered (within 2 physical pixels)
    const int leftGap = left, rightGap = image.width() - 1 - right;
    QVERIFY2(qAbs(leftGap - rightGap) <= 2,
             qPrintable(QString("not centered: %1 vs %2").arg(leftGap).arg(rightGap)));

    // Aspect ratio 3:1 kept (within 10%)
    const qreal ratio = qreal(right - left + 1) / qreal(bottom - top + 1);
    QVERIFY2(qAbs(ratio - 3.0) < 0.3, qPrintable(QString::number(ratio)));

    QCOMPARE(darkInk, 0);                   // no text
}

// The text is never drawn, so it must not widen the cell either: the header
// handle double click (resizeColumnToContents) uses sizeHint()
void TestIconOnlyDelegate::sizeHintIgnoresText()
{
    QPixmap composite(96, 32);
    composite.fill(Qt::red);

    QStandardItemModel model(1, 2);
    model.setData(model.index(0, 0), composite, Qt::DecorationRole);
    model.setData(model.index(0, 0), "Link Unknown;Tx On;Cap On",
                  Qt::DisplayRole);
    model.setData(model.index(0, 1), composite, Qt::DecorationRole);

    IconOnlyDelegate delegate;
    QAbstractItemDelegate &base = delegate;
    QStyleOptionViewItem option;
    option.rect = kCell;
    option.state = QStyle::State_Enabled;

    QCOMPARE(base.sizeHint(option, model.index(0, 0)),
             base.sizeHint(option, model.index(0, 1)));
}

int main(int argc, char *argv[])
{
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestIconOnlyDelegate test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_icononlydelegate.moc"
