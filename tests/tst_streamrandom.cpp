// Random frame length mode after the qrand()/qsrand() -> QRandomGenerator
// port: for a given stream the sequence is repeatable (by design, see the
// \todo in StreamBase::frameLen) and always within [min, max].
#include "protocolmanager.h"
#include "streambase.h"

#include <QSet>
#include <QtTest>

extern ProtocolManager *OstProtocolManager;

class TestStreamRandom : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void randomLengthIsRepeatableAndInRange();
};

void TestStreamRandom::initTestCase()
{
    OstProtocolManager = new ProtocolManager();
}

void TestStreamRandom::randomLengthIsRepeatableAndInRange()
{
    StreamBase stream;
    stream.setLenMode(StreamBase::e_fl_random);
    stream.setFrameLenMin(64);
    stream.setFrameLenMax(1518);

    QSet<quint16> seen;
    for (int i = 0; i < 100; i++) {
        const quint16 first = stream.frameLen(i);
        const quint16 again = stream.frameLen(i);
        QCOMPARE(again, first);
        QVERIFY2(first >= 64 && first <= 1518,
                 qPrintable(QString("index %1 -> %2").arg(i).arg(first)));
        seen.insert(first);
    }
    // 100 draws from 1455 possible lengths: expect plenty of variety
    QVERIFY2(seen.size() > 50, qPrintable(QString::number(seen.size())));
}

QTEST_GUILESS_MAIN(TestStreamRandom)
#include "tst_streamrandom.moc"
