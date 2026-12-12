# PDML fixtures

The PDML (`-Tpdml`) that tshark makes of two captures of the corpus, for the
PDML import tests (`tst_pdmlimport`), which read them without running tshark:

- `pcap-le-usec.pcap.pdml`
- `pcapng-le-single.pcapng.pdml`

They were made with TShark (Wireshark) 5.0.0, from `tests/corpus`, with
`TZ=UTC` (so `frame.time` says UTC and no local time zone ends up in the
files) and a relative capture name (so `capture_file` has no path). From
PowerShell, `cmd` writes the bytes as they are (the redirection of PowerShell
5.1 would turn them into UTF-16):

```powershell
Push-Location tests/corpus
cmd /c 'set TZ=UTC&& "C:\Program Files\Wireshark\tshark.exe" -r pcap-le-usec.pcap -otcp.desegment_tcp_streams:FALSE -Tpdml > pdml\pcap-le-usec.pcap.pdml'
cmd /c 'set TZ=UTC&& "C:\Program Files\Wireshark\tshark.exe" -r pcapng-le-single.pcapng -otcp.desegment_tcp_streams:FALSE -Tpdml > pdml\pcapng-le-single.pcapng.pdml'
Pop-Location
```

The line ends were then changed from CRLF to LF, like every text file of the
repository (`.gitattributes`). Line 3 of each file is a comment of tshark that
names its install folder (`C:\Program Files\Wireshark`): it is not a personal
path.

`pcap-le-usec.pcap.txt` is the `dumpImport()` of the current PDML path
(`PcapFileFormat::open()` with `ViaPdml`, `UseLegacyImporter` and without `DoDiff`) for
`pcap-le-usec.pcap`, written before the PDML reader got its `PacketSource`
(`OST_CORPUS_WRITE_REFERENCES=1`, `legacyPdmlMatchesReference` of
`tst_pdmlimport`, with the tshark above). Both PDML paths must keep giving it.
`dumpImport()` hashes the content of the first protocol of a stream, which for
a PDML stream is not a hex dump, so the `fnv` of its lines is the hash of
nothing: the reference records the frame length and the packet rate.

`pcap-le-usec.pcap.streams.txt` is the stronger reference: the protobuf text
format (`TextFormat::PrintToString`) of the whole stream list, so every
protocol and field the PDML reader built is in it. It was generated with
`LegacyPacketSource` already in place (after the PacketSource change, with the
same `OST_CORPUS_WRITE_REFERENCES=1` run), not before it: that the old and the
new code give the same streams was checked by reading the code (the old code
called `readPacket()` and ignored its result, as `LegacyPacketSource::next()`
does), and the first reference above, which does come from the old code, still
matches. The test checks that the file has no absolute path.
