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
