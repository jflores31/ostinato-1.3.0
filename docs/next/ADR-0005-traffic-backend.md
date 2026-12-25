# ADR-0005: Traffic backend contract and engine capability manifest

Status: Phase 3 (OST-402), base commit `125ed99`, 2026-12-22.

- **State:** Accepted. OST-402 implements the contract, the manifest and its RPC; OST-403 the pcap backend.
- **Date:** 2026-12-22.
- **Decided by:** the project owner, on the orchestrator's proposal (OST-402). The owner's answer, for this ADR and the brief of OST-402: "Aprobar los dos".
- **Requirements:** ENG-001 (capability manifest) and ENG-010 (engine lifecycle) of the Master Plan v1.8, with its sections 13.1, 13.2, 31.1 and 31.2.

Evidence tags: **[observed]** checked in this repository; **[documented]** from the protobuf documentation; **[not verified]**.

## Context

drone has one traffic engine, libpcap/Npcap, and it is not separated from the port: `MyService` builds the packet list and starts the port directly. **[observed]** `server/myservice.cpp:454-464`. Phase 3 adds generation features (OST-404b, OST-405) and two external engines, TRex and MoonGen (OST-407). Today a client cannot ask a drone what it can do, and a drone that does not know something does not say so:

- **An unknown field or enum value is dropped.** proto2 keeps both as unknown fields, so a new length mode reads as the default: fixed, 64 bytes. **[documented]**
- **An unknown protocol is skipped.** drone writes a warning in its own log and sends the frame without that header; the client gets a success. **[observed]** `common/streambase.cpp:114-118`.
- **The client's own check does not know the drone.** `StreamBase::preflightCheck()` looks only at the stream. **[observed]** `common/streambase.cpp:745`.

The Master Plan forbids this: a function that an engine does not support gives an error that names it, and is never approximated in silence (13.2, 31.1).

## Decision

1. **The contract lives in drone; the client gets the manifest and the validation.**
   - `TrafficBackend` and `JobLifecycle` are in `server/trafficbackend.h`.
   - `EngineCapabilities` and `validateStreams()` are in `common/enginecapabilities.*`: drone writes the manifest, and the GUI and the CLI read it with the same code.
2. **A backend belongs to one port, and the streams stay in the port.**
   - A backend gets its `AbstractPort *` when it is created. `validate()`, `prepare()`, `start()`, `stop()` and `snapshot()` take no scenario.
   - Why: the port already holds the streams that `modifyStream` applied, and its transmit mode, which `StreamConfigList` does not carry **[observed]** `common/protocol.proto:215-238`. Passing a `StreamConfigList` would copy every stream at each start, and an imported capture has one per packet.
   - The external engines of OST-407 work the same way, with an `EnginePort`.
3. **The manifest is a JSON document with the shape of 31.1**, plus what a client needs to validate a stream:

   ```json
   {
     "engine_id": "pcap",
     "engine_version": "1.3.0",
     "platforms": ["windows-x86_64"],
     "features": {"tx": true, "rx": true, "stateless_streams": true, "stateful_tcp": false,
                  "programmable": true, "hardware_timestamps": "none", "repeat": true, "seed": true},
     "rate_units": ["pps", "bursts_per_sec"],
     "transmit_modes": ["sequential", "interleaved"],
     "length_modes": ["fixed", "increment", "decrement", "random", "imix", "list"],
     "field_modifiers": ["increment", "decrement", "random", "list"],
     "signatures": ["guid", "ttag", "sequence"],
     "protocols": [100, 101, 102],
     "limits": {"min_frame_bytes": 5, "max_frame_bytes": 16388, "max_ports": null},
     "timestamp": {"source": "software", "resolution_ns": 1000, "accuracy_known": false}
   }
   ```

   (`protocols` is cut here.)
   - **Limits are numbers.** A limit that is not known is `null`, never a text and never a guess.
   - **Frame lengths include the FCS**, as `frame_len` does. The pcap port builds up to 16384 bytes without the FCS, so it sends 16388 whole **[observed]** `common/streambase.cpp:626-634`, `client/framecutwarning.h`. The minimum is 5, one byte plus the FCS: a shorter frame is not sent. It is **not** 64: drone sends shorter frames today, and the streams of an imported capture have them.
   - **`rate_units` are the units the engine takes in a stream.** Bits per second and line percentage are converted to pps by the scenario (OST-404a) before they reach drone.
   - **`protocols` are the numbers of `Protocol.k`** that drone builds. ENG-001 asks for the protocol support, and it is what catches the skipped protocol above.
   - **New features** (OST-404b, OST-405) are new members of `features` that are `true`. OST-404b added `seed` (a random seed) and `repeat` (a modifier value kept for several frames), and `list` to `length_modes` and to `field_modifiers`; the manifest of a 1.3.0 drone has none of them. OST-405 added `sequence` to `signatures`, which a stream with `sequence_numbers` needs. OST-500c added `exact_interleaved_rates`, a setting of the port: no client sends it to a port without it. A stream with something its engine lacks is not sent (`refusedStreams()`): the GUI, the CLI and drone check it.
   - **Speed and MTU are not in it.** `Port.speed` and `Port.mtu` already travel in `getPortConfig` and change with the link; a copy could contradict them.
   - **No version number of its own.** A reader ignores the keys it does not know. A change that breaks readers takes a new bit of `rpc_features`.
4. **Transport: a new method, `getCapabilities`, announced in `rpc_features`.**
   - **Wire:** `rpc getCapabilities(PortIdList) returns (PortCapabilitiesList);` at the end of `OstService` (index 28), with `PortCapabilities { required PortId port_id = 1; optional string manifest_json = 2; }` and `PortCapabilitiesList { repeated PortCapabilities port_capabilities = 1; }`. Field 2 of the list is `optional string agent_json = 2;` (OST-408): what the agent is, one JSON object, only in the answer to an empty list of ports.
   - **Bit 1 is `kRpcFeatureCapabilities`.** The client offers it in `checkVersion`, and drone grants it. It does not depend on bit 0, the v2 frame.
   - **The client calls the method only if drone granted the bit.** drone does not check that: the method only reads, and a client that did not negotiate gets the same answer.
   - **`PortGroup` reads the granted bits in the reply of `checkVersion`**, which it already receives, and keeps only those it offered. `PbRpcChannel` does not change.
   - **When:** right after `getPortConfig`. Until the reply comes, a port has the manifest of decision 5.
5. **A drone that does not grant the bit has the manifest of 1.3.0**, `legacyCapabilities()`: what is in the example, with the protocols of 1.3.0 and an empty `platforms`, because such a drone does not say where it runs. A granted manifest that is missing or cannot be read gives the same one, with a warning in the log.
6. **Validation.** `validateStreams(manifest, streams)` returns issues with `code`, `field` (for example `stream[3].core.len_mode`), `reason` and `recommendation`.
   - **`unsupported_feature`:** the manifest does not list the length mode, the modifier, the signature, the protocol or the feature. The client stops before it sends anything. Disabled streams are checked too, because drone would store them without the part it does not know.
   - **`out_of_range`:** a frame length outside the limits, on enabled streams. On a pcap port it stays a warning, as today: the GUI and the CLI already say that drone cuts those frames (`frameCutWarning()`).
   - **On an external engine, `prepare()` refuses both.**
   - **drone does not refuse anything new on a pcap port.** A 1.3.0 client gets the answers of today.
   - **At most 100 issues** (`kMaxValidationIssues`): a capture gives one stream per packet.
7. **Life cycle (31.2).** `Draft → Validating → Preparing → Running → Stopping → Completed | Failed | Cancelled`.

   | From | To |
   |---|---|
   | `Draft` | `Validating`, `Cancelled` |
   | `Validating` | `Preparing`, `Failed`, `Cancelled` |
   | `Preparing` | `Running`, `Failed`, `Cancelled` |
   | `Running` | `Stopping`, `Completed`, `Failed`, `Cancelled` |
   | `Stopping` | `Completed`, `Failed`, `Cancelled` |

   - `Completed`, `Failed` and `Cancelled` are final. A new job starts with a new `JobLifecycle`. `moveTo()` returns false and changes nothing on any other transition, the one to the same state included.
   - **`stop()` is idempotent**, and that is the work of the backend: with no job running it returns `ok`. `stop()` ends in `Completed`, with its counters; `Cancelled` is a job that is killed without them.
   - **A failure in `prepare()` cleans up and ends in `Failed`**, with its cause. `cleanup()` is idempotent, and the destructor calls it.
   - **Something done with a notice is not a failure** (OST-403): `BackendResult` has a `warning` for it, such as a MAC address that did not resolve, with which the port transmits as in 1.3.0.
8. **Threads.** A backend is used under the lock of its port (`MyService::portLock`), as the port is. `prepare()`, `start()`, `stop()` and `cleanup()` need the write lock. `state()` and `snapshot()` are `const` and run under the read lock, where two connections can be at once, so they change nothing: a job whose port no longer transmits is **reported** as `Completed`, and the next call with the write lock records it.
   - **An engine that starts, stops or fails on its own time** (OST-407a) has three more members, which a pcap port leaves as they are: `isStarting()` (false), `requestStop()` (does nothing) and `failure()` (empty). `start()` returns at once. When every port of the call is launched, `startTransmit` waits up to 10 s in all, **without holding a lock**, until none is starting. Stop calls `requestStop()` on every port and then `stop()` on each one, so their waits overlap. `failure()` reaches the client in `PortStats.tx_error` until the next start.
9. **Statistics carry their origin.** `BackendStats` has `source` (`software`, `hardware` or `engine`) and `timestampSource`. The pcap port gives `software` for both. On Linux and BSD its `txPkts` is the counter of the interface, which includes the traffic of other programs (OST-403); the attempts and the failures are always the engine's.
10. **Not in this phase:**
    - **Port leases** (`RESERVING`) and the REST API: AUT-005, Phase 4.
    - **Pause.** ENG-010 names it. The pcap transmitter can only stop and start again from the first packet, and calling that a pause would be the silent approximation that the plan forbids. The contract has no `pause()` until an engine has one.
    - **Persistent job state.** A pcap transmission ends with drone and leaves nothing behind. So does an external engine (OST-407a): its process stops the traffic when drone, and with it its standard input, is gone.

## Changes to the approved plan

The plan of the phase left its proposal open to this ADR. These points differ from it:

| Plan | This ADR | Why |
|---|---|---|
| `prepare(const StreamConfigList &)` and `validate(const StreamConfigList &)` in the contract | no argument; the backend has its port | decision 2 |
| `EnginePort(int, const QString &, std::unique_ptr<TrafficBackend>)` (OST-407a) | the backend gets its `EnginePort`, as `PcapBackend` does; the function that reads the settings creates both | decision 2 |
| code `invalid_reference` and test `validateFlagsBadGotoId` | removed | `goto_id` has no target in the `.proto`: drone goes back to the first stream **[observed]** `server/abstractport.cpp:472-489`. There is no reference to check |
| `pcapCapabilities(const OstProto::Port &)`, with speed and MTU | `pcapCapabilities()` | decision 3; the struct of the plan had no field for them |
| `maxFrameBytes` = `kMaxPktSize` (16384) | 16388 | the unit includes the FCS |
| `state()` and `snapshot()` move the job to `Completed` (OST-403) | they only report it | decision 8: two readers would write at once |
| test `stopFromRunningOrStoppingIsIdempotent` in OST-402 | in OST-403, as `stopIsIdempotentAndCountersFinal` | `stop()` belongs to the backend |
| no `protocols` nor `programmable` | added | ENG-001 asks for both |

## Alternatives considered

| Alternative | Why not |
|---|---|
| The manifest in typed proto fields | Each engine and each later feature would need new messages and enums, and an enum value that an old client does not know is lost, which is the problem to solve. The JSON is the one of 31.1, which the REST API and the reports will use as it is. |
| The manifest in `Port.notes` | It is a text for people, and a 1.3.0 client would receive the JSON in it. |
| No new RPC: the client deduces it from the version of drone | `checkVersion` does not return the version of drone, and the engines of a drone depend on its machine and its settings. |
| Calling `getCapabilities` and taking the error of an old drone as "no" | It works, since an unknown method gives an error without closing the connection **[observed]** `rpc/rpcconn.cpp:578-584`. But a 1.3.0 drone would get a request that it never got, and a real failure would look like an old drone. |
| A contract without drone, in the client | The engines run where drone is. The client would need each adapter. |
| Validating in drone only | The client would learn it after sending the streams, and an old drone does not validate. |

## Consequences

### Positive

- **A new generation feature has a way to be refused** by a drone that does not have it, with its name and what to do.
- **External engines reuse the stream RPC**: a TRex port is one more port with another manifest.
- **The manifest of 1.3.0 is written down** and tested.

### Negative

- **One more call per connection**, with the same document for every pcap port of a drone.
- **JSON has no compile-time types.** `fromJson()` checks them, and its tests must cover each one.
- **A lifecycle that only the tests use until OST-403.**
- **`PortGroup` has no automatic test**, before or after this: what it does with the reply is in `portCapabilities()`, which has one, and the call itself is checked with the GUI on the loopback in OST-403.

### Security

The manifest comes from the network, so the client treats it as untrusted:

- a manifest over 64 KiB (`kMaxManifestBytes`) is not parsed;
- a missing key or a wrong type rejects the whole document, and decision 5 applies;
- the client looks for its own ports in the reply (`portCapabilities()`), and never uses an id of the reply as an index;
- the texts of an issue are ours: no string of the manifest reaches a rich text label.

drone answers each port once, however often the request repeats its id: a manifest is some 700 bytes and an id is 4.

The manifest holds no path, no user name and no address.

### Compatibility

| Client | drone | Result |
|---|---|---|
| 1.3.0 GUI or python-ostinato | this drone | the frames of today, byte for byte: the field `rpc_features` is only answered when it was offered |
| this GUI or CLI | 1.3.0 drone | no `rpc_features` in the reply: no call, `legacyCapabilities()` |
| this GUI or CLI | drone of Phase S3 | grants bit 0 only: the same |
| this GUI or CLI | this drone | the manifest of each port |

Sessions and streams files do not change. The fixtures of `tests/compat/` are not regenerated: the new method adds two files, `rpc/getCapabilities.req` and `.resp`.

## Tests that OST-402 and OST-403 must bring

**OST-402** (`tst_enginecapabilities`, `tst_rpctoken`, `tst_pbrpcchannel`, `tst_myservice`, `tst_compatfixtures`, `tst_cli`):

- **Manifest:** a round trip through JSON; a missing key and a wrong type, for each key; unknown keys ignored; a `null` limit; a document over the size limit; the manifest of 1.3.0.
- **Validation:** an unknown length mode, modifier and protocol; a frame above the maximum and one below the minimum; a 46 byte frame is valid; "go to first" is valid; a disabled stream; the limit of issues.
- **Life cycle:** every legal transition, and every other one refused with no change.
- **RPC:** the bit is granted only when it is offered; a client without `rpc_features` gets the reply of 1.3.0; bit 1 alone keeps the v1 frame; `getCapabilities` skips an invalid port id.
- **Reply:** a port that is not in it, or whose manifest cannot be read, gets the manifest of 1.3.0 and a warning.
- **CLI:** `ports` prints the manifest of a drone that grants the bit, and the one of 1.3.0 for a drone that does not. A manifest that cannot be read gives a warning.

**OST-403** (`tst_pcapbackend`):

- prepare, start and stop end in `Completed`; stopping twice is `ok`; the counters are final;
- `prepare()` over the memory limit ends in `Failed`, with the cause;
- destroying a backend that is running stops it;
- `state()` from two threads under the read lock, with no data race.

## Links

- ADR-0004 ([ADR-0004-rpc-v2.md](ADR-0004-rpc-v2.md)): `rpc_features`, decision 2.
- [ARCHITECTURE.md](ARCHITECTURE.md): the ports and the TX.
- Plan of the phase: `docs/superpowers/plans/2026-12-18-ostinato-next-fase3-motores-generacion-cli.md` (OST-402, OST-403, OST-407a).
