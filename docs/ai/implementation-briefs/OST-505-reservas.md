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
    struct Broken { QString owner; QList<int> ports; };
    QList<Broken> takeExpired();               // ports to stop: nobody gets them until stopped()
    QList<Broken> takeAway(const QList<int> &ports);   // same, breaking the whole lease of each one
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

### 5. Precisiones de Opus tras revisar la parte A
- **`takeExpired()` y `takeAway()` devuelven las reservas rotas con su dueño**, una a una: la línea de stderr lo necesita. Texto: `Lease of "<owner>" on port 1, 2 expired`, o `... taken away by 127.0.0.1:50122`, y detrás `: stopped port 1` si alguno enviaba.
- **Existe cada puerto:** lo comprueba `MyService` antes de llamar a la tabla, y `ttl_ms` se acota antes de pasarlo a `int`.
- **La negativa por reserva es siempre un `Ack` con `kRpcError`, `notes` y `error_code`**, también en los métodos de un solo puerto, que para otros errores usan `SetFailed()`: por ahí el código se perdería.
- **La reserva se mira antes que «el puerto está enviando»**, y las dos cosas con el mismo cerrojo de escritura, cogido una vez.
- **`waitForEngines()` no para un puerto que quien llama ha perdido:** puede ser ya de otro. Lo cuenta como perdido.
- **La marca de «captura empezada por el dueño» se pone a falso al conceder una reserva:** si no, la de un dueño anterior haría parar una captura ajena.
- **`take_away` de un puerto sin reserva** no hace nada y es un éxito. Un `lease_id` que no vale, al soltar: `lease_expired`.
- **Una reserva vencida sigue viva para todos hasta que la recoge el temporizador:** o ha caducado para todos o para nadie.
- **El `lease_id` tampoco sale en el registro del cliente** (`rpc/pbrpcchannel.cpp`).
- **`waitForEngines()` tampoco para un puerto que otro ha reservado mientras tanto**, aunque quien arrancó no tuviera reserva.
- **La marca de captura solo cambia al empezar una captura**, no al pedirla sobre una que ya está en marcha.
- **Los dos métodos nuevos llevan su fixture**, como `getCapabilities`: cuatro archivos nuevos en `tests/compat/rpc/`, y los demás, idénticos byte a byte.

### 6. Precisiones de Opus para la CLI y la GUI
**CLI**
- **Una reserva por `DroneClient`**, con todos los puertos que envían por él. Se piden cuando han pasado todas las comprobaciones y antes del primer `setUp()`; si un drone la niega, se sueltan las ya concedidas y no se cambia nada en ninguno.
- **Dueño:** `ostinato-cli: ` y el nombre del archivo de `--scenario` o `--streams`, sin la ruta. Lo ven los demás usuarios de ese drone, y se documenta.
- **El plazo es el que concede drone** (`LeaseReply.ttl_ms`): se pide 30000 y se renueva a un tercio de lo concedido.
- **`checkIdle()` mira la reserva antes que el envío**, en todos los puertos, también en los que solo reciben (drone les negará `clearStreamStats`): `port_leased`, código 4, con el dueño en el mensaje. Y `ackCall()` usa el `error_code` de drone si viene, en vez de `drone_refused`.
- **Antes de cada `stopTransmit` (tiempo agotado y `stopStarted()`), la CLI renueva y espera la respuesta**; si no la confirma, no lo manda. La renovación periódica puede tardar 10 s en enterarse de que la reserva se perdió, y el puerto puede ser ya de otro. Si es drone quien no responde, la caducidad lo para.
- **Soltar es la comprobación final:** `releaseLease` después de leer los resultados. Si contesta `lease_expired`, la ejecución falla con ese código y sin resultados, también si había agotado el tiempo. Ahorra la renovación previa.
- **`run --streams` que falla con el puerto ya arrancado lo para antes de soltar**, como `--scenario`: sin eso, soltar dejaría tráfico sin dueño.
- **Lo que quizá sigue enviando no se suelta:** si la parada no se confirma, o drone la acepta y el puerto sigue, la CLI deja caducar la reserva, y drone lo para. Soltarla dejaría ese tráfico sin dueño. (Precisado al revisar la parte C.)
- Un `releaseLease` que falla por otra causa (drone no responde) en una ejecución buena no la estropea: aviso `the lease was not released: ...` y salida 0.
- La respuesta de una renovación puede llegar cuando el canal se destruye (`~PbRpcChannel` ejecuta los `done` pendientes): no puede tocar un miembro ya destruido.
- `ostinato-cli ports`: `lease` sale siempre, `null` sin reserva o con un drone sin el bit.

**GUI**
- **`Port::updateStats()` hace `MergeFrom()`:** los dos campos de la reserva se borran antes, o una reserva terminada se vería siempre. Un cambio de dueño también emite `portDataChanged`.
- **Tooltip como texto plano:** el dueño viene de la red, y Qt interpreta como HTML un tooltip que lo parece. El de «cambios sin aplicar» de la lista no se pierde: salen los dos. Lo mismo en `Qt::AccessibleDescriptionRole`, para quien no usa el ratón.
- **Un Apply que drone niega por una reserva sigue pendiente** (precisado al revisar la parte D). Hoy la ventana da los cambios por aplicados aunque drone los niegue, y con reservas eso pasa a menudo: al quedar libre el puerto, Start enviaría los streams que drone tenía antes.
- **El dueño, también en la fila de estado** de las estadísticas: la de usuario está oculta. Y si el dueño cambia con el diálogo abierto, no se rompe nada: se confirmó la reserva de otro.
- **`Break Lease...`** se activa y se desactiva cuando cambia el estado, no solo al cambiar la selección. El diálogo: texto plano; botones `Break Lease` y `Cancel`, y `Cancel` por defecto y con el foco; dice que se rompe la reserva entera, que drone para lo que envían sus puertos, y nombra al dueño y el puerto.

## Alcance permitido
`rpc/{pbrpcchannel.cpp,pbrpccontroller.h,rpcconn.h,rpcconn.cpp,rpcserver.h,rpcserver.cpp,rpcframe.h,rpctoken.h}`, `common/protocol.proto`, `server/{leasetable.h,leasetable.cpp,myservice.h,myservice.cpp,drone.cpp,CMakeLists.txt}`, `cli/{clicommands.cpp,droneclient.h,droneclient.cpp}`, `cli/main.cpp` (solo la ayuda, si la dice), `client/{port.h,port.cpp,portgroup.h,portgroup.cpp,portmodel.cpp,portstatsmodel.cpp,portswindow.h,portswindow.cpp,portswindow.ui,deletebox.h}`, `tests/CMakeLists.txt`, `tests/fakedrone.h`, `tests/benchport.h`, `tests/compatfixtures.h` (solo los nombres de los campos nuevos en `compatFieldsAfterFixtures()`, como manda `tests/compat/README.md`), `tests/tst_leasetable.cpp` (nuevo) y `tests/{tst_myservice,tst_rpcserver,tst_pbrpcchannel,tst_rpctoken,tst_rpctls,tst_cli,tst_portgroup,tst_streamdialog}.cpp` (la última, donde ya se prueban los diálogos de `deletebox.h`), y los cuatro fixtures nuevos con su recuento en `tests/tst_compatfixtures.cpp`.

## Fuera de alcance
- `docs/`, `README.md`, `CLAUDE.md` y `.claude/`: los escribe Opus. Entre ellos `docs/next/SAFETY.md`.
- Papeles en drone, topes de tráfico (OST-507a), registro (OST-507b). Que la GUI reserve. `RpcServer/StopTransmitOnLastDisconnect`, que sigue igual. Regenerar los fixtures que ya hay en `tests/compat/`.

## Interfaces y compatibilidad
- Un cliente 1.3.0, un drone 1.3.0 y python-ostinato ven las tramas de hoy: los campos nuevos solo salen si hay una reserva. Un cliente sin el bit también recibe la negativa en un puerto reservado, como un error normal.
- **Lo que no hace, y se documenta:** ordena a clientes que cooperan. No defiende de uno autenticado y hostil, que puede romper la reserva.

## Tests (escritos y vistos fallar antes)
- `tst_leasetable` (reloj inyectado): `allOrNothing`, `duplicatePortsCountOnce`, `ttlClamped`, `ownerIsCleaned`, `anyCallOfTheOwnerRenews`, `callInProgressDoesNotExpire`, `renewFromOtherConnection`, `wrongIdRefused`, `lostUntilAcquiredAgain`, `closedConnectionLosesNothing`, `stoppingPortIsNobodys`, `releaseLeavesNothingLost`, `takeAwayBreaksTheWholeLease`, `takeExpiredOnce`, y `manyThreads` (8 hilos, 2 s, sin informes de ASan).
- `tst_myservice`: `writesNeedTheLease_data` (una fila por cada uno de los 13; `Leased` y `Lost`, y nada cambia en el puerto), `readsStopsAndCapturesNeedNone` (otro cliente empieza y abre una captura en un puerto reservado, y el envío sigue), `otherPortsOfTheCallGoOn`, `expiryStopsTransmitAndTheOwnersCapture`, `expiryLeavesTheCaptureOfOthers`, `takeAwayStopsAndTellsTheOwner`, `expiryDuringStartLeavesNoTraffic` (un backend de prueba que se demora en `prepare()`; la caducidad antes, durante y después), `newOwnerIsNotStoppedByTheOldExpiry`, `transmittingPortIsNotLeased` (ninguno de la petición queda reservado, y su tráfico sigue), `capturingPortIsLeased`.
- `tst_rpcserver`: `eachConnectionHasItsNumber`, `leaseSurvivesReconnect`, `clientWithoutTheBitSeesTodaysFrames`, `leaseIdIsNotLogged`.
- `tst_cli`: `runTakesAndReleasesTheLease`, `leaseOutlivesALongRun` (dos drones con un plazo corto, uno acaba mucho antes: ninguno la pierde), `leaseOutlivesTheBuildOfAnotherDrone`, `takeAwayDuringRunExits4`, `lostLeaseStopsNothing` (con la reserva perdida y otro dueño, la CLI no manda `stopTransmit`), `receiveOnlyPortIsNotLeased`, `runOnLeasedPortExits4`, `runOnOldDroneAsToday`, `portsShowTheLease`.
- `tst_portgroup`: `breakLeaseOnlyWithTheBit`, `endedLeaseIsForgotten` (el estado siguiente, sin dueño, borra el anterior), `leaseOwnerIsPlainText` (un dueño con `<b>`, en el tooltip de los dos modelos).
- `tst_cli`, además: `lostLeaseIsAskedBeforeStopping` (la reserva se pierde entre dos renovaciones y se agota el tiempo: ningún `stopTransmit`), `takenAtTheEndIsAFailure` (se pierde después de la última lectura), `failedStreamsRunStopsThePort`, `secondDroneLeasedLeavesTheFirstAlone`.

## Criterios de aceptación
- [ ] Todos los tests de arriba, vistos en rojo y luego en verde. `tst_compatfixtures` en verde, con los fixtures de antes sin tocar.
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
