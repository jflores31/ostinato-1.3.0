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
- It is an average. The frames of a burst go out together, and after a pause of the system drone catches up.

### The destinations

- drone reads each frame just before it puts it in the list to send, with its variable fields and its scripts already applied.
- **What it looks at** is the destination of the outer IPv4 or IPv6 header, after 0 to 4 VLAN tags, and in ARP the address that is asked for. Multicast and broadcast have to be in the list too.
- A frame that is cut, or that says one thing and holds another, does not go out, not even with `AllowNonIp`. Nor does a very short one that ends like a signature of Ostinato over its own IP or ARP header: drone writes there as it sends, and the address could change.
- **What it does not look at:** what is inside a tunnel (VXLAN, GRE), an IPv6 routing header, and the MAC address. The list says to which address, not to which machine.
- With `AllowNonIp=true`, MPLS, PPPoE and a VLAN tag inside LLC/SNAP go out without being read, and they can carry IP.
- A port that is not Ethernet (a tunnel interface) and an external engine (TRex, MoonGen) do not start with a list of destinations: drone cannot read their frames.

### The duration

- drone looks once a second, so a port stops up to a second late, plus what its engine takes. The time an external engine takes to start does not count.
- **Resolve Neighbors** on a port that has reached its limit is left half done, and the answer says so. drone does not wait for it to stop the port.
- `getStats` says why (`stopped after 600 s, the limit of Safety/MaxDuration`), and `ostinato-cli run` ends with the error `transmit_stopped`.
- A client can start again: it limits what was forgotten, not the total. With a lease, only its owner can.

What the limits do **not** cover: what emulated devices send by themselves (answers to ARP, NDP and ping, and the questions for neighbors and gateways).
