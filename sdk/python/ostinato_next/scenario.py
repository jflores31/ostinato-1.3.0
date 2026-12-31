# SPDX-License-Identifier: GPL-3.0-or-later
"""A UDP stream and the document that carries it (docs/next/SCENARIO_FORMAT.md).
Other protocols are written as that document says. The Controller checks it."""

import ipaddress
import re


def _mac(text):
    if not re.fullmatch(r"[0-9A-Fa-f]{2}([:-])(?:[0-9A-Fa-f]{2}\1){4}"
                        r"[0-9A-Fa-f]{2}", text):
        raise ValueError(f"not a MAC address: {text!r}")
    return str(int(re.sub("[:-]", "", text), 16))


def udp_stream(*, dst_mac, src_mac, dst_ip, src_ip, dst_port, src_port,
               frame_len=128, rate=100, unit="pps", duration_sec=1):
    """An Ethernet, IPv4 and UDP stream; frame_len counts the FCS."""
    return {
        "stream": {
            "stream_id": {"id": 1},
            "core": {"is_enabled": True, "frame_len": frame_len},
            "protocol": [
                # Without the modes drone resolves the addresses by itself
                {"protocol_id": {"id": 100}, "[OstProto.mac]": {
                    "dst_mac": _mac(dst_mac), "dst_mac_mode": "e_mm_fixed",
                    "src_mac": _mac(src_mac), "src_mac_mode": "e_mm_fixed"}},
                {"protocol_id": {"id": 200}, "[OstProto.eth2]": {}},
                {"protocol_id": {"id": 301}, "[OstProto.ip4]": {
                    "src_ip": int(ipaddress.IPv4Address(src_ip)),
                    "dst_ip": int(ipaddress.IPv4Address(dst_ip))}},
                {"protocol_id": {"id": 401}, "[OstProto.udp]": {
                    "src_port": src_port, "is_override_src_port": True,
                    "dst_port": dst_port, "is_override_dst_port": True}},
                {"protocol_id": {"id": 101}, "[OstProto.payload]": {}},
            ],
        },
        "rate": {"value": rate, "unit": unit},
        "duration_sec": duration_sec,
    }


def port(agent, name, *streams, **more):
    """A port of the document; its streams are numbered from 1."""
    numbered = [
        {**entry, "stream": {**entry["stream"], "stream_id": {"id": number}}}
        for number, entry in enumerate(streams, 1)]
    # A port that only receives, or with "astf", has no streams
    return {"agent": agent, "port": str(name),
            **({"streams": numbered} if numbered else {}), **more}


def scenario(*ports, seed=None):
    document = {"format": "ostinato-scenario", "version": 1,
                "ports": list(ports)}
    if seed is not None:
        document["seed"] = seed
    return document
