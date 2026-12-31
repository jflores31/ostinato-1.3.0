# Scenario documents

A scenario is a JSON document that says what each port of each drone transmits, with the rate in the unit you choose and the duration in seconds. `ostinato-cli` reads it (`common/scenario.{h,cpp}`).

```powershell
ostinato-cli validate <scenario.json> [--online [--allow-agent host[:port]]... [connection]]
ostinato-cli run --scenario <scenario.json> [--replace-streams] [--timeout seconds] [--report file.json] [--allow-agent host[:port]]... [connection]
ostinato-cli schedule <scenario.json> [--speed Mbps]
# connection: [--token-file file] [--tls --pin <SHA-256 fingerprint>]
```

## Document

| Key | Where | | What it holds |
|---|---|---|---|
| `format` | root | required | `"ostinato-scenario"` |
| `version` | root | required | `1` |
| `ports` | root | required | 1 to 64 ports |
| `seed` | root | optional | makes what is random repeatable (see [Seed](#seed)): an integer from 0 to 2^63-1, or a decimal text up to 2^64-1 |
| `agent` | port | required | `host[:port]` of the drone, as `--drone` (port 7878 by default) |
| `port` | port | required | a text: the id if it is a number, otherwise the exact name |
| `transmit_mode` | port | optional | `sequential` (default) or `interleaved` |
| `exact_rates` | port | optional | `true`, only with `interleaved`: each stream goes out within 1 % of its rate (see [Exact rates](#exact-rates)) |
| `streams` | port | required, without `astf` | 1 to 100000 entries; with `stream_stats` `true` it may be missing or `[]` (see [Ports that receive](#ports-that-receive)) |
| `stream_stats` | port | optional | `true`: turn **Stream Statistics** on in the port and report them |
| `astf` | port | optional | TCP connections, in place of `streams` (see [TCP connections](#tcp-connections)) |
| `stream` | entry | required | the protobuf JSON of `OstProto::Stream`, with the field names of `common/protocol.proto`; `stream_id` is required |
| `rate` | entry | optional | `{"value": number, "unit": unit}`; it replaces the rate of the stream |
| `duration_sec` | entry | optional | seconds to send the stream for |

- Protocols are written as protobuf does: `{"protocol_id": {"id": 100}, "[OstProto.mac]": {...}}`. Protobuf writes 64 bit integers as texts; an integer of 2^63 or more must be a text.
- **Without `dst_mac_mode` and `src_mac_mode`, drone does not use the `dst_mac` and `src_mac` you write:** it looks the addresses up (`e_mm_resolve`, the default). To send yours, set both to `e_mm_fixed`. The example at the end does not.
- **`core.is_enabled` is false when missing** and a disabled stream is not sent: a port with streams and none enabled is refused.
- The streams of a port are sent in the order of the document: `run` numbers `stream_id` and `ordinal` again on the port. `stream_id` must still be unique within the port.
- A key the format does not have is an error, so that a document of a newer version is not run by halves. Of a key written twice in one object, the last one counts.
- The token and the certificates never go in the document.
- `localhost:7878` and `127.0.0.1:7878` are two agents, even if they are one drone: write each drone one way, or a port given under both is set up twice.
- Size: 16 MiB at most.

## Ports that receive

```json
{"agent": "127.0.0.1:7878", "port": "eth2", "stream_stats": true}
```

A port with `stream_stats` `true` and no streams only receives. At least one port of the document must send, and `transmit_mode` is refused on a port that does not.

- `run` turns **Stream Statistics** on if it is off (it stays on) and **clears the stream statistics of the port** just before the first start: all of them, also what it counted as sent. It does not touch its streams, with or without `--replace-streams`, and neither starts nor stops it.
- A port that is transmitting is refused (`port_busy`), before anything is changed. Nothing tells the CLI that somebody else is using the port only to receive: their stream statistics are cleared too.
- Its result has `agent`, `port`, `role` `"receive"`, `rx_pkts` and `rx_bytes` (of the port, any traffic included) and `stream_stats`. The stream statistics are read until their received counts stop growing, 10 readings 1.2 s apart at most.
- If drone cannot turn the statistics on, in this port or in one that sends, the run ends with exit code 4 and `error.code` `no_stream_stats` before any port is started.
- A port that sends may also have `stream_stats` `true`. Its statistics start at its own start, so what reached it earlier from another port is not counted: to measure loss, use a port that only receives.

## TCP connections

```json
{"agent": "127.0.0.1:7878", "port": "trex:0",
 "astf": {"client_net": "16.0.0.0/24", "server_net": "48.0.0.0/24",
          "connections_per_sec": 100, "duration_sec": 10,
          "request_bytes": 100, "response_bytes": 1000, "server_port": 80}}
```

A port with `astf` opens TCP connections with TRex in place of sending streams. The seven members are required, and [ENGINE_ADAPTERS.md](ENGINE_ADAPTERS.md#trex-stateful-astf) says what each one takes and what the connections do. **No real TRex server has run it.**

- It needs a port whose engine has `stateful_tcp` (`ostinato-cli ports` shows it): on any other, `unsupported_feature`.
- `streams`, `transmit_mode`, `exact_rates` and `stream_stats` do not go with it: they are `unknown_key`.
- `run` changes nothing of the port, which keeps its streams, with or without `--replace-streams`.
- **The connections take the whole TRex server:** drone refuses them (`port_leased`) if somebody has a lease of another of its ports, also the run itself, for another port of the document.
- Its result has `agent`, `port`, `role` `"transmit"`, `tx_seconds`, which counts the time that the connections take to close, and `astf`: `attempted`, `established`, `closed`, `errors` and `notes`, what went wrong with them. It has no packets and no `rate`: drone does not see them.
- **Connections that fail do not fail the run**, because in a test of a firewall they may be what was expected: the exit code is 0. `warnings` says it if none was established, TRex counted errors or `notes` is not empty (some connections missing, or cut at the end).

## Rate units

L is the average frame length in bytes, FCS included: `frame_len`; `(frame_len_min + frame_len_max) / 2` when the length varies, or `frame_len_min` if it is over the maximum; `(7*64 + 4*594 + 1518) / 12` with IMIX; with a length list, the average of its lengths by their weights.

| `unit` | Packets per second |
|---|---|
| `pps` | value |
| `bps_l2` | value / (8 * L) |
| `bps_l1` | value / (8 * (L + 20)) |
| `line_percent` | value / 100 * speed / (8 * (L + 20)) |

The 20 bytes are the preamble, the start of frame delimiter and the inter-frame gap. `speed` is the one drone gives for the port, in bits per second. With `control.unit` `e_su_packets` the result goes to `packets_per_sec`; with `e_su_bursts`, `bursts_per_sec` = packets per second / `packets_per_burst`.

The value is finite and over 0, and `line_percent` is 100 at most. `line_percent` needs a port whose speed is known.

## Duration

`num_packets = round(packets per second * duration_sec)`, or `num_bursts = round(bursts per second * duration_sec)`, with the rate that stands after `rate`. The count is from 1 to 2^32 - 1. The stop is deterministic because it is a count, not a timer.

- A continuous stream (`control.mode`) and a stream at rate 0 (top speed) have no count: `duration_sec` is refused.
- An interleaved port does not stop at a count: `duration_sec` is refused.
- With a stream that goes back to the start of the list (`control.next` = `e_nw_goto_id`), the duration is that of each turn.

## Seed, length lists and modifiers

These are fields of the stream (`common/protocol.proto`). They need a drone that announces them; Ostinato 1.3.0 does not have them.

```json
"core": {"is_enabled": true, "len_mode": "e_fl_list",
         "length_list": [{"length": 64, "weight": 7}, {"length": 570, "weight": 4}, {"length": 1518}]},
"protocol": [
  {"protocol_id": {"id": 401}, "[OstProto.udp]": {},
   "variable_field": [{"type": "kCounter16", "offset": 2, "mode": "kList",
                       "list_values": [53, 123, 161], "repeat": 4}]}
]
```

### Seed

- With a seed, everything random of a stream (frame length, addresses, fields, payload, `kRandom` modifiers) depends only on the seed and on the number of the frame, so two runs send the same, and the IP, TCP, UDP, ICMP and IGMP checksums are right. Without one, each run differs.
- A stream has its own seed in `core.random_seed`. A stream without it gets one from the `seed` of the document, the position of its port in the document and its `stream_id`: two ports with the same `stream_id` do not send the same. Its own seed wins.

### Length list

- `core.len_mode` `e_fl_list` with `core.length_list`: 1 to 256 entries of `length` (FCS included) and `weight` (1 if missing), the weights adding up to 4096 at most.
- The lengths take turns by their weights, spread out (smooth weighted round-robin): the list above gives 64, 570, 64, 64, 570, 64, 1518, ... and starts again after 12 frames.

### Modifiers

- `mode` `kList` takes the values of `list_values` in order, cut by `mask`; `value`, `count` and `step` do not count.
- `repeat` keeps each value for that many frames, in every mode (1 if missing).
- Past `count`, or the end of the list, a modifier starts again from the first value, and what it writes is cut by `mask`. A `count` or a `repeat` of 0 counts as 1.

### Limits

- drone repeats a ring of built frames: at least 256 of them on Windows and 16 on Linux and BSD, rounded to a multiple of the frames after which the stream varies. Its length differs, so with random values the sequence on the wire can differ between platforms from frame 16 on; two runs on the same engine give the same.
- `Math.random` of a user script does not follow the seed.
- Ostinato 1.3.0 loses these fields without warning when it opens a session or a streams file that has them.
- A drone without these features (1.3.0) is sent nothing: the whole scenario is refused. With a `seed`, each stream names `core.random_seed`.

## Sequence numbers

`sequence_numbers` in the signature of a stream numbers every packet drone sends of it, so that the drone that receives them counts loss, duplicates and reordering (see [ARCHITECTURE.md](ARCHITECTURE.md#loss-duplicates-and-reordering)). The GUI has no control for it: a stream that has it keeps it.

```json
{"protocol_id": {"id": 105}, "[OstProto.sign]": {"stream_guid": 1, "sequence_numbers": true}}
```

- The signature takes 5 more bytes (18 in all): a job (8 bits, another one for each transmit) and a sequence number (24 bits, from 0; it wraps every 16 777 216 packets). Streams with the same `stream_guid` share one sequence.
- A number is used up only when the packet is sent: a local send failure leaves no gap.
- The signature has to be the last thing of the frame: a Payload protocol before it fills the rest (without one, a frame longer than the headers and the signature is padded after it). A frame too short is cut at its end, without a warning. Either way it then has no signature at all. Shortest `frame_len` (FCS included) of a stream with a Payload protocol:

| Signature | Bytes | IPv4/UDP | with VLAN | IPv4/TCP | IPv6/UDP |
|---|---|---|---|---|---|
| without sequence numbers | 13 | 64 | 64 | 71 | 79 |
| with them | 18 | **64** | 68 | 76 | 84 |

- A list with numbered packets is sent packet by packet, on Windows too (without the send queue of Npcap): it is slower at high rates.
- drone corrects the TCP, UDP, ICMP, IGMP and ICMPv6 checksum as it writes the number. It does not correct the inner checksum of a tunnel (IP over IP, GRE), one behind AH or ESP, in an 802.3 (LLC/SNAP) frame, or of a datagram whose signature is in a fragment other than the first. A checksum typed by hand moves by the same difference: a wrong one stays wrong. If an IP or UDP length typed by hand leaves the signature out of the datagram, a right checksum goes out wrong.
- A drone without the feature (1.3.0) is sent nothing: the whole scenario is refused. One that receives these frames counts their GUID as always, with `sequence` `null`.

## validate and run

- `validate` without `--online` opens no connection. It cannot check what depends on a drone (the speed, the capabilities of the port), but it does refuse a length list out of its limits and a `kList` modifier without values. Its result has `agents`, the drones the document names, and `ports` and `streams`, the number of each.
- `validate --online` connects to each agent, finds each port and checks its speed and capabilities. Nothing is changed.
- `run --scenario` checks every port of every agent before it changes any: the port exists, is not transmitting, has no streams (or `--replace-streams`), and its speed and capabilities fit; of a port that only receives, only that it exists and is not transmitting. Then it sets each port up and, when all are built, starts those that send in the order of the document. **The starts are not simultaneous:** they are one RPC call apart.
- `--timeout` (300 s by default) is one for the whole run. When it passes, the ports still sending are stopped.
- If something fails with ports already started, also the loss of an agent, the others are stopped.
- **The ports that send are leased while the run lasts** ([SAFETY.md](SAFETY.md#port-leases)), if drone has leases: one lease per agent, asked for after every check and before any change, of 30 s and renewed by itself. The other users of that drone see `ostinato-cli: ` and the name of the scenario or streams file, without its folder. `run --streams` does the same.
  - A port leased by somebody else is refused with exit code 4 and `error.code` `port_leased`, also one that only receives; the message names the owner. If one agent refuses, nothing changes in any of them.
  - **Ending the CLI ends the transmissions:** after Ctrl+C, or if its computer goes down, drone stops them within 30 s and a second. With a drone without leases (1.3.0) they go on, as before.
  - If somebody breaks the lease, drone stops the ports and the run ends with exit code 4 and `lease_expired`, without results, even if it happens after the last packet: the lease is given back only once the results have been read. The CLI then stops nothing on that agent, whose ports may be another one's.
  - The same agent written in two ways (`127.0.0.1` and `localhost`) is two clients, and one refuses the ports of the other: write it always the same.
- The streams stay on the ports when the run ends, and so does a transmit mode that the run changed.
- `--token-file`, `--tls` and `--pin` are used for every agent: a scenario cannot yet span drones with different tokens or certificates.
- **The token does not go where only the document says.** With a token (`--token-file` or `OSTINATO_DRONE_TOKEN`), each agent must be on this machine (`localhost`, `127.0.0.0/8`, `::1`), be named with `--allow-agent` (one per agent, port 7878 by default), or prove the certificate of `--tls --pin`. Otherwise the CLI connects to none and ends with exit code 2, `error.code` `agent_not_allowed` and the agents in `error.agents`. `validate` without `--online` lists the agents of a document without connecting. Without `--tls` the token travels in clear text to the agents you allow.
- The result has `ports`, one object per port of the document. One that sends has `agent`, `port`, `role` `"transmit"`, `transmit_mode`, `streams`, `tx_pkts`, `tx_bytes`, `tx_attempts`, `tx_failures`, `tx_seconds`, `rate` and `stream_stats`; one that only receives, what [Ports that receive](#ports-that-receive) says. `run --streams` gives `rate` too, without `role`. An error about one port names it in `error.agent` and `error.port`.
- **Frames that could not be sent do not fail the run:** the exit code is 0, a job of the Controller is `completed`, and `warnings` says how many there were. If none leaves, look at the adapter: the loopback one of Npcap reads the first 4 bytes of a frame as the address family, and refuses all of those whose destination MAC starts with `02:00:00:00`. Use `00:00:00:00:00:00` there.
- `tx_seconds` is the duration drone gives for the transmit; without it (1.3.0, or a port that did not stop), that of its stream statistics or the clock of the CLI.
- `rate` compares what was asked with what drone sent (definitions in [ARCHITECTURE.md](ARCHITECTURE.md#achieved-rate)); it is `null` if drone does not give the duration:

```json
{"target_pps": 1000, "achieved_pps": 999.8, "deviation_percent": -0.02,
 "achieved_bps": {"l1": 703859.2, "l2": 543891.2, "l3": 399920},
 "windows": {"count": 9, "min_pps": 998.1, "max_pps": 1001.5}}
```

- `target_pps` is `null` with a stream at top speed. In sequential mode it is the packets of the streams by the time they should take, following `next`; with a stream that goes back to the start, that of one turn. In interleaved mode, the sum of the rates.
- `deviation_percent` is `null` without `target_pps` or with fewer than 100 packets sent. A run stopped by `--timeout` may not have sent a whole turn, and then the deviation says nothing.
- `achieved_bps.l3` is `null` unless every enabled stream starts with the same Ethernet II header, VLAN tags included.
- `windows` is `null` for a transmit too short to have one (about 1 s).
- `stream_stats` is empty unless the port keeps stream statistics: **Stream Statistics** in the port configuration of the GUI, off by default, or `stream_stats` `true` in the document; once on, it stays on while drone runs.
- Each element of `stream_stats` has `sequence`: `null` for a stream without sequence numbers (or a drone that does not count them), or what the port received of them:

```json
{"unique": 98, "duplicates": 1, "reordered": 2, "max_reorder_depth": 3, "late": 0, "stale": 0,
 "gaps": {"1": 1, "2-3": 0, "4-7": 0, "8-15": 0, "16+": 0}}
```

- It also has `latency_stats`: `null` if the port measured nothing of the stream (or a 1.3.0 drone, which does not give it), or its latency in nanoseconds, with the definitions of [ARCHITECTURE.md](ARCHITECTURE.md#latency-and-ipdv). `latency` is still the mean and `jitter` the mean of the absolute IPDV:

```json
{"samples": 120, "min_ns": 41000, "max_ns": 98000, "stddev_ns": 9120.5,
 "p50_ns": 52480, "p95_ns": 71168, "p99_ns": 90624, "p999_ns": null,
 "ipdv": {"min_ns": -31000, "max_ns": 40000, "p99_abs_ns": 38656},
 "timestamp_source": "software-pcap"}
```

- A percentile without enough samples is `null` (2 for p50, 20 for p95, 100 for p99, 1000 for p99.9; drone takes one a second), and so is `ipdv` with one sample.

## schedule

`schedule` says what the schedule of each `interleaved` port gives its streams, without connecting to any drone. `sequential` ports and disabled streams are left out.

drone builds one turn of the schedule and repeats it. The step is the shortest gap between packets (or bursts) of the port, and the turn is the longest one, at least 1000 ns and at least 100 steps. A stream that sends nothing (bursts of 0 packets, or a fixed length of 4 bytes or less, which is only the FCS) takes no part in either. So the rate of a stream is its packets in a turn divided by the turn, which is not always the rate asked for (Ostinato 1.3.0 does the same). With 1000, 7 and 5 pps the turn is 200 ms, the longest gap (5 pps): it holds 200, 2 and 1 packets. The stream of 7 pps sends at 0 and at 143 ms, and again when the turn starts over, so it goes out at 10 pps, 42.9 % over. `exact_rates` corrects it.

`--speed` is the speed of the ports in Mbps. `line_percent` rates need it, and so does the load of the line, `line_load_pct` (`null` without it). A load over 100 % means the port cannot keep up: drone sends the list in order and no faster than the line, so the turn is taken to be longer in that proportion, and the rates and the gaps are given for that longer turn. It is an estimate. The report counts frames of 4 bytes or less (FCS included), which drone does not send.

The report of that example, with only the first of its three streams:

```json
{"command":"schedule","ok":true,"ports":[{"agent":"127.0.0.1:7878","port":"1","exact_rates":false,"turn_ns":200000000,
 "fairness":0.9697,"line_load_pct":null,"order_hash":"87b542f55cdb9ea7","starvation":false,
 "streams":[{"stream_id":1,"packets":200,"target_pps":1000,"scheduled_pps":1000,"deviation_pct":0,"max_gap_ns":1000000,"starved":false}]}]}
```

| Key | What it holds |
|---|---|
| `exact_rates` | that of the port in the document |
| `turn_ns` | duration of the turn |
| `fairness` | Jain's index of scheduled / asked rate, 1 when all get the same share; streams at top speed do not count, unless all are |
| `order_hash` | FNV-1a (64 bits) of the order of the packets of a turn: the same schedule gives the same value |
| `starvation` | some stream is `starved` |
| `packets` | packets of the stream in a turn |
| `target_pps`, `scheduled_pps` | rate asked (0: top speed) and given, in packets per second |
| `deviation_pct` | difference between them; `null` at top speed |
| `max_gap_ns` | longest time between two packets, or bursts, of the stream, also from one turn to the next |
| `starved` | `max_gap_ns` is over twice the period asked |

A deviation or a starved stream is not an error (exit code 0). A scenario with no `interleaved` port gives exit code 2 and `no_interleaved_port`; a turn of more than 10 000 000 packets, or of more than 1 000 000 000 steps multiplied by streams, 2 and `schedule_too_long`; a problem of a stream, `invalid_scenario` as below.

### Exact rates

With `"exact_rates": true` the turn is 1 to 100 times the longest gap, and never shorter than the usual one: the first of them that leaves every stream within 1 % of its rate. With 1000, 7 and 5 pps it is 1 s, and it holds 1000, 7 and 5 packets.

- The list is longer, up to 100 times, and so is the memory it takes. If it does not fit, the transmit fails as any list that does not fit: drone never goes back to the usual schedule by itself.
- Over some 100 Mpps the gaps, which are whole nanoseconds, are already more than 1 % away. Then drone takes the closest turn, and `deviation_pct` says how far it is.
- The 1 % is that of the schedule. A busy machine makes the whole port late, every stream by the same proportion, and drone does not make up for a wait that took too long: with this option as without it.
- It is a setting of the port (`Port.exact_interleaved_rates`), off by default. `run --scenario` turns it off in an interleaved port without the key, so that the result does not depend on what the port had; `run --streams` leaves it as it is, as it does with the mode.
- It needs a drone that announces `exact_interleaved_rates`. Ostinato 1.3.0 does not: the scenario is refused with `unsupported_feature`, before anything changes.

## Issues

A document with problems gives exit code 2, `error.code` `invalid_scenario` and `issues`, a list of at most 100 `{code, field, reason, recommendation}`. `field` is the path in the document, with indexes from 0 (`ports[0].streams[2].rate.value`). The problems of the structure are reported first; those of the values, once the structure is right.

| `code` | When |
|---|---|
| `too_large` | more bytes, ports or streams than the limit |
| `invalid_json` | not JSON, or the root is not an object |
| `unsupported_version` | `version` over 1 |
| `unknown_key` | a key this format does not have |
| `missing_field` | a required field is missing, or a list is empty |
| `invalid_value` | a value of another type or not valid, or another `format` |
| `invalid_stream` | protobuf does not take `stream` |
| `duplicate_stream_id` | two streams of a port with one id |
| `duplicate_port` | the same agent and port twice |
| `out_of_range` | `line_percent` without speed, a count out of range, a frame length the engine of the port cannot send, a member of `astf` that is missing or out of its limits |
| `unsupported_feature` | a duration on an interleaved port, or something the engine of the port does not support |
| `rate_unknown` | only from `ostinato-controller`: TCP connections with a limit of rate |

## Examples

`tests/data/scenarios/seed-and-lists.json` has a seed, a length list and a modifier with a list of values.

`tests/data/scenarios/two-ports.json`: two drones, one port each.

```json
{
  "format": "ostinato-scenario",
  "version": 1,
  "ports": [
    {
      "agent": "127.0.0.1:7878",
      "port": "eth1",
      "transmit_mode": "sequential",
      "streams": [
        {
          "stream": {
            "stream_id": {"id": 1},
            "core": {"name": "udp", "is_enabled": true, "frame_len": 128},
            "control": {"next": "e_nw_goto_next"},
            "protocol": [
              {"protocol_id": {"id": 100},
               "[OstProto.mac]": {"dst_mac": "2199023255553",
                                  "src_mac": "2199023255554"}},
              {"protocol_id": {"id": 200}, "[OstProto.eth2]": {}},
              {"protocol_id": {"id": 301},
               "[OstProto.ip4]": {"src_ip": 3221225985, "dst_ip": 3221225986}},
              {"protocol_id": {"id": 401}, "[OstProto.udp]": {}},
              {"protocol_id": {"id": 101}, "[OstProto.payload]": {}}
            ]
          },
          "rate": {"value": 10, "unit": "line_percent"},
          "duration_sec": 2.5
        },
        {
          "stream": {
            "stream_id": {"id": 2},
            "core": {"name": "bursts", "is_enabled": true, "len_mode": "e_fl_imix"},
            "control": {"unit": "e_su_bursts", "packets_per_burst": 20,
                        "next": "e_nw_stop"}
          },
          "rate": {"value": 100000000, "unit": "bps_l2"},
          "duration_sec": 1
        }
      ]
    },
    {
      "agent": "127.0.0.1:7879",
      "port": "2",
      "transmit_mode": "interleaved",
      "streams": [
        {
          "stream": {
            "stream_id": {"id": 1},
            "core": {"is_enabled": true, "frame_len": 512},
            "control": {"mode": "e_sm_continuous", "packets_per_sec": 1000}
          }
        }
      ]
    }
  ]
}
```
