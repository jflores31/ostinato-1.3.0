/*
Copyright (C) 2011 Srivats P.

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
#ifndef _PCAP_FILE_FORMAT_H
#define _PCAP_FILE_FORMAT_H

#include "streamfileformat.h"
#include "ui_pcapfileimport.h"

#include <QDataStream>
#include <QVariantMap>

class PcapImportOptionsDialog: public QDialog, public Ui::PcapFileImport
{
public: 
    PcapImportOptionsDialog(QVariantMap *options);
    ~PcapImportOptionsDialog();

private slots:
    void accept();

private:
    QVariantMap *options_;
};

class LegacyPacketSource;
class PcapFileFormat : public StreamFileFormat
{
    friend class LegacyPacketSource;

public:
    PcapFileFormat();
    ~PcapFileFormat();

    bool open(const QString fileName,
            OstProto::StreamConfigList &streams, QString &error);
    bool save(const OstProto::StreamConfigList streams,
            const QString fileName, QString &error);

    virtual QDialog* openOptionsDialog();

    bool isMyFileFormat(const QString fileName);
    bool isMyFileType(const QString fileType);

    // Largest packet accepted when importing, and the limit of the buffer
    // reserved from the file's snaplen; the maximum standard snaplen, as in
    // Wireshark
    static constexpr quint32 kMaxImportSnapLen = 262144;

    // Replaces the import options (keys "ViaPdml", "DoDiff",
    // "UseLegacyImporter" and "CompareWithLegacy", the same ones set by
    // openOptionsDialog(); a key that is missing is false). The Rust reader
    // imports by default; "UseLegacyImporter" selects the importer of 1.3.0.
    // "CompareWithLegacy" is for the direct Rust path ("ViaPdml" off)
    // open() reads the options on the worker thread, so call this only with
    // the thread stopped (before openAsync())
    void setImportOptions(const QVariantMap &options);

private:
    typedef struct {
        quint32 magicNumber;   /* magic number */
        quint16 versionMajor;  /* major version number */
        quint16 versionMinor;  /* minor version number */
        qint32  thisZone;      /* GMT to local correction */
        quint32 sigfigs;       /* accuracy of timestamps */
        quint32 snapLen;       /* max length of captured packets, in octets */
        quint32 network;       /* data link type */
    } PcapFileHeader;

    typedef struct {
        quint32 tsSec;         /* timestamp seconds */
        quint32 tsUsec;        /* timestamp microseconds */
        quint32 inclLen;       /* number of octets of packet saved in file */
        quint32 origLen;       /* actual length of packet */
    } PcapPacketHeader;

    // tshark writes fileName as PCAP in outputFileName (runTshark() rules)
    bool convertToStandardPcap(QString fileName, QString outputFileName,
                               QString &error);
    bool readPacket(PcapPacketHeader &pktHdr, QByteArray &pktBuf,
                    QString *error = nullptr);
    // The default import: the Rust reader reads the capture, after tshark has
    // converted it to PCAP when the Rust reader does not know its format
    bool openRust(const QString &fileName,
                  OstProto::StreamConfigList &streams, QString &error);
    // The direct import with the Rust reader. The bytes come from bytesFile,
    // which is fileName or its conversion to PCAP
    bool openWithRust(const QString &fileName, const QString &bytesFile,
                      OstProto::StreamConfigList &streams, QString &error);
    // The PDML import with the Rust reader giving the packet bytes (from
    // bytesFile); tshark dissects fileName
    bool openPdmlWithRust(const QString &fileName, const QString &bytesFile,
                          OstProto::StreamConfigList &streams, QString &error);
    // Runs tshark with args and its stdout in outputFile. Checks stop_ every
    // 100 ms and kills tshark when it is set. False when tshark cannot start,
    // is cancelled (error empty) or ends with an error without writing
    // anything to outputFile. When it ends with an error after writing
    // something the result is true and error has the warning (exit code and
    // the first 20 lines of its stderr): tshark exits with 14 on a truncated
    // capture, after writing the PDML of the packets it could read
    bool runTshark(const QStringList &args, const QString &outputFile,
                   QString &error);
    // The DoDiff step: what differs between the capture in bytesFile and the
    // imported streams goes to error. False, with the reason in error, if the
    // capture cannot be read again
    bool diffWithOriginal(const QString &bytesFile,
                          const OstProto::StreamConfigList &streams,
                          QString &error);

    QDataStream fd_;
    QVariantMap importOptions_;
};

extern PcapFileFormat pcapFileFormat;

#endif
