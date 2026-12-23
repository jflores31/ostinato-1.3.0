# Scenario documents

A scenario is a JSON document that says what each port of each drone transmits, with the rate in the unit you choose and the duration in seconds. `ostinato-cli` reads it (`common/scenario.{h,cpp}`).

```powershell
ostinato-cli validate <scenario.json> [--online [--allow-agent host[:port]]... [connection]]
ostinato-cli run --scenario <scenario.json> [--replace-streams] [--timeout seconds] [--report file.json] [--allow-agent host[:port]]... [connection]
# connection: [--token-file file] [--tls --pin <SHA-256 fingerprint>]
```

## Document

| Key | Where | | What it holds |
|---|---|---|---|
| `format` | root | required | `"ostinato-scenario"` |
| `version` | root | required | `1` |
| `ports` | root | required | 1 to 64 ports |
| `agent` | port | required | `host[:port]` of the drone, as `--drone` (port 7878 by default) |
| `port` | port | required | a text: the id if it is a number, otherwise the exact name |
| `transmit_mode` | port | optional | `sequential` (default) or `interleaved` |
| `streams` | port | required | 1 to 100000 entries |
| `stream` | entry | required | the protobuf JSON of `OstProto::Stream`, with the field names of `common/protocol.proto`; `stream_id` is required |
| `rate` | entry | optional | `{"value": number, "unit": unit}`; it replaces the rate of the stream |
| `duration_sec` | entry | optional | seconds to send the stream for |

- Protocols are written as protobuf does: `{"protocol_id": {"id": 100}, "[OstProto.mac]": {...}}`. Protobuf writes 64 bit integers as texts; an integer of 2^63 or more must be a text.
- **`core.is_enabled` is false when missing** and a disabled stream is not sent: a port without any enabled stream is refused.
- The streams of a port are sent in the order of the document: `run` numbers `stream_id` and `ordinal` again on the port. `stream_id` must still be unique within the port.
- A key the format does not have is an error, so that a document of a newer version is not run by halves. Of a key written twice in one object, the last one counts.
- The token and the certificates never go in the document.
- `localhost:7878` and `127.0.0.1:7878` are two agents, even if they are one drone: write each drone one way, or a port given under both is set up twice.
- Size: 16 MiB at most.

## Rate units

L is the average frame length in bytes, FCS included: `frame_len`; `(frame_len_min + frame_len_max) / 2` when the length varies, or `frame_len_min` if it is over the maximum; `(7*64 + 4*594 + 1518) / 12` with IMIX.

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

## validate and run

- `validate` without `--online` opens no connection. It cannot check what depends on a drone (the speed, the capabilities of the port). Its result has `agents`, the drones the document names, and `ports` and `streams`, the number of each.
- `validate --online` connects to each agent, finds each port and checks its speed and capabilities. Nothing is changed.
- `run --scenario` checks every port of every agent before it changes any: the port exists, is not transmitting, has no streams (or `--replace-streams`), and its speed and capabilities fit. Then it sets each port up and, when all are built, starts them in the order of the document. **The starts are not simultaneous:** they are one RPC call apart.
- `--timeout` (300 s by default) is one for the whole run. When it passes, the ports still sending are stopped.
- If something fails with ports already started, also the loss of an agent, the others are stopped. Ctrl+C ends the CLI, not the transmissions.
- The streams stay on the ports when the run ends, and so does a transmit mode that the run changed.
- `--token-file`, `--tls` and `--pin` are used for every agent: a scenario cannot yet span drones with different tokens or certificates.
- **The token does not go where only the document says.** With a token (`--token-file` or `OSTINATO_DRONE_TOKEN`), each agent must be on this machine (`localhost`, `127.0.0.0/8`, `::1`), be named with `--allow-agent` (one per agent, port 7878 by default), or prove the certificate of `--tls --pin`. Otherwise the CLI connects to none and ends with exit code 2, `error.code` `agent_not_allowed` and the agents in `error.agents`. `validate` without `--online` lists the agents of a document without connecting. Without `--tls` the token travels in clear text to the agents you allow.
- The result has `ports`, one object per port of the document with `agent`, `port`, `transmit_mode`, `streams`, `tx_pkts`, `tx_bytes`, `tx_attempts`, `tx_failures`, `tx_seconds` and `stream_stats`. An error about one port names it in `error.agent` and `error.port`.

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
| `out_of_range` | `line_percent` without speed, a count out of range, a frame length the engine of the port cannot send |
| `unsupported_feature` | a duration on an interleaved port, or something the engine of the port does not support |

## Example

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
