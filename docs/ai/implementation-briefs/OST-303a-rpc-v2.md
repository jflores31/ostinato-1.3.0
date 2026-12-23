# Brief de implementación — OST-303a: RPC v2, identificador de llamada, plazos, cancelación y `done` una vez

- **Plan:** `docs/superpowers/plans/2026-12-17-ostinato-next-fase-s3-protobuf-rpc.md`, tarea OST-303a; `docs/next/ADR-0004-rpc-v2.md`, decisiones 1 a 6 (aceptado en `882a0bf`).
- **Riesgo (§34.7):** alto. Cambia el marco del RPC entre la GUI y drone, el momento en que corre cada `done` de la GUI y la forma en que drone lee las peticiones.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase-s3`, rama `worktree-next-fase-s3`, base `882a0bf`.

## Objetivo
La GUI y drone de esta rama negocian v2 en `checkVersion` y, a partir de la respuesta, hablan el marco de 12 bytes con identificador de llamada. Con un par 1.3.0, o con python-ostinato, siguen en v1, byte a byte como hoy.
- Cada `done` corre exactamente una vez, diferido.
- Los plazos son absolutos.
- Una llamada se puede cancelar.
- ctest pasa entero en las 5 configuraciones, y `tst_compatfixtures` pasa sin tocar `tests/compat/`.

## Comportamiento actual (evidencia de Opus y de los scouts de OST-301 y OST-303a)
**Cliente** (`rpc/pbrpcchannel.{h,cpp}`):
- **Marco:** 8 bytes (`rpc/pbrpccommon.h:33-39`), escrito en `CallMethod` (`pbrpcchannel.cpp:164-265`, escritura en `:255`).
- **Una llamada a la vez:** las demás esperan en `pendingCallList` (`:213`), con un máximo de `kMaxPendingRpcCalls = 1000` (`pbrpcchannel.h:40`).
- **Respuesta:** se acepta si su método es el de la llamada pendiente (`:300`).
- **`done`:**
  - corre dentro de `readyRead`, en `finishCall()` (`:446-475`, `:452`);
  - los fallos de `CallMethod` (sin conexión, cola llena, campos requeridos) lo ejecutan en el acto (`:182`, `:196`, `:227`);
  - nunca corre con una desconexión, un plazo vencido, datos malos ni la destrucción del canal: `resetConnectionState()` vacía la cola sin más (`:108-128`).
- **Plazo:** se reinicia con cada byte leído o escrito (`restartCallTimer()`, `:91-95`, `:487`, `:583`). Al vencer, `on_callTimer_timeout()` emite `callTimedOut()` y aborta el socket (`:586-602`).
- **Cancelación:** `PbRpcController::StartCancel()` está vacío e `IsCanceled()` devuelve false (`rpc/pbrpccontroller.h:55`, `:64`).

**Servidor** (`rpc/rpcconn.{h,cpp}`):
- **Hilos:** un `QThread` por conexión (`rpc/rpcserver.cpp:63-90`).
- **Cabecera:** `on_clientSock_dataAvail()` (`rpcconn.cpp:297-467`) espía la cabecera (`:320`) y lee **una** petición por `readyRead`.
- **El cuerpo** lo lee con `ParseFromBoundedZeroCopyStream(inStream, len)` (`:408`), y lo salta con `inStream->Skip(len)` (`:456`).
  - `inStream` es un `CopyingInputStreamAdaptor` sobre `PbQtInputStream`, que lee bloques de hasta el tamaño que pide el adaptador (`rpc/pbqtio.h:11-16`).
  - Con peticiones seguidas en el socket, **se tragaría el principio de la siguiente**. Hoy no pasa, porque ningún cliente envía dos sin esperar.
- **Petición con otra pendiente:** recibe un ERROR, "only one RPC allowed at a time" (`:390-398`).
- **`MyService` responde siempre de forma síncrona:** cada método llama a `done->Run()` antes de volver (42 llamadas en `server/myservice.cpp`; no hay `singleShot` ni `invokeMethod`). Así que `isPending` solo vale true dentro de `CallMethod`.
- **La respuesta de `checkVersion`** (método 15) decide `isCompatCheckDone` y las notificaciones (`:207-212`). `sendNotification()` usa la misma cabecera de 8 bytes (`:269`).
- **El socket no tiene límite de lectura.** Las respuestas van al búfer de escritura de Qt, que tampoco tiene límite: un cliente que envía peticiones y no lee las respuestas hace crecer la memoria de drone. Los blobs se copian enteros al socket (`rpc/rpcblob.h:43-63`).

**Versión** (`server/versioncheck.h:42-107`): `checkClientVersion()` rellena la respuesta y `applyVersionCheck()` aplica el resultado. `common/protocol.proto:24-38`: el número 4 está libre en `VersionInfo` y en `VersionCompatibility`.

**Fixtures** (`tests/compatfixtures.h:172`, `tests/tst_compatfixtures.cpp:61-67`, `:308-343`):
- `fillMessage()` rellena **todos** los campos.
- `expectedBody()` compara con `tests/compat/rpc/checkVersion.{req,resp}`.
- Un campo nuevo en `VersionInfo` o `VersionCompatibility` haría fallar `rpcFramesDecode` y `rpcFramesReencodeIdentical` si no se excluye.

**GUI** (`client/portgroup.cpp`; 30 callbacks `process*`, 42 llamadas a `NewCallback`):
- `on_rpcChannel_connected()` envía `checkVersion` (`:174-199`); `processVersionCompatibility()` pide `getPortIdList` solo tras la respuesta (`:201-268`).
- **Controlador borrado en uso, ya hoy:** `processPortIdList()` pasa a `getPortConfig` su propio `controller` (`:484`), que borra al salir (`:492`), en vez de `controller2`, el que recibe el callback. La llamada en cola guarda el puntero liberado: hoy solo lo toca en un ERROR (`pbrpcchannel.cpp:401`). Con el canal nuevo, que pone y quita el gancho de cancelación en cada controlador, sería un uso de memoria liberada en **cada** conexión.
- **Al desconectar,** `on_rpcChannel_disconnected()` (`:270-311`):
  - borra los puertos y vacía `atConnectPortConfig_` (`:277-279`);
  - restaura la interfaz de un Apply en curso (`:284-292`);
  - pone `isGetStatsPending_` a false (`:294`) y vacía `viewCapturePending_` (`:297`);
  - lo registra en el log (`:274`).

  `on_rpcChannel_callTimedOut()` también lo registra (`:321-334`).
- **Callbacks que indexan antes de mirar `Failed()`,** o en su rama de fallo: `mPorts[portIndex]` o `atConnectPortConfig_.at(portIndex)`, que tras la desconexión están vacíos.

  | Callback | Antes de `Failed()` | En la rama de fallo |
  |---|---|---|
  | `processApplyBuildAck` | `:896` | `:914` |
  | `processStreamIdList` | `:1149` | `:1157` |
  | `processDeviceGroupIdList` | `:1473` | `:1482` |
  | `processStreamConfigList` | `Q_ASSERT` en `:1405` | `:1411` |
  | `processDeviceGroupConfigList` | `Q_ASSERT` en `:1574` | `:1580` |
  | `processModifyStreamAck` | — | `:877` |
  | `processDeviceList` | — | `:964` |
  | `processDeviceNeighbors` | — | `:999` |
- **`processViewCaptureAck()`** toma el `QFile` del blob (`:1883`), que es del `Port` y se borra con él (`client/port.cpp:73`), y lo cierra en la rama de fallo (`:1897`).
- **`processPortStatsList()`** no recibe controlador: usa el miembro `statsController`, reutilizado con `Reset()` (`:2044`), y pone `isGetStatsPending_` a false en los dos caminos (`:2077`).
- **`processClearPortStatsAck()`** llama a `getPortStats()` antes de mirar `Failed()` (`:2120`).
- **`processStreamStatsList()`** no mira `Failed()` (`:2211-2227`): emite `streamStatsReceived` con la respuesta vacía, y el slot se desconecta solo (`client/streamstatsmodel.cpp:329`).
- **`processModifyPortBuildAck()`** es el único que restaura la interfaz que desactiva `modifyPort` (`:1033-1034`, `:1090-1093`). Hoy, si la conexión cae durante `modifyPort`, la ventana se queda desactivada.
- **`~PortGroup()`** (`:105-114`): `disconnectFromHost()` y, después, `delete serviceStub` y, a continuación, `delete rpcChannel`.
- **Ningún código de `client/` depende** de que un `done` corra dentro de `readyRead`. Los `exec()` dentro de un `done` (`:249`, `:568`, `:1914`) están todos en la rama de éxito.

## Comportamiento deseado
Lo fija el ADR-0004, decisiones 1 a 6. Las reglas que el implementer no puede decidir solo son estas.

**1. Negociación** (ADR, decisiones 2 y 3):
- **Campos:** `optional uint32 rpc_features = 4;` en `VersionInfo` y en `VersionCompatibility`, con un comentario cada uno.
- **drone:** `checkClientVersion()`, cuando acepta, hace `reply->set_rpc_features(request.rpc_features() & kRpcFeaturesSupported)`, **solo si** `request.has_rpc_features()`. Si rechaza, o si la versión no es válida, no lo pone. Así, la respuesta a un cliente que no envía el campo es la de hoy, byte a byte.
- **Lo ofrecido:** el canal lo lee, por reflexión (`FindFieldByName("rpc_features")`), de la petición de `checkVersion` cuando la envía. Identifica `checkVersion` por `method->name() == "checkVersion"`.
- **El cambio de marco:** cuando la respuesta se analiza bien, `aceptado = ofrecido & respuesta & kRpcFeaturesSupported`. Si incluye `kRpcFeatureCallId`, el marco pasa a V2 **antes de leer la cabecera siguiente**, en el mismo bucle de `readyRead`. No puede ser en el `done`, que ahora es diferido: drone envía notificaciones en V2 en cuanto ha respondido.
- **En drone, el cambio** se hace en `sendRpcReply()`, tras escribir la respuesta de `checkVersion` en V1, si `isCompatCheckDone` y la respuesta lleva `rpc_features` con el bit 0 (por reflexión, como ya lee `notes`, `:222-230`).
- **`checkVersion` va sola:** el canal nunca la envía con otras llamadas en vuelo, ni envía nada después hasta su respuesta. Lo garantiza el canal, no `PortGroup`.
- **Al desconectar,** el marco vuelve a V1, en los dos lados.
- **La GUI** ofrece la función: `verInfo->set_rpc_features(kRpcFeatureCallId)` en `PortGroup::on_rpcChannel_connected()`.

**2. Marco V2:**
- **Cabecera:** 12 bytes, big endian: tipo u16, método u16, longitud u32 e identificador u32. La longitud no incluye la cabecera, y los límites de `rpc/rpcmsglimit.h` no cambian.
- **Identificadores:** el cliente numera desde 1 y salta el 0 al dar la vuelta.
- **En drone:** RESPONSE, ERROR y BINBLOB llevan el identificador de su petición, y NOTIFY lleva 0.
- **En el cliente:** un NOTIFY con un identificador distinto de 0 aborta la conexión, como un mensaje inesperado.

**3. Cliente, llamadas en vuelo** (ADR, decisión 4):
- **Las tres listas:** cada llamada aceptada está en una de ellas:
  - la cola, que no ha salido, con un máximo de `kMaxPendingRpcCalls`;
  - en vuelo, que ya está en el cable: como mucho 1 en V1 y `kMaxCallsInFlight = 8` en V2;
  - terminada, con su `done` esperando a correr.
- **Envío:** tras cada cambio (llamada nueva, respuesta, cancelación), el canal envía de la cola mientras haya hueco. La llamada siguiente sale **antes** de que corra el `done` de la anterior.
- **Emparejado:**
  - **V1:** la respuesta va a la primera llamada en vuelo, y su método tiene que coincidir, como hoy (`:300`).
  - **V2:** va a la llamada en vuelo con ese identificador, en cualquier posición. Un identificador desconocido aborta (`abortBadData()`).
- **Una llamada cancelada en vuelo** sigue contando hasta que llega su respuesta (ADR, decisión 6). El cuerpo de esa respuesta, o su blob, se lee y se descarta, sin tocar el controlador: su dueño ya puede haberlo borrado.

**4. Plazos** (ADR, decisión 5):
- **Solo la primera llamada en vuelo tiene plazo.** Su presupuesto es `max(CallTimeout, rpcTransferBudgetMs(longitud de la petición))`, y empieza en el más tardío de dos momentos: cuando salió su petición, o cuando terminó la llamada en vuelo anterior.
  - drone atiende en orden: si el plazo de la octava empezara al enviarla, siete llamadas lentas por delante la harían caducar sin motivo.
  - En V1 da lo mismo que hoy, salvo que los bytes ya no lo alargan.
- **Cabecera de su respuesta:** con la de su RESPONSE o su BINBLOB, el plazo pasa a ser el máximo del actual y de `inicio + rpcTransferBudgetMs(longitud)`.
- **Sin plazo:** `CallTimeout` 0 (o menos) sigue significando que no hay plazo.
- **Al vencer:** `callTimedOut(método de esa llamada)`, abortar el socket y terminar todas las llamadas (regla 5).
- **El temporizador** es un único `QTimer` armado al plazo de la primera llamada en vuelo, o parado.

**5. `done` exactamente una vez** (ADR, decisión 6):
- **Terminar una llamada** es:
  - quitarla de su lista;
  - quitar el gancho de cancelación de su controlador;
  - marcar el fallo si lo hay (regla 6);
  - y añadir su `done` a la lista de terminadas.

  Por cada llamada terminada se encola una invocación (`QMetaObject::invokeMethod(this, ..., Qt::QueuedConnection)`), y cada una ejecuta **un** `done`, el primero de la lista, que sale de ella antes de `Run()`. Una invocación por `done`, no una por lote: un `done` con un `QEventLoop` (un diálogo modal) deja correr los siguientes dentro de su bucle (C9).
- **Fallos de `CallMethod`:** también diferidos (sin conexión, cola llena, campos requeridos que faltan), con los textos de hoy.
- **Motivos nuevos,** como constantes (en `rpcframe.h`, o junto al canal):

  | Constante | Texto | Cuándo |
  |---|---|---|
  | `kRpcCallTimedOut` | "No reply from drone in time" | la llamada cuyo plazo venció |
  | `kRpcCallDisconnected` | "Disconnected from drone" | todas las demás, al desconectar, abortar por datos malos o vencer un plazo |
  | `kRpcCallCancelled` | "Cancelled" | la llamada cancelada |
  | `kRpcCallChannelClosed` | "RPC channel closed" | al destruir el canal |

  La cola termina después de las llamadas en vuelo, cada lista en su orden.
- **Destructor:**
  1. desconecta las señales del socket, como hoy;
  2. termina todas las llamadas con `kRpcCallChannelClosed`;
  3. ejecuta **en el acto**, en orden, todos los `done` que queden en la lista de terminadas.

  Es el único caso en que un `done` corre dentro de un método del canal: una invocación encolada no sobrevive al canal (Qt la descarta con su contexto).
- **Los tres tests de reentrada** se reescriben para el `done` diferido, sin perder lo que protegen: `doneThatTearsDownStopsReading`, `resetDuringDoneKeepsTheNewCall` y `longDoneReadsNothingMore` (`tests/tst_pbrpcchannel.cpp:198-200`). Lo que protegen: nada de estado viejo tras un `tearDown()` dentro de un `done`, y la llamada hecha dentro de un `done` sobrevive.

**6. El controlador** (`rpc/pbrpccontroller.h`):
- **`ConnectionLost()`:**
  - `bool ConnectionLost() const` y `void SetConnectionLost(const QString &reason)`, que además hace `SetFailed(reason)`;
  - `Reset()` lo pone a false;
  - el canal lo usa con `kRpcCallTimedOut`, `kRpcCallDisconnected`, `kRpcCallChannelClosed` y el "Not connected to drone" de hoy, y los callbacks de la GUI lo miran (sección "GUI").
- **Cancelación:**
  - **El gancho:** un `std::function<void()>` privado, que pone y quita el canal (`setCancelHook()`). `StartCancel()` lo llama si está puesto, y si no, no hace nada.
  - **Una llamada en cola** sale de la cola y termina con `SetFailed(kRpcCallCancelled)`, sin `ConnectionLost`.
  - **Una llamada en vuelo** termina en el acto, igual (su `done`, diferido), y sigue en vuelo, sin controlador, hasta su respuesta (regla 3).
  - **Una llamada ya terminada:** `StartCancel()` no hace nada.
  - `IsCanceled()` y `NotifyOnCancel()` (lado servidor) no cambian.

**7. drone:**
- **Lectura del cuerpo:** exactamente `len` bytes, del socket a un `QByteArray` (`clientSock->read(len)`), con `ParseFromArray`. Saltar un cuerpo también es leerlo del socket. `inStream` y su `CopyingInputStreamAdaptor` desaparecen de `RpcConnection`.
- **El bucle:** `on_clientSock_dataAvail()` atiende todas las peticiones completas que hay en el búfer, una tras otra. Para cuando:
  - el socket no está conectado;
  - falta parte del mensaje;
  - `isPending` sigue en true tras `CallMethod`, porque un servicio respondió de forma asíncrona;
  - o `clientSock->bytesToWrite() > kMaxUnsentReplyBytes`, con `kMaxUnsentReplyBytes = 1 MiB`.

  Sigue con `bytesWritten()` y, tras una respuesta asíncrona, con una invocación encolada.
- **Con una petición pendiente:** en V1, el ERROR de hoy, sin cambios; en V2, la petición se queda en el búfer.
- **El búfer de lectura:** `clientSock->setReadBufferSize(kRpcHeaderSizeV2 + kMaxRpcMsgLen)` en `start()`. Con esto y la regla de `bytesToWrite()`, un cliente que no lee sus respuestas deja de ser atendido: sus peticiones se quedan en el kernel y TCP lo frena.

  El ADR, decisión 4, solo nombraba el búfer de lectura. Sin la regla de escritura no frena nada, porque drone atiende en el acto y las respuestas se acumulan en el búfer de escritura. Este brief añade la regla y corrige el texto del ADR (ver "Documentos").
- **Notificaciones** con la cabecera del marco de la conexión, con identificador 0.

## GUI (`client/portgroup.{h,cpp}`)
1. **`processPortIdList()`:** `serviceStub->getPortConfig(controller2, ...)` en vez de `controller` (`:484`). Es un error de 1.3.0, y sin esta corrección el canal nuevo usaría memoria liberada en cada conexión.
2. **Callbacks y `ConnectionLost()`:** cada callback `process*` que recibe un controlador, salvo `processStreamStatsList()`, empieza con
   ```cpp
   if (controller->ConnectionLost()) { /* solo lo que hay que deshacer */ delete controller; return; }
   ```
   antes de tocar `mPorts`, `atConnectPortConfig_`, `applyTimer_`, el blob o `serviceStub`.
   - **No registra nada:** la desconexión y el plazo ya los registran `on_rpcChannel_disconnected()` y `on_rpcChannel_callTimedOut()`. Si no, una sesión de 1000 llamadas en cola daría 1000 líneas en el log.
   - **Lo que deshace,** solo en dos:
     - `processModifyPortBuildAck()`: si `restoreUi`, `mainWindow->setEnabled(true)` y `QApplication::restoreOverrideCursor()`. Esto corrige de paso la ventana que hoy se queda desactivada;
     - `processApplyBuildAck()`: nada, porque `on_rpcChannel_disconnected()` ya restaura la interfaz de un Apply.
   - **Las demás ramas de fallo,** las de un ERROR de drone con la conexión viva, no cambian.
3. **`processPortStatsList()`:** empieza con `if (statsController->ConnectionLost()) { isGetStatsPending_ = false; return; }`.
4. **`processStreamStatsList()`:** sin cambios. Ya trata un fallo como una respuesta vacía, y su slot se desconecta solo; si volviera antes, la conexión de la señal quedaría duplicada en la llamada siguiente.
5. **`~PortGroup()`:** `delete rpcChannel` antes de `delete serviceStub`. Los `done` que corren al destruir el canal entran por la regla 2 y no deben encontrar el stub borrado.
6. **`on_rpcChannel_connected()`:** `verInfo->set_rpc_features(kRpcFeatureCallId)`.

**Fuera de alcance:**
- `~PortGroup()` no borra los `Port`, que se pierden. Es de 1.3.0 y va como tarea aparte.
- `processModifyStreamAck(OstProto::Ack*)` está declarado (`client/portgroup.h:160`) y no definido.

## Alcance permitido
- **Crear:** `rpc/rpcframe.h`.
- **Modificar:**
  - el canal y el controlador: `rpc/pbrpcchannel.{h,cpp}`, `rpc/pbrpccontroller.h`;
  - el servidor: `rpc/rpcconn.{h,cpp}`; `rpc/pbrpccommon.h`, solo si hace falta un comentario que apunte a `rpcframe.h`;
  - la versión: `common/protocol.proto` (los dos campos) y `server/versioncheck.h`;
  - la GUI: `client/portgroup.{h,cpp}`, solo lo de la sección "GUI";
  - tests: `tests/tst_pbrpcchannel.cpp`, `tests/tst_rpcserver.cpp`, `tests/tst_rpctoken.cpp`, `tests/tst_compatfixtures.cpp`, `tests/compatfixtures.h` y, si hace falta un include, `tests/CMakeLists.txt`;
  - documentos: `tests/compat/README.md` (solo texto), `docs/next/ADR-0004-rpc-v2.md`, `docs/next/ARCHITECTURE.md` y `docs/next/SECURITY_MODEL.md` (ver "Documentos"), y `CLAUDE.md` (una nota en "Key architecture notes");
  - el log: `.claude/orchestrator-log.md` lo escribe Opus, no el implementer.

## Fuera de alcance
- **TLS** (OST-303b). drone sigue atendiendo en orden, sin paralelismo.
- **La lectura de capturas en drone:** el blob entero en el búfer de escritura (`rpcblob.h`) no cambia, y se anota como siguiente paso.
- **Ningún archivo de `tests/compat/`** se regenera ni se toca, salvo el README.
- **python-ostinato** y los `.proto` fuera de los dos campos.
- **Ningún uso de la cancelación** en la GUI.
- **`cc_generic_services`** y `rpcmsglimit.h`.
- `common/mac.cpp` y los archivos del diálogo About.

## Interfaces y compatibilidad
**`rpc/rpcframe.h`**, solo Qt y la biblioteca estándar:
```cpp
enum class RpcFraming { V1, V2 };
struct RpcHeader { quint16 type = 0; quint16 method = 0; quint32 length = 0; quint32 callId = 0; };
constexpr int kRpcHeaderSizeV1 = 8;                     // == PB_HDR_SIZE
constexpr int kRpcHeaderSizeV2 = 12;
constexpr int rpcHeaderSize(RpcFraming f);
void writeRpcHeader(char *out, RpcFraming f, const RpcHeader &h);   // V1: callId not written
RpcHeader readRpcHeader(const char *in, RpcFraming f);              // V1: callId 0
constexpr quint32 kRpcFeatureCallId = 1u << 0;
constexpr quint32 kRpcFeaturesSupported = kRpcFeatureCallId;
constexpr int kMaxCallsInFlight = 8;
constexpr quint32 kMinBlobRate = 256 * 1024;                        // bytes/s
constexpr qint64 rpcTransferBudgetMs(quint64 bytes);               // ceil(bytes * 1000 / kMinBlobRate)
constexpr qint64 kMaxUnsentReplyBytes = 1024 * 1024;
```
- **`PbRpcChannel`:** la API pública no cambia, salvo `RpcFraming framing() const` (para los tests) y el comentario de `setCallTimeout()`, que pasa a "presupuesto de la llamada", no "sin progreso". `callTimedOut(int methodId)` sigue igual.
- **`PbRpcController`:** gana `ConnectionLost()`, `SetConnectionLost()` y `setCancelHook()` (regla 6), y `StartCancel()` los usa.
- **Protobuf:** los dos campos `optional`. Wire compatible en los dos sentidos: proto2 ignora los campos desconocidos.
- **Sesiones y PCAP:** sin cambios.
- **Compatibilidad:** la tabla de "Compatibility" del ADR. Un 1.3.0 contra esta rama, en cualquier sentido, queda en V1, con los mismos bytes de hoy.

## Dependencias y licencia
Ninguna nueva.

## Tests
Test primero: cada uno se escribe, se ve fallar contra el código de `882a0bf` (o no compilar, si usa la API nueva) y luego pasa.

**`tst_pbrpcchannel`**, con el servidor falso de hoy y los helpers que hagan falta: `frameV2()` y `negotiateV2()`, que envía `checkVersion` con `rpc_features = 1` y contesta en V1 con `rpc_features = 1`.

- **El marco:**
  - `headerRoundTrip_data/headerRoundTrip`: V1 y V2, escritura y lectura en big endian; los bytes exactos de una cabecera V2 (`00 02 00 0f 00 00 00 05 00 00 00 07`);
  - `rpcTransferBudgetMs(0) == 0`, `(1) == 1` y `(256 KiB) == 1000`.
- **`done` exactamente una vez:**
  - `doneRunsOnceOnDisconnect`: 1 llamada en vuelo y 2 en cola, y el servidor cierra. Cada `CountingClosure` cuenta 1; cada controlador da `Failed()` y `ConnectionLost()`, con `kRpcCallDisconnected`.
  - `doneRunsOnceOnTimeout`: la primera con `kRpcCallTimedOut` y las demás con `kRpcCallDisconnected`, todas con `ConnectionLost()`; `callTimedOut` una vez.
  - `doneRunsOnceOnBadData`: un tipo desconocido.
  - `doneRunsOnceOnDestruction`: `delete channel_` con 1 llamada en vuelo, 2 en cola y 1 terminada cuyo `done` aún no corrió. Las 4 cuentan 1 al volver el `delete`, con `kRpcCallChannelClosed` las tres sin terminar.
  - `doneIsDeferred`: una llamada sin conexión tiene `runs == 0` al volver `start()` y 1 tras el bucle de eventos, con `ConnectionLost()`. Una respuesta, lo mismo: `runs == 0` cuando el slot de `readyRead` vuelve.
  - `modalInDoneDoesNotStallNextCall`: el `done` de la llamada 1 corre un `QEventLoop` durante 1 s; la llamada 2 sale, recibe respuesta y su `done` corre dentro de ese segundo.
- **Plazos:**
  - `slowServerCannotKeepCallAlive`: con `CallTimeout` de 500 ms, el servidor envía la cabecera de la respuesta y luego un byte del cuerpo cada 100 ms; la llamada falla con `kRpcCallTimedOut` antes de 700 ms.
  - `blobDeadlineScalesWithLength`: con `CallTimeout` de 1000 ms, un BINBLOB de 4 MiB enviado a 1 MiB/s termina bien (presupuesto 16 s).
  - `deadlineStartsWhenPreviousEnds` (V2): 3 llamadas en vuelo, con `CallTimeout` de 400 ms; el servidor contesta cada una 300 ms después de la anterior, y ninguna caduca.
- **V2:**
  - `checkVersionAloneOnTheWire`: una llamada hecha mientras `checkVersion` está en vuelo no sale hasta su respuesta.
  - `v1PeerStaysV1`: si el servidor no contesta `rpc_features`, la llamada siguiente llega con una cabecera de 8 bytes (tipo 1, método y longitud) y nada más; `framing() == V1`.
  - `responsesMatchedById`: dos llamadas en vuelo; el servidor contesta en orden inverso, con `notes` distintas, y cada `done` recibe la suya.
  - `unknownCallIdAborts_data/unknownCallIdAborts`: un identificador sin llamada en vuelo, el 0 en una RESPONSE y un NOTIFY con identificador distinto de 0.
  - `pipelinedCallsKeepOrder`: 10 llamadas; el servidor ve llegar 8 peticiones y ninguna más hasta que contesta la primera; los 10 `done` corren en orden.
  - `cancelledCallDropsLateResponse`: una llamada cancelada en vuelo falla con `kRpcCallCancelled` y sin `ConnectionLost()` (`runs == 1`). Su respuesta, cuando llega, no toca otra llamada, y la siguiente recibe la suya.
  - `cancelBeforeSendRemovesFromQueue`: el servidor nunca ve su petición.
- **Tests de hoy:**
  - los que comprueban que una llamada no termina tras un plazo, un aborto o una desconexión (`runs, 0` en `:285`, `:377`, `:405`, `:448`, `:461`, `:472`, `:519`, `:535`, `:800`, `:835`, revisados uno a uno) pasan a comprobar `runs == 1`, `Failed()` y el motivo;
  - los que esperan que el `done` corra en el acto (`callWhileUnconnectedFailsAtOnce`, `pendingQueueIsBounded`) pasan a esperarlo tras el bucle de eventos;
  - el informe lista cada test cambiado y por qué.

**`tst_rpcserver`**, con el `RpcServer` real y un cliente `QTcpSocket`:
- `v1ClientUnchanged`: un `checkVersion` sin `rpc_features` recibe una RESPONSE de 8 bytes sin el campo 4. Una segunda petición (`getPortIdList`, que `VersionCheckService` no implementa) recibe un ERROR con cabecera de 8 bytes.
- `v2FramesAfterNegotiation`: `checkVersion` con `rpc_features = 1` recibe, en V1, `rpc_features == 1`. La petición siguiente, en V2 con el identificador 7, recibe una respuesta de 12 bytes con el 7.
- `pipelinedRequestsAllServed`: 8 peticiones V2 en una sola escritura reciben 8 respuestas, en orden y con sus identificadores, sin otra escritura del cliente.
- `asyncReplyV1RefusesV2Waits_data/asyncReplyV1RefusesV2Waits`: con un servicio que guarda el `done` de `getPortIdList` y responde 200 ms después, una segunda petición recibe en V1 el ERROR de hoy, y en V2 su respuesta tras la primera.
- `slowReaderStopsBeingServed`: un servicio cuya respuesta a `getPortIdList` ocupa unos 64 KiB y cuenta sus llamadas. El cliente escribe 2000 peticiones V2 y no lee; tras 2 s, el servicio lleva menos de 1000.

**`tst_rpctoken`** (`checkClientVersion()`):
- `rpc_features` 0xFFFF en la petición da 1 en la respuesta;
- sin el campo en la petición, la respuesta no lo tiene;
- rechazada o con la versión no válida, tampoco.

**`tst_compatfixtures`** y `tests/compatfixtures.h`:
- `compatFieldsAfterFixtures()` devuelve los nombres completos de los campos posteriores a los fixtures: `OstProto.VersionInfo.rpc_features` y `OstProto.VersionCompatibility.rpc_features`.
- `expectedBody()` los quita (`ClearField`) después de `fillMessage()`.
- Test nuevo `fieldsAfterFixturesAreOptional`: cada uno existe y es `optional`.
- Todos los demás tests de `tst_compatfixtures` pasan sin tocar `tests/compat/`.

**GUI:**
- No hay test unitario de `PortGroup` (necesitaría un drone falso completo). La sección "GUI" la cubren:
  - la revisión de Opus, callback por callback;
  - `linux-asan`, para todo lo que pasa por el canal;
  - y la prueba en la app real (paso 5 del plan, Opus, con tu aprobación): conectar, aplicar una sesión de 1000 streams, ver una captura vacía, y matar drone con llamadas pendientes: el port group queda desconectado, reconecta, y el log no se llena.
- El informe del implementer lista los 30 callbacks y lo que cambió en cada uno.

**Comandos** (los scripts de build de Opus o los de `ostinato-build-windows`):
- ctest completo en `msvc-release`, `msvc-debug`, `linux-release`, `linux-clang-release` y `linux-asan`;
- `tst_pbrpcchannel`, `tst_rpcserver` y `tst_compatfixtures` con sus totales de Qt Test en el informe;
- en `linux-asan`, sin informes de ASan ni de UBSan.

## Documentos
- **`docs/next/ADR-0004-rpc-v2.md`:** dos aclaraciones, que Opus revisa y tú apruebas con este brief:
  - en la decisión 5, el plazo de una llamada empieza cuando sale su petición **o cuando termina la anterior**, la más tardía;
  - en la decisión 4, drone deja de leer peticiones mientras tiene más de 1 MiB de respuestas sin enviar.
- **`docs/next/ARCHITECTURE.md`**, sección del RPC: el marco V1 y V2, la negociación, el `done` diferido y los plazos.
- **`docs/next/SECURITY_MODEL.md`**, fila "Rate limit": el freno de drone a un cliente que no lee (no es un límite de peticiones, que sigue en la Fase 4).
- **`tests/compat/README.md`:** los campos posteriores a los fixtures y la lista que los excluye.
- **`CLAUDE.md`:** una nota "RPC v2" en "Key architecture notes":
  - la negociación, y `checkVersion` sola en el cable;
  - el `done` diferido (y en el acto solo al destruir el canal);
  - `ConnectionLost()` al principio de cada callback de `PortGroup`;
  - los plazos.

## Criterios de aceptación
- [ ] Los tests nuevos y cambiados, vistos fallar antes y pasar después, con sus totales en el informe.
- [ ] ctest al 100 % en las 5 configuraciones, y `linux-asan` sin informes.
- [ ] `git diff 882a0bf --stat -- tests/compat` vacío salvo el README.
- [ ] Ningún `done` corre dentro de `readyRead` (comprobado por `doneIsDeferred`), ni dos veces (`CountingClosure`).
- [ ] Un par V1 recibe los mismos bytes que hoy (`v1ClientUnchanged`, `v1PeerStaysV1`).
- [ ] Los 30 callbacks de `PortGroup` revisados, con la lista en el informe.
- [ ] Sin avisos nuevos de compilación.
- [ ] No se modificó ningún archivo fuera del alcance.
- [ ] Comandos exactos y resultados reales en el informe.

## Riesgos y rollback
- **Los callbacks de la GUI empiezan a correr al caer la conexión,** diferidos, cuando los puertos ya no existen. Mitigación:
  - `ConnectionLost()` al principio de cada uno;
  - la corrección de `processPortIdList()`;
  - y la prueba en la app real.
- **Un `done` diferido de una conexión vieja tras la reconexión** leería el estado nuevo (sobre todo `statsController`). Los `done` se encolan al caer la conexión, y Qt los ejecuta en orden, antes de la conexión nueva, que necesita varias vueltas del bucle (conectar, `checkVersion`, `getPortIdList`). La prueba en la app real lo comprueba.
- **El cambio de marco fuera de su sitio** desalinearía el flujo: se cambia al analizar la respuesta de `checkVersion`, con `checkVersion` sola en el cable, y lo cubren `v2FramesAfterNegotiation` y `checkVersionAloneOnTheWire`.
- **`slowReaderStopsBeingServed` depende de los búferes del kernel del loopback:** el umbral (menos de 1000 de 2000) deja un margen de unos 60 MiB. Si falla en una plataforma, el informe da los números en vez de subir el umbral.
- **Rollback:** un solo commit; `git revert` lo deshace entero. Los fixtures y las sesiones no cambian.

## Aprobaciones
- Revisión de Opus: aprobada (este brief).
- Aprobación del usuario: aprobada ("Sí, apruebo"), con las dos aclaraciones al ADR-0004 y la corrección de la GUI.
