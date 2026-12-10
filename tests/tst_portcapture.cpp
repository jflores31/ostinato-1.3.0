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

// The capture file of a client Port (Port::getCaptureFile()): a new file
// replaces the previous one, and the last one is removed with the port.
#include "port.h"
#include "protocolmanager.h"

#include <QApplication>
#include <QFile>
#include <QMainWindow>
#include <QtTest>

extern ProtocolManager *OstProtocolManager;

// client/port.cpp parents its progress dialogs to the main window
QMainWindow *mainWindow = nullptr;

class TestPortCapture : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void destructorRemovesCaptureFile();
    void newCaptureFileRemovesThePrevious();
    void portWithoutCaptureFile();

private:
    static QString createCaptureFile(Port *port);
};

void TestPortCapture::initTestCase()
{
    OstProtocolManager = new ProtocolManager();
}

// Creates the file the way PortGroup::viewCapture() does and leaves it closed
QString TestPortCapture::createCaptureFile(Port *port)
{
    QTemporaryFile *file = port->getCaptureFile();
    if (!file || !file->open())
        return QString();
    file->write("captured traffic");
    const QString name = file->fileName();
    file->close();
    return name;
}

void TestPortCapture::destructorRemovesCaptureFile()
{
    Port *port = new Port(0, 0);
    const QString name = createCaptureFile(port);
    QVERIFY(!name.isEmpty());
    QVERIFY(QFile::exists(name));

    delete port;

    QVERIFY2(!QFile::exists(name), qPrintable("capture file left behind: " + name));
}

void TestPortCapture::newCaptureFileRemovesThePrevious()
{
    Port port(0, 0);
    const QString first = createCaptureFile(&port);
    QVERIFY(!first.isEmpty());
    QVERIFY(QFile::exists(first));

    const QString second = createCaptureFile(&port);
    QVERIFY(!second.isEmpty());

    QVERIFY(!QFile::exists(first));
    QVERIFY(QFile::exists(second));
}

void TestPortCapture::portWithoutCaptureFile()
{
    Port *port = new Port(0, 0);
    delete port;
}

int main(int argc, char *argv[])
{
    // Widgets are created without showing them; no display needed
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestPortCapture test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_portcapture.moc"
