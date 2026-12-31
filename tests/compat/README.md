# Compatibility fixtures of 1.3.0

Binary files that pin the formats a user's data and the RPC depend on (finding F-17). `tests/tst_compatfixtures.cpp` reads them, builds the same messages in memory and checks both that they are equal and that saving them gives back the same bytes. The protobuf upgrade (OST-304) and the RPC v2 (OST-303a) must pass it **without regenerating anything**: if a fixture has to change, the format changed.

| File | What it is |
|---|---|
| `session.ossn` | a session: 2 port groups x 2 ports, 2 streams and 1 device group each |
| `streams.ostm` | a streams file: one stream per value of `OstProto::Protocol::k` |
| `rpc/<method>.req`, `rpc/<method>.resp` | the frame of the request and of the response of each of the 32 methods of `OstService` (name of the method in `protocol.proto`) |
| `rpc/notify.frame` | a `Notification` (`portConfigChanged`) |
| `rpc/error.frame` | an error frame, with the text `compat error` |

An RPC frame is the 8 byte header (message type u16, method index or notification type u16, body length u32, big endian: `rpc/pbrpccommon.h`) and the body, a serialized message of the type of the method (the error text is plain UTF-8). Every message is filled by `fillMessage()` (`tests/compatfixtures.h`): every field, extensions included, with values that depend only on the number of the field and the depth, so nothing here comes from a real capture, host or user.

## Fields after the fixtures

The fixtures are the frames of 1.3.0. A field added to a message after them (all `optional`) is not in the files, so `fillMessage()` (`tests/compatfixtures.h`) leaves it unset at any depth, and `compatFieldsAfterFixtures()` there lists them by full name; `fieldsAfterFixturesAreOptional` checks that each one exists and is not required. Today: `OstProto.VersionInfo.rpc_features` and `OstProto.VersionCompatibility.rpc_features` (field 4 of both: RPC v2, OST-303a), and `OstProto.PortStats.tx_attempts` and `tx_failures` (fields 27 and 28, OST-403); the list in the code is the complete one. Add a field to that list when a `.proto` grows one in a message of a fixture; do not regenerate the files. The frames here are the v1 frames, which every peer of 1.3.0 speaks; the v2 frame (12 bytes, with a call id) is tested in `tst_pbrpcchannel` and `tst_rpcserver`.

## Where they come from

- Written by the code of the base, with protobuf 3.21.12 (`OST_COMPAT_WRITE_FIXTURES=1`, below), on Windows. A Linux build writes the same bytes.
- `rpc/getCapabilities.req` and `.resp` came later, with the method (OST-402, protobuf 36.2), and so did those of `acquireLease` and `releaseLease` (OST-505) and of `startAstf` (OST-504b); the other files did not change.
- The schema is the one of 1.3.0 (`0b45670`) plus two `optional` fields: `VersionInfo.auth_token` and `VersionCompatibility.auth_failed` (OST-018).
- The files carry the format version 0.2.4, the generator `Ostinato` 1.3.0 `custom@` (set by the test) and the CRC32C of the native file format. No dates, no host data.

## Regenerating them

Only with an approved change of the schema or of the formats, never to make a test pass. From a build tree:

```
OST_COMPAT_WRITE_FIXTURES=1 tst_compatfixtures
```

writes them in `tests/compat`. `OST_COMPAT_WRITE_DIR=<folder>` writes them there instead (a Linux build writes into a scratch folder and `sha256sum` compares it with these files). Then run the test again without the variable, and put the reason in the commit.
