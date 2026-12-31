# Safety of a shared drone

For whoever runs a drone that several people or programs use. What each part protects from, and what it does not, is in [SECURITY_MODEL.md](SECURITY_MODEL.md); the reasons are in [ADR-0006](ADR-0006-controller.md).

## Port leases

A client can **lease** one or more ports for a while. Until the lease ends, drone takes changes to those ports only from its owner. Nothing has to be configured, and a port that nobody leased works as in 1.3.0.

| Of a leased port | The owner | Any other client |
|---|---|---|
| Read the configuration, the streams, the statistics, a capture | yes | yes |
| Start and stop a capture | yes | yes |
| **Stop** what it sends | yes | yes: an emergency stop asks nobody |
| Start to send; change the port, its streams or its devices; build; clear statistics; resolve or clear neighbors | yes | no: `Port 1: leased by "<owner>"`, `error_code` `port_leased` |

- **All the ports of a request or none.** A port that is sending without a lease cannot be leased (`port_busy`); one with a capture in course can.
- **Term:** from 5 s to 5 min, 30 s if the client does not say. Every call of the owner starts it again, and a call in progress keeps it, however long it takes.
- **When the owner goes silent** (it was closed, it crashed, the network went down), drone stops what the ports of the lease send, and a capture only if the owner started it. It looks once a second, so that is one term and up to a second later, plus what the engine takes to stop.
- **A client that lost its lease** gets `lease_expired` in its next change to those ports, until it gets another one; asking and being refused is not enough. It does not become a client without a lease: a start that arrives late would send with nobody watching.
- **A reconnection does not lose it:** the lease belongs to who has its id, 16 random bytes that drone gives only to the owner and that no log shows. The other clients see the name the owner gave and the time left.
- **Breaking the lease of another client** is possible on purpose (`releaseLease` with `take_away`), for a client that was forgotten and renews for ever. It breaks the whole lease, not only one port, and stops what its ports send.

drone writes a line to its standard error for each lease that expires or is taken away:

```
Lease of "ana" on port 1, 2 expired: stopped port 1
Lease of "ana" on port 1, 2 taken away by 127.0.0.1:50122
```

### In ostinato-cli and in the GUI

- **`ostinato-cli run`** leases the ports that send while the run lasts, and gives the lease back at the end. If it stops being there (Ctrl+C, a closed terminal), drone stops the ports in about 30 s. If a port is still sending when the run gives up on it, the CLI does not give the lease back, so that drone stops it at the end of the term.
- **The GUI leases nothing.** It shows who holds a port in the tooltip of the port list and of the port statistics.
- **Apply on a port that another client holds** changes nothing there: the changes stay pending, the log says so, and Apply works once the port is free.
- **Opening a session on such a port** does not load it: the GUI shows what drone has there, and only the log says why. Do not save over the session file then: it would lose the streams of that port. Open it again once the port is free.
- **File → Break Lease...**, also in the menu of the port list, takes the lease away after asking. It is enabled only for a port that is leased.

What a lease does **not** do:

- It puts clients that cooperate in order. It does not protect from a hostile client that drone accepts: that one can break any lease. Use the token and TLS to choose who gets in ([SECURITY_MODEL.md](SECURITY_MODEL.md)).
- The name of the owner is what the client says. drone does not check it.
- While drone stops an external engine (TRex, MoonGen), which can take more than 5 s, it does not accept new connections or look at other leases. The connections it already has go on.
- Leases are in memory: a drone that restarts has none, and it is not sending anything either.

`RpcServer/StopTransmitOnLastDisconnect` in `drone.ini` is another thing and goes on as before: it stops every port when the last client leaves, leased or not.

## Limits of what drone sends

Whoever runs drone can set, in `drone.ini`, how fast, how long and where to it sends. Without these keys there is no limit. No client can change them or see them: it gets an error that names the key.

```ini
[Safety]
MaxRate=100
MaxPacketRate=50000
MaxDuration=600
AllowedTargets=10.0.0.0/8, 2001:db8::/32
AllowNonIp=false
```

| Key | What it limits | Not set, or 0 |
|---|---|---|
| `Safety/MaxRate` | Mbit/s that a port sends, counted on the line: with FCS, preamble and gap between frames | no limit |
| `Safety/MaxPacketRate` | packets/s that a port sends | no limit |
| `Safety/MaxDuration` | seconds, a whole number, that a port sends without a new start | no limit |
| `Safety/AllowedTargets` | destinations: addresses and subnets, IPv4 and IPv6, separated by commas | any destination (it cannot be empty: take the key out) |
| `Safety/AllowNonIp` | with a list of destinations, whether frames that are not IP or ARP go out | no |

- **drone never lowers a rate by itself.** What goes over a limit does not start, and the error says which stream it is, how much it would send and which key stops it.
- The error comes when the stream is applied, and again at each start. For an external engine (TRex, MoonGen) it comes only at the start.
- **A setting that drone does not understand stops its start:** a value that is wrong, a key of `Safety/` that does not exist (also one with another case, as `[safety]`), or a `drone.ini` that cannot be read or has a line without `=`. Going on without the limit would be worse, and the same goes for the token.

### The rate

- It is the one of the frames that drone is going to send, after it builds them, and not the one that was asked for. In sequential mode, that of each stream; in interleaved mode, that of the whole port. The interleaved schedule can send more than the streams ask for: the error says so, and `exact_interleaved_rates` of the port corrects it.
- The gaps between packets are whole microseconds, so a high rate comes out faster than asked: bursts of 1 packet at 150 000 a second go at 166 667. The limit counts what comes out.
- There is 1 % of margin, for a stream that asks for just the limit.
- A stream at top speed does not start with a limit of rate, whatever the interface can do.
- **It is an average, and what goes out together has a limit too:** what the limit lets out in one second, or one frame if that is more. drone adds up the frames that go close together, whichever stream they are of, and takes off what the limit lets out in the time between them. So a long burst does not start, nor many streams of an interleaved port that send at the same moment, nor lengths that go up or down in order and are the longest ones for a while. The error says `would send too much together`: make the bursts smaller and more frequent.
- The frames of a burst that fits still go out at top speed, and after a pause of the system drone catches up. Of an external engine (TRex, MoonGen) drone looks at each burst alone and, in interleaved mode, at one frame of each stream.
- The count starts at 0 with each transmission: who stops and starts again and again can let out up to one second of the limit each time.

### The destinations

- drone reads each frame just before it puts it in the list to send, with its variable fields and its scripts already applied.
- **What it looks at** is the destination of the outer IPv4 or IPv6 header, after 0 to 4 VLAN tags, and in ARP the address that is asked for. Multicast and broadcast have to be in the list too.
- A frame that is cut, or that says one thing and holds another, does not go out, not even with `AllowNonIp`. Nor does a very short one that ends like a signature of Ostinato over its own IP or ARP header: drone writes there as it sends, and the address could change.
- **What it does not look at:** what is inside a tunnel (VXLAN, GRE), an IPv6 routing header, and the MAC address. The list says to which address, not to which machine.
- With `AllowNonIp=true`, MPLS, PPPoE and a VLAN tag inside LLC/SNAP go out without being read, and they can carry IP.
- A port that is not Ethernet (a tunnel interface) and an external engine (TRex, MoonGen) do not start with a list of destinations: drone cannot read their frames.
- **The TCP connections of TRex** (`startAstf`) do not start with a list of destinations nor with a limit of rate: drone does not know what TCP will send. Those that ask for longer than `Safety/MaxDuration` do not start either.

### The duration

- drone looks once a second, so a port stops up to a second late, plus what its engine takes: on Windows, up to another second for what Npcap has already been given. What other clients ask of the port meanwhile does not delay it. The time an external engine takes to start does not count.
- **Resolve Neighbors** on a port that has reached its limit is left half done, and the answer says so. The port has been asked to stop by then, and stops as soon as its engine does.
- `getStats` says why (`stopped after 600 s, the limit of Safety/MaxDuration`), and `ostinato-cli run` ends with the error `transmit_stopped`.
- A client can start again: it limits what was forgotten, not the total. With a lease, only its owner can.

What the limits do **not** cover: what emulated devices send by themselves (answers to ARP, NDP and ping, and the questions for neighbors and gateways).

## The audit log

drone can write down who sent what, from where and to where, and how it ended. It is off until `drone.ini` names a folder:

```ini
[Audit]
Folder=D:/ostinato-audit
```

- The folder is made if it does not exist. A relative one is next to `drone.ini`. Write it with `/`, also on Windows: in this file `\` starts an escape.
- **With the log on, nothing is sent that is not in it.** If drone cannot write the entry of a start, that port does not start: `Port 1: the audit log cannot be written (<reason>): nothing is sent`. Stopping never depends on the log.
- drone does not start if the folder cannot be used, if it is empty or not a folder, or with a key of `Audit/` that it does not know.
- **One folder, one drone.** The second one does not start. The lock of a drone that died is taken over by itself; if drone still says that another one uses the folder and none does (it can happen after a power cut, or in a container that restarts), delete `audit.lock`.

### What is in it

One line of JSON for each entry, in `audit-000001.jsonl`, `audit-000002.jsonl` and so on, 16 MiB each. drone deletes none of them.

| `event` | When | Fields |
|---|---|---|
| `opened`, `closed` | drone starts, and ends in an orderly way | `version` |
| `start` | just before a port sends | `port`, `port_name`, `engine`, `client` (address and port), `owner` of the lease if there is one, `mode`, `streams`, `streams_sha256`, and the destinations |
| `stop` | that transmit is over | `port`, `result`, `client` if somebody stopped it, `error` if it failed |
| `refused` | a start that drone did not take, or streams that a limit of `Safety/` refused when a client applied them, before any start | `port`, `client`, `reason` |
| `lease`, `lease_released`, `lease_expired`, `lease_taken` | port leases | `ports`, `owner`, `client` (not in `lease_expired`); `ttl_ms` in `lease` |
| `auth_failed` | a client with a wrong token, or without the one it needs | `client`; `wait_s` if it was refused because it had to wait |
| `capture_start`, `capture_read` | a client starts a capture, or downloads one | `port`, `client`; `owner` if another client holds the lease |

- **`result`** of a `stop`: `completed` (it ended by itself), `stopped` (a client), `failed`, `limit` (`Safety/MaxDuration`), `lease_expired`, `lease_taken`, `last_client` (`StopTransmitOnLastDisconnect`) or `drone_exit`. What ends by itself is written up to a second later.
- **The destinations** of a `start` are those of the frames that go out, read as `Safety/AllowedTargets` reads them: `first_target`, `targets` (how many different ones), `more_targets` (there were more than 10 000), `non_ip` (different frames that are not IP or ARP) and `unreadable` (different frames whose destination drone cannot tell). They are `null` for an external engine (TRex, MoonGen) and for a port that is not Ethernet.
- **The `start` of TCP connections with TRex** has `engine` `trex-astf`, `ports` (all those of the server, which the connections take) and `astf` with the seven fields that the client asked for; what tells of streams and destinations is `null`. It is one entry, and so is its `stop`, with the port that was asked to start, whichever port was asked to stop.
- **`streams_sha256`** is the same for the same streams on the same port with the same version of drone. It says that two transmits sent the same, not what they sent.
- **`skipped`**: of the events that a client can repeat without sending (all but `opened`, `closed`, `start` and `stop`), 60 a minute of each are written for each address, and the rest are counted in one entry, whose `client` is that address without its port (of an IPv6 one, the first half). The captures of a port that another client has leased have a count for each port, so that a client cannot hide one behind its own, unless 32 ports or more are leased: past 32 counts of an event, the rest share one more. So do all the `auth_failed` and all the `lease_expired`, and a `skipped` of that shared count has no `client`. The `stop` of a transmit that a lease cuts is always written. In all, some 2000 entries a minute of each event at most.
- **`lost`**: how many entries before this one could not be written. **`cut_bytes`**: half a line that drone found at the end when it started, and removed.
- **What is not in it:** tokens, the id of a lease, the content of a frame or of a capture, each renewal of a lease, the reads, the changes that are not a start (except streams that a limit refuses, as above), a capture that is stopped, and what emulated devices send by themselves.

A `start` without its `stop`, followed by `opened`, means that drone did not end in an orderly way: it crashed, the power went off, or somebody killed it. On Windows this is always so with the drone that the GUI starts, because the GUI kills it when it closes.

### Checking it

```
ostinato-cli audit verify D:/ostinato-audit
ostinato-cli audit verify D:/ostinato-audit --contains <last_hash>
```

Each line has its number (`seq`) and the SHA-256 of the line before it (`prev`). `audit verify` says whether a line was changed, taken out, repeated or moved, and in which file and line. It connects to no drone and works while drone runs. All the files are needed, from the first one.

**It finds damage and loose edits. Who can write in the folder can make the whole chain again, or cut its end, and a key would not fix that: the same user would have to be able to read it.** What helps is to keep the `last_hash` that `audit verify` prints somewhere else: `--contains` tells later whether that entry is still there.

### Living with it

- **Disk space.** With less than 500 MB free on that disk drone does not start any transmit, so that the log does not fill it; the entries of a stop are still written. A client that starts and stops without end uses space: every transmit has to be in the log.
- **Do not touch the files while drone runs.** If the last file was moved, deleted or edited, or another program holds it for more than a moment (Excel does, and some backups), nothing is sent until it is as drone left it, or drone starts again. Copy the file and open the copy.
- **A power cut** can take the last entries with it: drone gives each one to the system at once, but does not force it to the disk. A crash of drone loses none.
- **Who can read it.** On Linux, only the user of drone (the folder 0700 and the files 0600, if drone makes them). On Windows they take the permissions of the folder they are in: choose one that not everybody can read.
- It holds addresses, and the names that the owners of leases gave. Whoever runs drone decides how long to keep them.

## Who gets in

The token (`RpcServer/Token`) and TLS are in the [README](../../README.md). This is what drone does around them. There is nothing to set, except to change the token.

### Wrong tokens

After a wrong token, the address it came from waits: 1 s, then 2, 4, 8... up to 60 s, one step more with each wrong token. Until then drone refuses every token from that address, **the right one too**: if the right one got in, waiting would not slow anybody down. A right token after the wait, or 10 minutes without a wrong one, starts the count again.

- A client that sends no token at all gets the usual refusal and does not make anybody wait: the GUI connects like that the first time.
- The connections that are open already go on.
- The GUI says how long it has to wait and connects again by itself with the same token. Disconnect Port Group stops that. `ostinato-cli` ends with `auth_failed`, exit code 3, and the text says how long.
- **Whoever shares your address can keep you out:** another computer behind the same router, another user of the same computer, or, over IPv6, anybody in the same /64 network, which drone takes as one address. If one of them tries tokens without end, your client does not get in meanwhile.
- **It does not replace a long token.** Who has many addresses tries more. A random one of 32 characters or more, as the README makes it, cannot be guessed.
- Without a token there is nothing to guess, and nobody waits.

### Changing the token

1. In `drone.ini`, move the old token to `PreviousToken` and put the new one in `Token`, both under `[RpcServer]`. Start drone again.
2. Change the token in each client, without hurry: drone takes either.
3. Take `PreviousToken` out and start drone again. Until then the old token still opens it, and drone says so each time it starts.

If the old token leaked, skip `PreviousToken`. drone does not start with a `PreviousToken` and no `Token`, or with the same one in both.

### Connections

- **64 at a time, and 32 from one address.** One more takes the place of the oldest one that has not passed the version check: of its own address if that one is at its 32, of any if drone is at its 64. A client that has passed it never loses its place. If they all have, the new one is closed with no answer. drone says either on its console, once a minute at most. The client that is closed only sees that the connection closed: with TLS, the GUI may ask whether TLS is on in `drone.ini`, which is not the cause then. The GUI uses one for each port group and `ostinato-cli` one for each drone.
- **10 s to say who it is.** A connection that has not passed the version check, with its token if there is one, is closed 10 s after it came in, with TLS or without it. The GUI and `ostinato-cli` do it at once. A client of your own has to send `checkVersion` as soon as it connects.
- **Dead connections:** if the network goes down while a connection is idle, the system finds out and drone closes it, in about 2 hours with the usual settings of Windows and Linux. To stop the traffic of a client that is gone in seconds, use a lease.
- The limits protect the memory and the threads of drone, not its availability. With a token, who does not have it cannot keep you out by filling the places, but who opens connections very fast can make you try more than once: the ones that are closing take up to 8 places more, and while those are full a new one is refused. It also costs drone some processor time, a thread for each connection. Without a token anybody passes the version check, and two addresses can take the 64 places.
