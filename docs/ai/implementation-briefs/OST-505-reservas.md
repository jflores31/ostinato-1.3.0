# Brief de implementación — OST-505: reservas de puertos con caducidad

- **Plan:** `docs/superpowers/plans/2026-12-24-ostinato-next-fase4-api-seguridad-protocolos-gui.md`, tarea OST-505 (AUT-005, SEC-006); [ADR-0006](../../next/ADR-0006-controller.md), decisión 2
- **Riesgo (§34.7):** alto — decide quién puede escribir en un puerto y para tráfico por su cuenta
- **Worktree:** `.claude/worktrees/next-fase4-dd22ba`, rama `JeshuF/next-fase4-dd22ba`, base: el commit de OST-500c

## Objetivo
1. Un cliente puede reservar puertos: mientras tenga la reserva, nadie más los configura ni envía por ellos. Capturar no pide reserva.
2. Si el dueño deja de hablar con drone, drone para el envío de sus puertos, y la captura que él empezó.
3. Sin reservas, todo funciona como hoy, byte por byte.

## Comportamiento actual (evidencia)
- Un hilo por conexión llama al mismo `MyService` (`rpc/rpcserver.cpp:63-92`, `rpc/rpcconn.cpp:653-659`); lo único que ordena es `portLock` por puerto. Ninguna llamada sabe de qué conexión viene: no hay número de conexión, y el `PbRpcController` no lo lleva.
- Desconectar no para nada, salvo con `RpcServer/StopTransmitOnLastDisconnect` (`server/drone.cpp:166-175`), que mira si queda **algún** cliente.
- `MyService` y `RpcServer` viven en el hilo principal, que tiene bucle de eventos (`server/drone_main.cpp:162`).
- Las notificaciones van a todas las conexiones (`rpc/rpcserver.cpp:82`): no hay camino para una sola.
- Los 13 métodos que configuran o envían, con el cerrojo del puerto en modo escritura: `modifyPort`, `addStream`, `deleteStream`, `modifyStream`, `startTransmit`, `clearStats`, `addDeviceGroup`, `deleteDeviceGroup`, `modifyDeviceGroup`, `resolveDeviceNeighbors`, `clearDeviceNeighbors`, `clearStreamStats` y `build`.
- `ostinato-cli run` consulta las estadísticas en un bucle mientras envía (`cli/clicommands.cpp:855-879`).

## Comportamiento deseado

### 1. Quién llama (`rpc/`)
- `RpcServer` numera las conexiones desde 1 (en `incomingConnection()`, hilo principal) y da el número a `RpcConnection`, que lo pone en el controller antes de `CallMethod()`:
```cpp
// rpc/pbrpccontroller.h, server side
struct RpcPeer { quint64 connectionId = 0; QString address; quint16 port = 0; };   // 0: not known
void setPeer(const RpcPeer &peer);  const RpcPeer &peer() const;
```
- Señal `RpcServer::connectionClosed(quint64)`, en el hilo principal.
- `rpcRedactedDebugString()` (`rpc/rpctoken.h`) tapa `lease_id`, en peticiones y en respuestas.

### 2. La tabla (`server/leasetable.{h,cpp}`)
Sin bucle de eventos, sin cerrojo de puerto y segura entre hilos con un `QMutex` propio. El reloj (ms, monótono) entra por el constructor, para los tests.
```cpp
class LeaseTable {
public:
    static constexpr int kMinTtlMs = 5000, kMaxTtlMs = 300000, kDefaultTtlMs = 30000;
    explicit LeaseTable(std::function<qint64()> nowMs = {});    // {}: QElapsedTimer
    struct Grant { QByteArray id; int ttlMs = 0; QList<int> ports; QString code, error; };  // code empty: granted
    Grant acquire(const QList<int> &ports, const QString &owner, int ttlMs, quint64 connection);
    Grant renew(const QByteArray &id, int ttlMs, quint64 connection);   // the lease moves to this connection
    bool release(const QByteArray &id);
    enum class Access { Free, Owner, Leased, Lost };
    Access access(int port, quint64 connection) const;
    void callStarted(quint64 connection);      // its leases do not expire meanwhile
    void callEnded(quint64 connection);        // and their term starts again
    void connectionClosed(quint64 connection); // forgets what it had lost; its leases go on until they expire
    QList<int> takeExpired();                  // ports to stop: nobody gets them until stopped()
    QList<int> takeAway(const QList<int> &ports);   // same, breaking the whole lease of each one
    void stopped(const QList<int> &ports);
    struct Holder { QString owner; int ttlMs = 0; };
    std::optional<Holder> holder(int port) const;
};
```
- **Todo o nada** al reservar; un puerto repetido cuenta una vez; una lista vacía o un puerto que no existe, error. El dueño puede pedir una segunda reserva de otros puertos.
- `id`: 16 bytes de `QRandomGenerator::system()`. Un `id` que no existe da siempre el mismo error, haya caducado o no haya existido.
- **Cualquier llamada del dueño reinicia el plazo**, no solo la renovación. **Aun así los clientes renuevan** cada tercio del plazo: es como se enteran de que la han perdido, porque leer no pregunta.
- **Quien pierde una reserva no pasa a ser un cliente sin ella:** `Lost` en esos puertos hasta que reserve otra vez o cierre la conexión. Una reserva cuya conexión ya se cerró no deja a nadie en `Lost`.
- **Un puerto que se está parando no es de nadie:** entre `takeExpired()`/`takeAway()` y `stopped()`, `acquire()` lo niega y `access()` es `Leased` para todos (`Lost` para quien la tenía). Sin esto, el tráfico recién arrancado por otro cliente se pararía.
- `owner`: 64 caracteres, sin los de control, de formato (`QChar::Other_Format`, que incluye los que invierten el texto) ni separadores de línea o párrafo; vacío, `unnamed`.

### 3. El servicio (`server/myservice.{h,cpp}`, `server/drone.cpp`, `common/protocol.proto`)
```proto
message LeaseRequest {              // new lease: port_id; renewal and release: lease_id
    repeated PortId port_id = 1;
    optional string owner = 2;      // shown to other users
    optional uint32 ttl_ms = 3;     // 5000 to 300000; 30000 if missing
    optional bytes lease_id = 4;
    optional bool take_away = 5;    // releaseLease with port_id: break the leases of these ports
}
message LeaseReply {
    optional bytes lease_id = 1;    // a secret of its owner
    optional uint32 ttl_ms = 2;
    optional string error_code = 3; // port_leased, port_busy, lease_expired or invalid_request
    optional string notes = 4;
}
// PortState: optional string lease_owner = 4; optional uint32 lease_ttl_ms = 5;  only while there is a lease
// Ack: optional string error_code = 3;  only port_leased or lease_expired
// OstService, at the end: rpc acquireLease(LeaseRequest) returns (LeaseReply); rpc releaseLease(LeaseRequest) returns (Ack);
```
- `kRpcFeatureLeases = 1u << 2`, en `kRpcFeaturesSupported`.
- **Los 13 métodos** preguntan `access()` **con el cerrojo del puerto cogido** y antes de cambiar nada. `Leased`: `Port 1: leased by "<owner>"` con `error_code` `port_leased`. `Lost`: `Port 1: the lease expired or was taken away` con `lease_expired`. En las llamadas de varios puertos, los demás siguen, como hoy con un puerto que falla. `startTransmit` pregunta en sus dos bucles.
- **No se reserva un puerto que está enviando** sin reserva: `port_busy`, y no se da ninguno de la petición. Si no, al caducar, drone pararía un tráfico que no es de quien reservó. Quien lo quiera, lo para primero. Con una captura en marcha, sí. Para que no haya hueco entre mirar y reservar: se reserva, se mira cada puerto con su cerrojo y, si alguno está ocupado, se suelta.
- **Leer, parar y capturar no preguntan** (`stopTransmit`, `startCapture`, `stopCapture`, `getCaptureBuffer`). Un botón de emergencia no pide permiso, y capturar con la GUI en el puerto por el que envía la CLI es un uso normal.
- Al caducar o romperse una reserva se para la captura **solo si la empezó su dueño** (si no, la de un cliente muerto llenaría el disco): un `bool` por puerto, con el cerrojo del puerto, que `startCapture` pone a cierto cuando `access()` es `Owner` y a falso en los demás casos.
- `MyService::CallMethod()` se redefine para rodear cada llamada con `callStarted()` y `callEnded()`. Un arranque que espera a un motor 10 s no pierde la reserva.
- **Caducidad:** un `QTimer` de 1 s en el hilo principal llama a `MyService::expireLeases()`: `takeExpired()`; fuera del cerrojo de la tabla y con el de cada puerto, `requestStop()` en todos, `stop()` y, si toca, `stopCapture()`; `stopped()`; y una línea en stderr: `Lease of "<owner>" expired: stopped port 1, 2`. El temporizador no hace nada sin reservas. Parar un motor externo puede tardar más de 5 s (`stopGraceMs`), y mientras el hilo principal no acepta conexiones ni atiende otra caducidad: es lo que ya pasa con `lastClientDisconnected`, y se documenta. Los puertos se avisan todos antes de esperar a ninguno.
- **Orden de cerrojos:** el del puerto primero y el de la tabla después, nunca al revés.
- **`take_away`** hace lo mismo desde el hilo de quien lo pide, y stderr dice quién: `Lease of "<owner>" on port 1, 2 taken away by 127.0.0.1:50122`. Rompe la reserva entera.
- **Soltar una reserva no para nada:** el puerto queda como uno sin reserva.
- El dueño se entera en su siguiente **escritura o renovación**: `lease_expired`. No hay notificación.

### 4. Los clientes
- **`ostinato-cli run` y `run --scenario`** ofrecen el bit y, si drone lo concede, reservan los puertos **que envían** antes de cambiar nada, 30 s, con `ostinato-cli` y el nombre del trabajo como dueño. Los que solo reciben, no: así se puede seguir capturando en ellos con la GUI, como hoy.
  - **`DroneClient` guarda la reserva y la renueva solo**, cada tercio del plazo, con un `QTimer` y una llamada asíncrona. Los bucles de la CLI y el de `rpcSyncCall()` lo dejan correr, así que también se renueva la de un drone que ya acabó, o la de uno que espera mientras otro construye una lista de minutos. Dura hasta tener los resultados.
  - **Antes de dar por bueno un final, renueva una vez y espera la respuesta.** Si no, un `take_away` parecería un envío que acabó bien con menos paquetes.
  - Una renovación que falla con `lease_expired`: código 4, `lease_expired`, en el siguiente paso del bucle.
  - **Perdida la reserva de un drone, la CLI no vuelve a parar nada en él:** drone ya paró esos puertos y pueden ser de otro. Vale para `stopStarted()` y para el `stopTransmit` por tiempo agotado.
  - Suelta al acabar, también si falla. Puerto reservado por otro: código 4, `port_leased` y el dueño en el mensaje.
- **Cambio de comportamiento:** con un drone nuevo, matar la CLI (o `Ctrl+C`) deja de dejar el envío en marcha: drone lo para en 30 s como mucho. Hoy sigue hasta que acaben los streams.
- `ostinato-cli ports` añade `lease` (`{"owner","ttl_ms"}` o `null`).
- **La GUI no reserva.** En la lista de puertos y en la fila de usuario de las estadísticas, el tooltip dice `Leased by <owner>`, como texto plano. En el menú del puerto, `Break Lease...`, activa solo si hay reserva y drone concede el bit; pide confirmación con el nombre del dueño y avisa de que el tráfico se para, con `Cancel` por defecto. Los errores de drone ya se enseñan.

## Alcance permitido
`rpc/{pbrpccontroller.h,rpcconn.h,rpcconn.cpp,rpcserver.h,rpcserver.cpp,rpcframe.h,rpctoken.h}`, `common/protocol.proto`, `server/{leasetable.h,leasetable.cpp,myservice.h,myservice.cpp,drone.cpp,CMakeLists.txt}`, `cli/{clicommands.cpp,droneclient.h,droneclient.cpp}`, `client/{port.h,port.cpp,portgroup.h,portgroup.cpp,portmodel.cpp,portstatsmodel.cpp,portswindow.h,portswindow.cpp,portswindow.ui}`, `tests/CMakeLists.txt`, `tests/fakedrone.h`, `tests/benchport.h`, `tests/tst_leasetable.cpp` (nuevo) y `tests/{tst_myservice,tst_rpcserver,tst_pbrpcchannel,tst_rpctoken,tst_rpctls,tst_cli,tst_portgroup}.cpp`.

## Fuera de alcance
- `docs/`, `README.md`, `CLAUDE.md` y `.claude/`: los escribe Opus. Entre ellos `docs/next/SAFETY.md`.
- Papeles en drone, topes de tráfico (OST-507a), registro (OST-507b). Que la GUI reserve. `RpcServer/StopTransmitOnLastDisconnect`, que sigue igual. Los fixtures de `tests/compat/`.

## Interfaces y compatibilidad
- Un cliente 1.3.0, un drone 1.3.0 y python-ostinato ven las tramas de hoy: los campos nuevos solo salen si hay una reserva. Un cliente sin el bit también recibe la negativa en un puerto reservado, como un error normal.
- **Lo que no hace, y se documenta:** ordena a clientes que cooperan. No defiende de uno autenticado y hostil, que puede romper la reserva.

## Tests (escritos y vistos fallar antes)
- `tst_leasetable` (reloj inyectado): `allOrNothing`, `duplicatePortsCountOnce`, `ttlClamped`, `ownerIsCleaned`, `anyCallOfTheOwnerRenews`, `callInProgressDoesNotExpire`, `renewFromOtherConnection`, `wrongIdRefused`, `lostUntilAcquiredAgain`, `closedConnectionLosesNothing`, `stoppingPortIsNobodys`, `releaseLeavesNothingLost`, `takeAwayBreaksTheWholeLease`, `takeExpiredOnce`, y `manyThreads` (8 hilos, 2 s, sin informes de ASan).
- `tst_myservice`: `writesNeedTheLease_data` (una fila por cada uno de los 13; `Leased` y `Lost`, y nada cambia en el puerto), `readsStopsAndCapturesNeedNone` (otro cliente empieza y abre una captura en un puerto reservado, y el envío sigue), `otherPortsOfTheCallGoOn`, `expiryStopsTransmitAndTheOwnersCapture`, `expiryLeavesTheCaptureOfOthers`, `takeAwayStopsAndTellsTheOwner`, `expiryDuringStartLeavesNoTraffic` (un backend de prueba que se demora en `prepare()`; la caducidad antes, durante y después), `newOwnerIsNotStoppedByTheOldExpiry`, `transmittingPortIsNotLeased` (ninguno de la petición queda reservado, y su tráfico sigue), `capturingPortIsLeased`.
- `tst_rpcserver`: `eachConnectionHasItsNumber`, `leaseSurvivesReconnect`, `clientWithoutTheBitSeesTodaysFrames`, `leaseIdIsNotLogged`.
- `tst_cli`: `runTakesAndReleasesTheLease`, `leaseOutlivesALongRun` (dos drones con un plazo corto, uno acaba mucho antes: ninguno la pierde), `leaseOutlivesTheBuildOfAnotherDrone`, `takeAwayDuringRunExits4`, `lostLeaseStopsNothing` (con la reserva perdida y otro dueño, la CLI no manda `stopTransmit`), `receiveOnlyPortIsNotLeased`, `runOnLeasedPortExits4`, `runOnOldDroneAsToday`, `portsShowTheLease`.
- `tst_portgroup`: `breakLeaseOnlyWithTheBit`.

## Criterios de aceptación
- [ ] Todos los tests de arriba, vistos en rojo y luego en verde. `tst_compatfixtures` sin tocar y en verde.
- [ ] ctest completo en `msvc-release` y `linux-asan`, 0 informes de ASan y UBSan. Opus pasa las otras tres.
- [ ] Sin avisos nuevos del compilador. Ningún archivo fuera del alcance.
- [ ] El informe da los comandos exactos y su salida real.

Los guiones son los de OST-500a.

## Riesgos y rollback
- Parar tráfico que no tocaba: por eso solo se para lo que tuvo una reserva, y nunca un puerto que ya es de otro.
- Un interbloqueo entre la tabla y un puerto: el orden de cerrojos de arriba, y `manyThreads`.
- Rollback: `git revert`. No queda nada en disco.

## Aprobaciones
- Revisión de Opus: aprobada
- Aprobación del usuario (riesgo alto): aprobada junto con el ADR-0006: «apruebo el ADR-0006 y el plan de OST-505», 2026-12-24
