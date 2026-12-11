# This file is part of "Ostinato"
#
# This is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <http://www.gnu.org/licenses/>

"""Synthetic capture corpus of tests/corpus: 44 captures and their .expect files.

usage: python tools/capture-corpus/make_corpus.py --out tests/corpus
       python tools/capture-corpus/make_corpus.py --check tests/corpus
       python tools/capture-corpus/make_corpus.py --large FILE --bytes N

--out DIR writes the 23 PCAP, 16 PCAPNG and 5 gzip captures and one .expect
file for each (the truth about the capture: format, header, interfaces,
packets and how the file ends; see tests/corpus/README.md). --check DIR makes
them in memory and compares them byte by byte with the files of DIR: it names
the files that are missing, that differ and that are left over (only the
*.pcap, *.pcapng, *.gz and *.expect files of the top level count; README.md
and legacy/ are ignored) and exits with 1 if there is any, with 0 if not.
--large FILE --bytes N writes a big classic PCAP for the benchmarks (not part of
the corpus): little endian, microseconds, snaplen 65535, Ethernet, packets of
1514 bytes 1 ms apart from 0, until the file has N bytes or more. It writes in
blocks, never holding the file in memory, and prints packets=<n> bytes=<size>.

The output is deterministic and needs only the Python standard library. The
gzip members are written here, by hand (stored and fixed Huffman blocks of
literals only), and not by gzip or zlib.compress, so the bytes do not depend
on the zlib of the machine (zlib on Linux, zlib-ng in Python for Windows).
zlib.crc32 is deterministic and is used for the CRC. The generator checks its
own gzip files with the gzip module and stops with a message if one is wrong.
"""
import argparse
import gzip
import os
import struct
import sys
import zlib

T = 1_700_000_000
MAX_IMPORT = 262144


# ---------------------------------------------------------------- packets

def frame(n, i):
    """The n bytes of packet number i of a file: Ethernet header, then a pattern."""
    head = bytes.fromhex("020000000001" "020000000002") + b"\x88\xb5"
    body = bytes((j * 13 + i * 37 + 0x5A) & 0xFF for j in range(14, n))
    return (head + body)[:n]


def fnv1a64(data):
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


class Iface:
    """What an interface declares (a PCAP file header counts as one)."""

    def __init__(self, link=1, snaplen=0, tsresol=None, tsoffset=None,
                 fcslen=None, fcs=None):
        self.link = link
        self.snaplen = snaplen
        self.tsresol = tsresol
        self.tsoffset = tsoffset
        self.fcslen = fcslen
        self.fcs = fcs if fcs is not None else (-1 if fcslen is None else fcslen)

    def resol(self):
        return 6 if self.tsresol is None else self.tsresol

    def units(self):
        v = self.resol()
        return 2 ** (v & 0x7F) if v & 0x80 else 10 ** v

    def ts_text(self):
        v = self.resol()
        return "2^%d" % (v & 0x7F) if v & 0x80 else "10^%d" % v

    def offset(self):
        return self.tsoffset or 0

    def line(self, section, ident):
        return ("interface %d %d link=%d snaplen=%d ts=%s offset=%d fcs=%d"
                % (section, ident, self.link, self.snaplen, self.ts_text(),
                   self.offset(), self.fcs))


def packet_line(index, section, ident, data, origlen, ticks, iface):
    if ticks is None:
        ts = "none sec=0 ns=0"
    else:
        units = iface.units()
        ts = "%d sec=%d ns=%d" % (ticks, ticks // units + iface.offset(),
                                  (ticks % units) * 10 ** 9 // units)
    return ("packet %d %d %d caplen=%d origlen=%d ts=%s fnv=%016x"
            % (index, section, ident, len(data), origlen, ts, fnv1a64(data)))


def us(micro):
    """Microseconds after T as a (seconds, microseconds) pair."""
    return T + micro // 1_000_000, micro % 1_000_000


# ------------------------------------------------------------------- PCAP

def pcap_fcs(network):
    return 2 * (network >> 29) if network & 0x10000000 else -1


def pcap_bytes(packets, big=False, nano=False, snaplen=65535, version=(2, 4),
               network=1):
    """packets: (sec, frac, data, origlen) tuples."""
    e = ">" if big else "<"
    out = struct.pack(e + "IHHiIII", 0xA1B23C4D if nano else 0xA1B2C3D4,
                      version[0], version[1], 0, 0, snaplen, network)
    for sec, frac, data, orig in packets:
        out += struct.pack(e + "IIII", sec, frac, len(data), orig) + data
    return out


def pcap_lines(packets, big=False, nano=False, snaplen=65535, version=(2, 4),
               network=1, interface=True):
    iface = Iface(network, snaplen, 9 if nano else 6, fcs=pcap_fcs(network))
    lines = ["format pcap", "gzip no",
             "header version=%d.%d endian=%s" % (version[0], version[1],
                                                  "be" if big else "le")]
    if interface:
        lines.append(iface.line(0, 0))
    for k, (sec, frac, data, orig) in enumerate(packets):
        lines.append(packet_line(k, 0, 0, data, orig,
                                 sec * iface.units() + frac, iface))
    return lines


def pk(sec, frac, n, k, orig=None):
    data = frame(n, k)
    return (sec, frac, data, len(data) if orig is None else orig)


def std3(nano=False):
    k = 1000 if nano else 1
    return [pk(T, 0, 60, 0), pk(T, 1000 * k, 70, 1), pk(T, 3000 * k, 1514, 2)]


def pcap_case(packets, end="end eof", valid=None, **kw):
    """(bytes, lines) of a well formed file; valid packets are listed."""
    data = pcap_bytes(packets, **kw)
    lines = pcap_lines(packets if valid is None else packets[:valid], **kw)
    return data, lines + [end]


# ----------------------------------------------------------------- PCAPNG

def pad4(b):
    return b + b"\x00" * (-len(b) % 4)


class Ng:
    """Writes a PCAPNG file and the lines it expects as it goes."""

    def __init__(self):
        self.out = bytearray()
        self.lines = ["format pcapng", "gzip no"]
        self.e = "<"
        self.section = -1
        self.ifaces = []
        self.count = 0

    def block(self, btype, body):
        body = pad4(body)
        total = 12 + len(body)
        return struct.pack(self.e + "II", btype, total) + body + \
            struct.pack(self.e + "I", total)

    def raw(self, data):
        self.out += data

    def shb(self, big=False):
        self.e = ">" if big else "<"
        self.section += 1
        self.ifaces = []
        if self.section == 0:
            self.lines.append("header version=1.0 endian=%s"
                              % ("be" if big else "le"))
        e = self.e
        self.raw(self.block(0x0A0D0D0A,
                            struct.pack(e + "IHHq", 0x1A2B3C4D, 1, 0, -1)))

    def options(self, items):
        if not items:
            return b""
        out = b""
        for code, value in items:
            out += struct.pack(self.e + "HH", code, len(value)) + pad4(value)
        return out + struct.pack(self.e + "HH", 0, 0)

    def idb(self, link=1, snaplen=0, tsresol=None, tsoffset=None, fcslen=None):
        e = self.e
        items = []
        if tsresol is not None:
            items.append((9, bytes([tsresol])))
        if tsoffset is not None:
            items.append((14, struct.pack(e + "q", tsoffset)))
        if fcslen is not None:
            items.append((13, bytes([fcslen])))
        iface = Iface(link, snaplen, tsresol, tsoffset, fcslen)
        self.lines.append(iface.line(self.section, len(self.ifaces)))
        self.ifaces.append(iface)
        self.raw(self.block(1, struct.pack(e + "HHI", link, 0, snaplen)
                            + self.options(items)))

    def epb_block(self, ident, ticks, data, origlen=None):
        origlen = len(data) if origlen is None else origlen
        return self.block(6, struct.pack(self.e + "IIIII", ident, ticks >> 32,
                                         ticks & 0xFFFFFFFF, len(data),
                                         origlen) + data)

    def epb(self, ident, ticks, n):
        data = frame(n, self.count)
        iface = self.ifaces[ident]
        self.lines.append(packet_line(self.count, self.section, ident, data,
                                      len(data), ticks, iface))
        self.count += 1
        self.raw(self.epb_block(ident, ticks, data))

    def spb(self, origlen, n):
        data = frame(n, self.count)
        self.lines.append(packet_line(self.count, self.section, 0, data,
                                      origlen, None, self.ifaces[0]))
        self.count += 1
        self.raw(self.block(3, struct.pack(self.e + "I", origlen) + data))

    def result(self, end="end eof"):
        return bytes(self.out), self.lines + [end]


def ticks_us(micro, per_us=1):
    return T * 10 ** 6 * per_us + micro * per_us


def ng_std3(ng, ident=0):
    for n, micro in ((60, 0), (70, 1000), (1514, 3000)):
        ng.epb(ident, ticks_us(micro), n)


def ng_single(big):
    ng = Ng()
    ng.shb(big)
    ng.idb()
    ng_std3(ng)
    return ng.result()


def ng_multi_section():
    ng = Ng()
    ng.shb(False)
    ng.idb()
    ng.epb(0, ticks_us(0), 60)
    ng.epb(0, ticks_us(1000), 70)
    ng.shb(True)
    ng.idb()
    ng.epb(0, ticks_us(3000), 80)
    ng.epb(0, ticks_us(6000), 90)
    return ng.result()


def ng_multi_interface():
    ng = Ng()
    ng.shb()
    ng.idb()
    ng.idb(tsresol=9)
    ng.epb(0, T * 10 ** 6, 60)
    ng.epb(1, T * 10 ** 9 + 500_000, 70)
    ng.epb(0, T * 10 ** 6 + 1000, 80)
    ng.epb(1, T * 10 ** 9 + 2_000_000, 90)
    return ng.result()


def ng_tsresol_binary():
    ng = Ng()
    ng.shb()
    ng.idb(tsresol=0x94)
    ng.epb(0, 3 * 2 ** 20 + 2 ** 19, 60)
    ng.epb(0, 4 * 2 ** 20, 70)
    return ng.result()


def ng_tsoffset():
    ng = Ng()
    ng.shb()
    ng.idb(tsoffset=100)
    ng.epb(0, 1_000_000, 60)
    ng.epb(0, 1_500_000, 70)
    return ng.result()


def ng_spb():
    ng = Ng()
    ng.shb()
    ng.idb(snaplen=64)
    ng.spb(60, 60)
    ng.spb(100, 64)
    return ng.result()


def ng_unknown_blocks():
    ng = Ng()
    e = ng.e
    ng.shb()
    ng.idb()
    host = bytes([192, 0, 2, 1]) + b"host.example\x00"
    nrb = struct.pack(e + "HH", 1, len(host)) + pad4(host) + \
        struct.pack(e + "HH", 0, 0)
    ng.raw(ng.block(4, nrb))
    ng.epb(0, ticks_us(0), 60)
    ng.raw(ng.block(5, struct.pack(e + "III", 0, T >> 32, T & 0xFFFFFFFF)))
    ng.raw(ng.block(0x00000BAD, struct.pack(e + "I", 32473) + b"\x01\x02\x03\x04"))
    ng.raw(ng.block(0x00000F0F, bytes(range(8))))
    ng.epb(0, ticks_us(1000), 70)
    return ng.result()


def ng_odd_lengths():
    ng = Ng()
    ng.shb()
    ng.idb()
    ng.epb(0, ticks_us(0), 61)
    ng.epb(0, ticks_us(1000), 63)
    return ng.result()


def ng_fcslen():
    ng = Ng()
    ng.shb()
    ng.idb(fcslen=4)
    ng.epb(0, ticks_us(0), 64)
    ng.epb(0, ticks_us(1000), 74)
    return ng.result()


def ng_linktype_unused():
    ng = Ng()
    ng.shb()
    ng.idb(link=1)
    ng.idb(link=105)
    ng_std3(ng, 0)
    return ng.result()


def ng_linktype_used():
    ng = Ng()
    ng.shb()
    ng.idb(link=1)
    ng.idb(link=105)
    ng.epb(0, ticks_us(0), 60)
    ng.epb(1, ticks_us(1000), 70)
    ng.epb(0, ticks_us(3000), 1514)
    return ng.result()


def ng_bad_block_length():
    ng = Ng()
    ng.shb()
    ng.idb()
    ng.epb(0, ticks_us(0), 60)
    ng.raw(struct.pack("<II", 6, 13) + bytes(20))
    return ng.result("end error MalformedBlock 1")


def ng_trunc_block():
    ng = Ng()
    ng.shb()
    ng.idb()
    ng.epb(0, ticks_us(0), 60)
    ng.raw(ng.epb_block(0, ticks_us(1000), frame(70, 1))[:20])
    return ng.result("end error TruncatedPacketData 1")


def ng_unknown_interface():
    ng = Ng()
    ng.shb()
    ng.idb()
    ng.epb(0, ticks_us(0), 60)
    ng.raw(ng.epb_block(3, ticks_us(1000), frame(70, 1)))
    return ng.result("end error MalformedBlock 1")


# ------------------------------------------------------------------- gzip

class BitWriter:
    """Deflate bit order: the first bit goes to the least significant bit."""

    def __init__(self):
        self.out = bytearray()
        self.acc = 0
        self.n = 0

    def bit(self, b):
        self.acc |= b << self.n
        self.n += 1
        if self.n == 8:
            self.out.append(self.acc)
            self.acc = 0
            self.n = 0

    def number(self, value, count):
        """A number: least significant bit first."""
        for i in range(count):
            self.bit((value >> i) & 1)

    def code(self, value, count):
        """A Huffman code: most significant bit first."""
        for i in range(count - 1, -1, -1):
            self.bit((value >> i) & 1)

    def finish(self):
        if self.n:
            self.out.append(self.acc)
        return bytes(self.out)


def deflate_stored(data):
    out = bytearray()
    pos = 0
    while True:
        chunk = data[pos:pos + 65535]
        pos += len(chunk)
        final = pos >= len(data)
        out.append(1 if final else 0)
        out += struct.pack("<HH", len(chunk), len(chunk) ^ 0xFFFF) + chunk
        if final:
            return bytes(out)


def deflate_fixed(data):
    """One final block of fixed Huffman codes, literals only."""
    w = BitWriter()
    w.number(1, 1)  # BFINAL
    w.number(1, 2)  # BTYPE 01
    for v in data:
        if v <= 143:
            w.code(0x30 + v, 8)
        else:
            w.code(0x190 + v - 144, 9)
    w.code(0, 7)  # end of block, code 256
    return w.finish()


def gzip_member(data, kind):
    body = deflate_fixed(data) if kind == "fixed" else deflate_stored(data)
    return (b"\x1f\x8b\x08\x00\x00\x00\x00\x00\x00\xff" + body
            + struct.pack("<II", zlib.crc32(data) & 0xFFFFFFFF,
                          len(data) & 0xFFFFFFFF))


def with_gzip(lines):
    return [("gzip yes" if x == "gzip no" else x) for x in lines]


def check_gzip_ok(name, blob, content):
    try:
        got = gzip.decompress(blob)
    except Exception as exc:
        raise SystemExit("self-check: %s does not decompress: %r" % (name, exc))
    if got != content:
        raise SystemExit("self-check: %s decompresses to other bytes" % name)


def check_gzip_broken(name, blob):
    try:
        gzip.decompress(blob)
    except Exception:
        return
    raise SystemExit("self-check: %s should not decompress cleanly" % name)


# ----------------------------------------------------------------- corpus

def build():
    """Name to bytes of every file of the corpus, .expect files included."""
    cases = {}  # capture name -> (bytes, lines)

    cases["pcap-le-usec.pcap"] = pcap_case(std3())
    cases["pcap-be-usec.pcap"] = pcap_case(std3(), big=True)
    cases["pcap-le-nsec.pcap"] = pcap_case(std3(True), nano=True)
    cases["pcap-be-nsec.pcap"] = pcap_case(std3(True), big=True, nano=True)
    cases["pcap-empty.pcap"] = pcap_case([])

    cases["pcap-caplen-lt-origlen.pcap"] = pcap_case(
        [pk(T, 0, 60, 0, 1514), pk(T, 1000, 70, 1, 1514),
         pk(T, 3000, 96, 2, 1514)], snaplen=96)
    cases["pcap-equal-ts.pcap"] = pcap_case(
        [pk(T, 0, 60, 0), pk(T, 0, 60, 1), pk(T, 500, 60, 2)])
    cases["pcap-decreasing-ts.pcap"] = pcap_case(
        [pk(T + 10, 0, 60, 0), pk(T + 5, 0, 60, 1), pk(T + 6, 0, 60, 2)])
    cases["pcap-zero-length-packet.pcap"] = pcap_case(
        [pk(T, 0, 60, 0), pk(T, 1000, 0, 1), pk(T, 2000, 60, 2)])
    cases["pcap-max-packet.pcap"] = pcap_case(
        [pk(T, 0, MAX_IMPORT, 0)], snaplen=MAX_IMPORT)
    cases["pcap-over-max.pcap"] = pcap_case(
        [pk(T, 0, 60, 0), pk(T, 1000, MAX_IMPORT + 1, 1)], snaplen=0,
        valid=1, end="end error PacketTooLarge 1")
    cases["pcap-linktype-105.pcap"] = pcap_case(std3(), network=105)
    cases["pcap-version-2-3.pcap"] = pcap_case(
        std3(), version=(2, 3), valid=0,
        end="end error UnsupportedVersion 0")
    # no interface line: the header is refused before it is accepted
    data, lines = cases["pcap-version-2-3.pcap"]
    cases["pcap-version-2-3.pcap"] = (
        data, [x for x in lines if not x.startswith("interface ")])
    cases["pcap-fcs-flag.pcap"] = pcap_case(std3(), network=0x50000001)
    cases["pcap-snaplen-zero.pcap"] = pcap_case(std3(), snaplen=0)
    cases["pcap-snaplen-huge.pcap"] = pcap_case(std3(), snaplen=0xFFFFFFFF)
    cases["pcap-incl-above-snaplen.pcap"] = pcap_case(
        [pk(T, 0, 60, 0), pk(T, 1000, 70, 1)], snaplen=64, valid=1,
        end="end error CapturedAboveSnapLen 1")

    le_usec = cases["pcap-le-usec.pcap"][0]
    cases["pcap-trunc-file-header.pcap"] = (
        le_usec[:10], ["format pcap", "gzip no",
                       "end error TruncatedFileHeader 0"])

    first = [pk(T, 0, 60, 0)]
    head = pcap_bytes(first)
    data, lines = pcap_case(first, end="end error TruncatedPacketHeader 1")
    cases["pcap-trunc-packet-header.pcap"] = (
        head + struct.pack("<II", T, 1000), lines)
    data, lines = pcap_case(first, end="end error TruncatedPacketData 1")
    cases["pcap-trunc-packet-data.pcap"] = (
        head + struct.pack("<IIII", T, 1000, 100, 100) + frame(40, 1), lines)
    cases["pcap-trailing-bytes.pcap"] = (
        le_usec + b"\x00",
        pcap_case(std3(), end="end error TruncatedPacketHeader 3")[1])
    cases["pcap-1-byte.pcap"] = (
        b"\xd4", ["format unknown", "gzip no", "end error NoMagic 0"])
    cases["pcap-2-bytes.pcap"] = (
        b"\xd4\xc3", ["format unknown", "gzip no",
                      "end error TruncatedFileHeader 0"])

    cases["pcapng-le-single.pcapng"] = ng_single(False)
    cases["pcapng-be-single.pcapng"] = ng_single(True)
    cases["pcapng-multi-section.pcapng"] = ng_multi_section()
    cases["pcapng-multi-interface.pcapng"] = ng_multi_interface()
    cases["pcapng-tsresol-binary.pcapng"] = ng_tsresol_binary()
    cases["pcapng-tsoffset.pcapng"] = ng_tsoffset()
    cases["pcapng-spb.pcapng"] = ng_spb()
    cases["pcapng-unknown-blocks.pcapng"] = ng_unknown_blocks()
    cases["pcapng-odd-lengths.pcapng"] = ng_odd_lengths()
    cases["pcapng-fcslen.pcapng"] = ng_fcslen()
    cases["pcapng-linktype-105-unused.pcapng"] = ng_linktype_unused()
    cases["pcapng-linktype-105-used.pcapng"] = ng_linktype_used()
    cases["pcapng-bad-block-length.pcapng"] = ng_bad_block_length()
    cases["pcapng-trunc-block.pcapng"] = ng_trunc_block()
    cases["pcapng-unknown-interface.pcapng"] = ng_unknown_interface()
    cases["pcapng-not-a-capture.pcapng"] = (
        b"This is not a capture file.\n",
        ["format unknown", "gzip no", "end error NotACapture 0"])

    # gzip
    le_data, le_lines = cases["pcap-le-usec.pcap"]
    good = gzip_member(le_data, "fixed")
    check_gzip_ok("pcap-le-usec.pcap.gz", good, le_data)
    cases["pcap-le-usec.pcap.gz"] = (good, with_gzip(le_lines))

    ng_data, ng_lines = cases["pcapng-le-single.pcapng"]
    blob = gzip_member(ng_data, "stored")
    check_gzip_ok("pcapng-le-single.pcapng.gz", blob, ng_data)
    cases["pcapng-le-single.pcapng.gz"] = (blob, with_gzip(ng_lines))

    sizes = (60, 70, 80, 90, 100, 110)
    multi = pcap_case([pk(T, 1000 * i, n, i) for i, n in enumerate(sizes)])
    cut = 24 + 16 + 30  # 30 bytes into the data of the first packet (index 0)
    blob = gzip_member(multi[0][:cut], "fixed") + \
        gzip_member(multi[0][cut:], "stored")
    check_gzip_ok("multi-member.pcap.gz", blob, multi[0])
    cases["multi-member.pcap.gz"] = (blob, with_gzip(multi[1]))

    body = with_gzip(le_lines[:-1]) + ["end error CorruptCompressed 3"]
    blob = good[:-4]
    check_gzip_broken("trunc.pcap.gz", blob)
    cases["trunc.pcap.gz"] = (blob, body)
    crc = struct.unpack("<I", good[-8:-4])[0] ^ 0xFFFFFFFF
    blob = good[:-8] + struct.pack("<I", crc) + good[-4:]
    check_gzip_broken("bad-crc.pcap.gz", blob)
    cases["bad-crc.pcap.gz"] = (blob, body)

    files = {}
    for name, (data, lines) in cases.items():
        files[name] = data
        files[name + ".expect"] = ("\n".join(lines) + "\n").encode("utf-8")
    return files


def corpus_files(directory):
    return sorted(n for n in os.listdir(directory)
                  if os.path.isfile(os.path.join(directory, n))
                  and n.endswith((".pcap", ".pcapng", ".gz", ".expect")))


def write(directory):
    files = build()
    os.makedirs(directory, exist_ok=True)
    for name, data in sorted(files.items()):
        with open(os.path.join(directory, name), "wb") as f:
            f.write(data)
    print("wrote %d files to %s" % (len(files), directory))
    return 0


def check(directory):
    if not os.path.isdir(directory):
        print("%s is not a directory" % directory, file=sys.stderr)
        return 1
    files = build()
    present = corpus_files(directory)
    problems = 0
    for name in sorted(files):
        path = os.path.join(directory, name)
        if name not in present:
            print("missing: %s" % name)
            problems += 1
        else:
            with open(path, "rb") as f:
                if f.read() != files[name]:
                    print("differs: %s" % name)
                    problems += 1
    for name in present:
        if name not in files:
            print("extra: %s" % name)
            problems += 1
    if problems:
        print("%d difference(s) between %s and the generator" % (problems, directory))
        return 1
    print("ok: %d files of %s match the generator" % (len(files), directory))
    return 0


def write_large(path, minimum):
    """Streams a PCAP of 1514-byte packets until it has at least `minimum` bytes."""
    record = 16 + 1514
    count = max(0, -(-(minimum - 24) // record))
    block = 1 << 20
    with open(path, "wb") as f:
        f.write(pcap_bytes([]))
        buf = bytearray()
        for i in range(count):
            data = (struct.pack("<I", i & 0xFFFFFFFF) * 379)[:1514]
            buf += struct.pack("<IIII", i // 1000, i % 1000 * 1000, 1514, 1514)
            buf += data
            if len(buf) >= block:
                f.write(buf)
                buf.clear()
        f.write(buf)
    print("packets=%d bytes=%d" % (count, 24 + count * record))


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--out", metavar="DIR", help="write the corpus to DIR")
    group.add_argument("--check", metavar="DIR",
                       help="compare DIR with the corpus the generator makes")
    group.add_argument("--large", metavar="FILE",
                       help="write a big PCAP for the benchmarks (needs --bytes)")
    parser.add_argument("--bytes", type=int, metavar="N",
                        help="minimum size of the --large file")
    args = parser.parse_args()
    if args.large:
        if not args.bytes or args.bytes < 24:
            parser.error("--large needs --bytes N (at least 24)")
        write_large(args.large, args.bytes)
        return 0
    if args.bytes is not None:
        parser.error("--bytes is only for --large")
    return write(args.out) if args.out else check(args.check)


if __name__ == "__main__":
    sys.exit(main())
