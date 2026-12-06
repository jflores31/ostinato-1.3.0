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

// Filters and link type decisions of drone's pcap code (server/pcaprxstats.cpp,
// server/pcaptxthread.cpp, server/pcapport.cpp). They depend on the link type
// of the device (pcap_datalink()), so Npcap's loopback adapter (DLT_NULL) gets
// working ones.
#include "pcapfilters.h"

#include <QtTest>

#ifdef Q_OS_WIN32
#include <windows.h>
#endif

#include <pcap.h>

namespace {

#ifdef Q_OS_LINUX
const char kEthernetFilter[] =
    "not (icmp or (vlan and icmp) or (vlan and icmp) or (vlan and icmp) "
    "or (vlan and icmp) ) and (ether[len - 4:4] == 0x1d10c0da)";
const char kNullFilter[] =
    "not (icmp) and (ether[len - 4:4] == 0x1d10c0da)";
#else
const char kEthernetFilter[] =
    "(ether[len - 4:4] == 0x1d10c0da)and not (icmp or (vlan and icmp) or "
    "(vlan and icmp) or (vlan and icmp) or (vlan and icmp) )";
const char kNullFilter[] =
    "(ether[len - 4:4] == 0x1d10c0da)and not (icmp)";
#endif
const char kSignature[] = "(ether[len - 4:4] == 0x1d10c0da)";
const quint32 kMagic = 0x1d10c0da;

// Returns an empty string if the filter compiles for the link type
QString compileError(int linkType, const QString &filter)
{
    QString error;
    pcap_t *handle = pcap_open_dead(linkType, 65535);
    if (!handle)
        return "pcap_open_dead failed";
    bpf_program prog;
    if (pcap_compile(handle, &prog, qPrintable(filter), 1, 0) < 0)
        error = QString::fromLocal8Bit(pcap_geterr(handle));
    else
        pcap_freecode(&prog);
    pcap_close(handle);
    return error;
}

} // namespace

class TestPcapFilters : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void ethernetFilterUnchanged();
    void nullLinkFilterHasNoVlan();
    void sendQueueByLinkType();
    void rpcExcludeFilter();

    void filtersCompile_data();
    void filtersCompile();
    void vlanFilterNeedsEthernet();

private:
    QString pcapUnavailable_; // reason pcap cannot be used, if any
};

void TestPcapFilters::initTestCase()
{
#ifdef Q_OS_WIN32
    // wpcap.dll and Packet.dll are delay-loaded: search
    // %SystemRoot%\System32\Npcap as drone does (server/drone_main.cpp,
    // useNpcapDllDirectory())
    wchar_t dir[MAX_PATH];
    UINT len = GetSystemDirectoryW(dir, MAX_PATH);
    if ((len == 0) || (len >= MAX_PATH - 8)
            || (wcscat_s(dir, MAX_PATH, L"\\Npcap") != 0)
            || !SetDllDirectoryW(dir))
        pcapUnavailable_ = "cannot add the Npcap DLL directory";
    else if (!LoadLibraryW(L"wpcap.dll"))
        pcapUnavailable_ = "wpcap.dll (Npcap runtime) cannot be loaded";
#endif
}

void TestPcapFilters::ethernetFilterUnchanged()
{
    QCOMPARE(rxStatsFilterExpression(DLT_EN10MB, kMagic),
             QString(kEthernetFilter));
}

void TestPcapFilters::nullLinkFilterHasNoVlan()
{
    const QString filter = rxStatsFilterExpression(DLT_NULL, kMagic);

    QVERIFY(!filter.contains("vlan"));
    QVERIFY(filter.contains("not (icmp)"));
    QCOMPARE(filter, QString(kNullFilter));
#ifdef Q_OS_LINUX
    QVERIFY(filter.endsWith(kSignature));
    QVERIFY(rxStatsFilterExpression(DLT_EN10MB, kMagic).endsWith(kSignature));
#else
    QVERIFY(filter.startsWith(kSignature));
    QVERIFY(rxStatsFilterExpression(DLT_EN10MB, kMagic).startsWith(kSignature));
#endif
}

void TestPcapFilters::sendQueueByLinkType()
{
    QVERIFY(!sendQueueSupported(DLT_NULL));
    QVERIFY(sendQueueSupported(DLT_EN10MB));
}

void TestPcapFilters::rpcExcludeFilter()
{
    QCOMPARE(rpcCaptureExcludeFilter(7878), QString("not (tcp port 7878)"));
    QCOMPARE(rpcCaptureExcludeFilter(7879), QString("not (tcp port 7879)"));
}

void TestPcapFilters::filtersCompile_data()
{
    QTest::addColumn<int>("linkType");

    QTest::newRow("null") << int(DLT_NULL);
    QTest::newRow("ethernet") << int(DLT_EN10MB);
}

void TestPcapFilters::filtersCompile()
{
    if (!pcapUnavailable_.isEmpty())
        QSKIP(qPrintable(pcapUnavailable_));

    QFETCH(int, linkType);

    const QString rx = rxStatsFilterExpression(linkType, kMagic);
    QCOMPARE(compileError(linkType, rx), QString());
    QCOMPARE(compileError(linkType, rpcCaptureExcludeFilter(7878)), QString());
}

void TestPcapFilters::vlanFilterNeedsEthernet()
{
    if (!pcapUnavailable_.isEmpty())
        QSKIP(qPrintable(pcapUnavailable_));

    // What the filter of Ethernet did on Npcap's loopback adapter
    const QString error = compileError(DLT_NULL, kEthernetFilter);
    qDebug("pcap_geterr: %s", qPrintable(error));
    QVERIFY(error.contains("VLAN", Qt::CaseInsensitive));
}

QTEST_GUILESS_MAIN(TestPcapFilters)
#include "tst_pcapfilters.moc"
