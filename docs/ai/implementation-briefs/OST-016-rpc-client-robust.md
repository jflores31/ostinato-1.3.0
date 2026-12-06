# Brief de implementación — OST-016: cliente RPC robusto

- **Plan:** Plan Maestro, "Cierre de la Fase 1", Tarea 16 (Review Focus 7 y 8).
- **Riesgo (§34.7):** medio. Todas las llamadas de la GUI a drone pasan por `PbRpcChannel`. No hay dependencias nuevas, ni cambios de protocolo, ni tráfico de red: los tests usan un `QTcpServer` en `127.0.0.1:0`, y la comprobación manual es un Apply contra el drone local, que no transmite.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `ca7228a`.

## Objetivo
1. Un drone que acepta la conexión y deja de responder no deja la GUI esperando para siempre. Si una llamada lleva `RpcClient/CallTimeout` ms (30 s por defecto) sin avanzar, la GUI corta la conexión, lo dice en el log y reconecta.
2. Una respuesta, un error o una notificación de drone que declara más de 64 MiB se rechaza al llegar su cabecera, sin reservar memoria ni esperar el cuerpo.
3. La cola de llamadas tiene un límite real también en Release.
4. Ningún mensaje de drone hace que el cliente desreferencie un puntero nulo, y una llamada hecha sin conexión no deja el canal bloqueado.

## Comportamiento actual (evidencia del scout, comprobada por Opus)
Las líneas son de `rpc/pbrpcchannel.cpp` salvo que se diga otra cosa.

- **Una llamada cada vez.** `CallMethod` (`:94-169`) encola si hay una pendiente (`:105-126`). El único límite es `Q_ASSERT(pendingCallList.size() < 100)` (`:123`), que no existe en Release. Si no hay ninguna pendiente:
  - guarda `method`, `controller`, `done` y `response` y pone `isPending = true` (`:140-145`);
  - escribe la cabecera con `mpSocket->write` (`:164`) y el cuerpo con `outStream` (`:165-168`).
- **`CallMethod` no mira el estado del socket.** Una llamada sin conexión deja `isPending = true` y ningún `done` se ejecuta nunca: todas las llamadas siguientes van a la cola, también el `checkVersion` de la reconexión (`client/portgroup.cpp:179`). Además, la escritura falla y, según el código de protobuf 3.21 (no comprobado en ejecución), un `CopyingOutputStreamAdaptor` que falla una vez ya no escribe nada más (`rpc/pbqtio.h:27-32` devuelve `false`).
- **Ninguna llamada caduca.** No hay ningún `QTimer` en `rpc/pbrpcchannel.*`.
- **Cabecera de 8 bytes** (`rpc/pbrpccommon.h:27-39`): tipo (2), método o tipo de notificación (2) y longitud del cuerpo (4). Se lee en `:179-204`. `len` (`:195`) no se limita antes de acumular el cuerpo:
  - RESPONSE en `buffer` (`:276-287`);
  - ERROR en `errorBuf` (`:333-344`);
  - NOTIFY con `ParseFromBoundedZeroCopyStream` (`:387-388`);
  - BINBLOB se escribe en el `QIODevice` del controller (`:213-228`). Es la descarga de captura: `controller->setBinaryBlob(capFile)` en `client/portgroup.cpp:1750`, un archivo, no memoria.
- **Punteros nulos:**
  - BINBLOB usa `controller` (`:213`) antes de mirar `isPending` (`:242`). Sin llamada pendiente, `controller` es `NULL`. Con una llamada sin blob, `blob` es `NULL` y solo lo para un `Q_ASSERT` (`:214`).
  - ERROR llama a `SetFailed` sobre `controller` (`:356-357`) antes de mirar `isPending` y el método (`:362-373`).
- **Respuesta completa:** `done->Run()` (`:431`) y después se limpia el estado (`:433-438`). Si hay llamadas en cola, se envía la siguiente (`:440-451`).
- **Abort por datos no válidos** (tipo desconocido, `:413-427`):
  - `emit error(QAbstractSocket::SslInvalidUserDataError)` y `mpSocket->abort()` (`:418-419`);
  - se crea un `inStream` nuevo (`:421-426`).
  - PortGroup lo registra como "Bad data received" y deja de reconectar (`client/portgroup.cpp:285-293`).
- **Desconexión** (`:489-502`): limpia la llamada pendiente y la cola, pero no ejecuta ningún `done`. Tampoco limpia `cumLen`, `buffer` ni `errorBuf` (`rpc/pbrpcchannel.h:80-82`), ni crea `inStream` y `outStream` nuevos.
  - Un corte a mitad de respuesta deja bytes y un `cumLen` viejos.
  - La primera respuesta de la conexión siguiente, el `checkVersion`, se leería mal.
- **PortGroup:**
  - crea el canal en `client/portgroup.cpp:69-71` y conecta sus señales en `:75-87`;
  - `connectToHost()` pone `reconnect = true` (`client/portgroup.h:84-93`);
  - al desconectarse (`client/portgroup.cpp:242-275`) borra los puertos, restaura la UI si había un Apply en curso (`:256-264`), pone `isGetStatsPending_ = false` (`:266`) y, si `reconnect`, arranca la reconexión (`:268-274`): de 2 s a 60 s (`:138-145`), y vuelve a 2 s en cada conexión (`:172`).
- **Cuántas llamadas se encolan de verdad.** Al conectar, `getDeviceGroupIdList()` y `getStreamIdList()` (`client/portgroup.cpp:476-477`) hacen una llamada por puerto (`:1057-1071`, `:1370-1387`): son 2N llamadas seguidas con N puertos. Un Apply de un puerto hace unas 10 (`:525-675`). **Con el límite de 100 del plan, un drone con más de 50 puertos fallaría al conectar.**
- **Ajustes de la GUI** (`client/settings.h:28-89`): constantes `kXxxKey` y `kXxxDefaultValue`, con secciones `Seccion/Clave` (`LastUse/...`, `mainWindow/...`).
- **Límite que ya existe** (`rpc/rpcmsglimit.h:31`, `:43-46`): `kMaxRpcMsgLen` (64 MiB) y `rpcMessageLengthAcceptable(len, compatCheckDone)`. Lo usa el servidor (`rpc/rpcconn.cpp:289-304`); el cliente no lo incluye.
- **Tests:**
  - No hay ninguno que pase un mensaje por `CallMethod`.
  - `tests/tst_signalconnections.cpp:164-175` crea un `PbRpcChannel` y espera su señal `error`.
  - El servicio está en `common/protocol.proto`:
    - `checkVersion` toma `VersionInfo`, con `version` obligatorio (`:24-27`);
    - devuelve `VersionCompatibility`, con `result` obligatorio y `notes` opcional (`:29-36`).

## Comportamiento deseado

### 1. Temporizador de llamada (`rpc/pbrpcchannel.h`, `rpc/pbrpcchannel.cpp`)

Interfaz pública nueva:

```cpp
// Longest time a call may go without progress: no byte written to or
// read from drone. Then callTimedOut() is emitted and the connection
// is aborted. 0 (or less) means no limit, the default.
void setCallTimeout(int msecs);
int callTimeout() const;

signals:
    void callTimedOut(int methodId);
```

- **Es un temporizador de inactividad, no de tiempo total.** Así no corta la descarga de una captura grande, que puede tardar minutos pero no deja de avanzar. Esto se aparta del plan, que medía desde el envío hasta la respuesta completa. El motivo es el BINBLOB (`client/portgroup.cpp:1750`).
- Es un `QTimer` de un solo disparo, hijo del canal o miembro suyo.
- **Arranca** al terminar de escribir la petición en `CallMethod`, después de `outStream->Flush()`, si `callTimeout() > 0`. Una llamada en cola no lo arranca: lo hace al enviarse (`:440-451`).
- **Se reinicia**, si hay una llamada pendiente y el timeout es mayor que 0:
  - al entrar en `on_mpSocket_readyRead`;
  - con cada `bytesWritten` del socket. Una petición de 16 MiB por un enlace lento sigue avanzando.
- **Se para:**
  - justo antes de `done->Run()` (`:431`), porque ese `done` puede enviar la llamada siguiente;
  - en la desconexión.
- **Al vencer**, si hay una llamada pendiente:
  1. un `qWarning` con el método y el servidor;
  2. `emit callTimedOut(pendingMethodId)`;
  3. `mpSocket->abort()`.

  Si el socket no estaba conectado, `abort()` no emite `disconnected()`. Por eso, después del abort, el estado pendiente y la cola se limpian también aquí (lo mismo que en la desconexión, de forma que hacerlo dos veces no tiene efecto). **No se emite `error()`:** `SslInvalidUserDataError` haría que PortGroup dejara de reconectar.
- **`setCallTimeout`:** un valor menor que 0 cuenta como 0. Con 0 se para el temporizador en ese momento. Un valor nuevo vale desde el siguiente arranque o reinicio.

### 2. Límite de longitud al llegar la cabecera
- Justo después de leer `type`, `methodId` y `len` (`:193-195`), y antes de `parsing = true`: si `type` es RESPONSE, ERROR o NOTIFY y `!rpcMessageLengthAcceptable(len, true)`:
  - `qWarning("RPC message from %s:%u too large (%u bytes; limit %u bytes)", ...)`;
  - el mismo abort que el tipo desconocido (`:418-427`): `emit error(QAbstractSocket::SslInvalidUserDataError)`, `abort()`, `inStream` nuevo y salida sin tocar `msg`.

  Se puede sacar a un método privado común, por ejemplo `abortBadData()`.
- **BINBLOB no tiene límite:** se escribe en el `QIODevice` del controller, nunca en memoria.
- Se usa `compatCheckDone = true`: el cliente no tiene el estado previo a `checkVersion` del servidor.
- `#include "rpcmsglimit.h"`.

### 3. Mensajes inesperados sin punteros nulos
Se aplica el mismo abort que en el punto 2 cuando:
- llega un **BINBLOB** sin llamada pendiente, o para otro método, o para una llamada cuyo controller no tiene blob (`binaryBlob() == nullptr`). Se comprueba antes de usar `controller`, en lugar del `Q_ASSERT` de `:214`;
- llega un **ERROR** sin llamada pendiente, o para otro método. Se comprueba al llegar la cabecera, antes de acumular nada y antes de `SetFailed`.

Una RESPONSE sin llamada pendiente, o para otro método, sigue como hoy (`:262-273`, `_error_exit`).

### 4. Cola acotada y llamadas sin conexión
- En `rpc/pbrpcchannel.h`: `constexpr int kMaxPendingRpcCalls = 1000;`, con un comentario.
  - **El plan decía 100.** Con 100 fallaría la conexión con un drone de más de 50 puertos (2 llamadas por puerto al conectar: `client/portgroup.cpp:476-477`, `:1059`, `:1375`). Con 1000 caben 499 puertos.
  - El límite es solo una red de seguridad: con el temporizador, la cola se vacía al cortar la conexión.
- Si la cola ya tiene `kMaxPendingRpcCalls` llamadas, en lugar del `Q_ASSERT` (`:123`):
  - un `qWarning`;
  - `controller->SetFailed(...)`, con un texto que diga que la llamada no se envió porque ya hay N esperando a drone;
  - `done->Run()` y `return`.

  Es el mismo patrón que "Required fields missing" (`:128-138`): el `done` se ejecuta dentro de `CallMethod`.
- **Si `mpSocket->state() != QAbstractSocket::ConnectedState`** al principio de `CallMethod`, antes de encolar o enviar: `controller->SetFailed("Not connected to drone")` (o un texto equivalente), `done->Run()` y `return`. Así nunca se escribe en un socket cerrado ni queda `isPending` sin respuesta posible.

### 5. Estado limpio en cada conexión
En `on_mpSocket_disconnected` (`:489-502`), además de lo que ya hace:
- para el temporizador;
- `cumLen = 0` y vacía `buffer` y `errorBuf`;
- crea `inStream` y `outStream` nuevos, como `:421-426` y el constructor (`:42-47`), para que no sobrevivan bytes ni errores de la conexión anterior.

`on_mpSocket_disconnected` puede llegar de forma síncrona dentro de `on_mpSocket_readyRead`, desde el `abort()` de los puntos 2 y 3 o desde un `done` que llame a `tearDown()`. Después de eso, `on_mpSocket_readyRead` no debe usar `msg` ni un puntero viejo a `inStream`. El abort sale por `_exit2`, como hoy.

### 6. PortGroup y ajuste (`client/settings.h`, `client/portgroup.h`, `client/portgroup.cpp`)
- En `client/settings.h`:

  ```cpp
  // Longest time drone may make no progress on a call (no byte sent or
  // received) before the GUI drops the connection and reconnects; ms,
  // 0 = no limit
  const QString kRpcCallTimeoutKey("RpcClient/CallTimeout");
  const int kRpcCallTimeoutDefaultValue = 30000;
  ```

  El valor por defecto es provisional: Opus lo comprueba en la comprobación manual y lo sube si hace falta.
- En el constructor de `PortGroup`, después de crear el canal:
  - lee la clave con `toInt(&ok)`; si `!ok` o el valor es menor que 0, usa el valor por defecto (un texto erróneo no debe desactivar el timeout);
  - llama a `rpcChannel->setCallTimeout(...)`;
  - conecta `callTimedOut` a un slot nuevo, `on_rpcChannel_callTimedOut(int methodId)`, con la sintaxis de puntero a miembro.
- El slot registra con `logWarn(id(), ...)`: `No reply from drone to <método> in <N> s: closing the connection`.
  - El nombre sale de `OstProto::OstService::descriptor()->method(methodId)->name()` si `methodId` está en rango; si no, `method <id>`.
  - `<N>` son los segundos de `rpcChannel->callTimeout()`.
  - Después siguen los logs que ya existen: "PortGroup disconnected" y "Reconnect attempt after 2s", porque `reconnect` sigue a `true`.

### 7. Documentación
- `docs/next/SECURITY_MODEL.md:28`, la fila "RPC client reading":
  - citas `ruta:línea` del código nuevo;
  - qué hay ahora: respuestas, errores y notificaciones de más de 64 MiB rechazados al llegar la cabecera; BINBLOB sin límite porque va a un archivo; una llamada sin avance durante `RpcClient/CallTimeout` ms (30 s) corta la conexión y la GUI reconecta; como mucho 1000 llamadas en cola;
  - columna Phase: "done in OST-016".
- `README.md`: una viñeta nueva después de "Portable mode" (`:36`), en inglés y con el estilo del README:
  - si drone pasa 30 s sin responder a una llamada (ni un byte en ningún sentido), la GUI cierra la conexión, lo dice en el log y reconecta;
  - el tiempo se cambia con `CallTimeout=<ms>` en `[RpcClient]` de `ostinato.ini` (o `HKCU\Software\Ostinato\Ostinato\RpcClient` en el registro), y 0 lo desactiva.

## Alcance permitido
- `rpc/pbrpcchannel.h`, `rpc/pbrpcchannel.cpp`
- `client/settings.h` (solo la clave y su valor por defecto)
- `client/portgroup.h`, `client/portgroup.cpp` (solo el constructor, el slot nuevo y su declaración)
- `tests/tst_pbrpcchannel.cpp` (nuevo), `tests/CMakeLists.txt` (solo el `ost_add_test` nuevo)
- `docs/next/SECURITY_MODEL.md` (solo la fila de `:28`)
- `README.md` (solo la viñeta nueva)

## Fuera de alcance
Hallazgos que se anotan para una tarea siguiente (OST-016b, "framing del cliente"), porque cambian la lectura de la cabecera y del cuerpo:
- **Cabecera partida.** Si quedan menos de 8 bytes:
  - `:187-191` los devuelve con `BackUp`, y `_exit` (`:463-469`) los vuelve a leer y los pierde sin `BackUp`;
  - aunque se devolvieran, `CopyingInputStreamAdaptor::Next` devuelve primero solo los bytes devueltos, así que una cabecera partida entre dos bloques nunca se leería entera;
  - hace falta acumular la cabecera como se acumula el cuerpo.
- **Notificación partida.** `ParseFromBoundedZeroCopyStream` (`:388`) no espera a que llegue el cuerpo entero.
- **RESPONSE inesperada.** `_error_exit` (`:455-456`) hace `Skip(len)` con lo que haya llegado, no con el cuerpo entero.

Fuera de alcance por otros motivos:
- **Los `done` de las llamadas cortadas** por una desconexión no se ejecutan, y sus controllers y closures se pierden. Pasa ya hoy (`:489-502`). Ejecutarlos con `SetFailed` haría correr todos los callbacks de PortGroup tras borrar los puertos. Va con la capa RPC nueva (OST-303).
- `client/portgroup.cpp:2040-2065` (`getStreamStats` sin guarda de pendiente y con índice de lista).
- La interfaz de Preferences: el ajuste solo se cambia en `ostinato.ini` o en el registro.
- `rpc/rpcconn.*`, `rpc/rpcserver.*` y drone.
- `CLAUDE.md` y la skill `ostinato-build-windows`.

## Interfaces y compatibilidad
- **C++/Qt/API:**
  - nuevos `PbRpcChannel::setCallTimeout(int)`, `callTimeout() const`, la señal `callTimedOut(int)` y `kMaxPendingRpcCalls`;
  - `PortGroup::on_rpcChannel_callTimedOut(int)`;
  - las firmas que ya existen no cambian.
- **Protobuf y protocolo en el cable:** ninguno.
- **Sesiones y PCAP:** ninguno.
- **Windows y Linux:** el mismo código; nada propio de una plataforma.
- **Compatibilidad hacia atrás:**
  - una llamada sin avance durante 30 s ahora corta la conexión y se reconecta;
  - con `CallTimeout=0` se vuelve al comportamiento de upstream;
  - una respuesta de más de 64 MiB, que hoy se aceptaría, ahora corta la conexión sin reconectar, como los demás datos no válidos.

## Dependencias y licencia
- **Dependencia nueva o cambiada:** ninguna. El test enlaza `pbrpc`, `ostproto` y `Qt6::Network`, que el proyecto ya usa (`rpc/CMakeLists.txt:18`).
- **Aprobación:** no hace falta por dependencias.

## Tests
- **Unitarios en `tests/tst_pbrpcchannel.cpp`** (nuevo, cabecera GPL del repo sin línea de copyright, `QTEST_GUILESS_MAIN`).
  - Un servidor de prueba: `QTcpServer` en `QHostAddress::LocalHost`, puerto 0. El canal se conecta a `127.0.0.1:serverPort()`, y el test toma el socket con `nextPendingConnection()`.
  - Llamadas reales: `OstProto::OstService::descriptor()->FindMethodByName("checkVersion")`, con `VersionInfo` (`version` fijado) y `VersionCompatibility`. Ambos van dentro de un `PbRpcController`, que es su dueño.
  - El `done` es un `google::protobuf::Closure` propio que anota que se ejecutó, sin borrarse a sí mismo.
  - Un helper construye los mensajes: cabecera big-endian (tipo, método, longitud) más el cuerpo, con una longitud que se puede forzar.
  - Ningún test puede depender de tiempos ajustados: márgenes de al menos 3x.

  | Slot | Qué comprueba |
  |---|---|
  | `silentServerTimesOut` | `setCallTimeout(200)`. El servidor lee y no responde. `callTimedOut` llega en menos de 2 s, con el índice de `checkVersion`; después llega `disconnected`; el `done` no se ejecutó; el estado es `UnconnectedState` |
  | `normalReplyStopsTimer` | `setCallTimeout(300)`. Respuesta inmediata. El `done` se ejecuta sin `Failed()` y con `result == kCompatible`; tras esperar 900 ms no hubo `callTimedOut` y sigue conectado |
  | `steadyReplyDoesNotTimeOut` | `setCallTimeout(1000)`. La respuesta (con `notes` de unos 60 bytes) se envía en 6 trozos separados 200 ms, más de 1 s en total. No hay `callTimedOut`; el `done` se ejecuta sin `Failed()` y `notes` llega entero |
  | `oversizedMessageAborts` (con datos: `response`, `error`, `notify`) | El servidor envía solo una cabecera con longitud `kMaxRpcMsgLen + 1` y sin cuerpo; en `response` y `error`, con una llamada pendiente del mismo método. En menos de 2 s: `error(SslInvalidUserDataError)` y `disconnected`; el `done` no se ejecutó |
  | `binaryBlobIsNotLengthLimited` | Una llamada pendiente cuyo controller tiene un `QBuffer` como blob (`setBinaryBlob`). El servidor envía una cabecera BINBLOB de longitud `kMaxRpcMsgLen + 1` y 100 bytes. Tras 500 ms no hay `error` ni desconexión, y el `QBuffer` tiene esos 100 bytes |
  | `unexpectedMessageAborts` (con datos: `errorWithoutCall`, `blobWithoutCall`, `blobWithoutDevice`) | ERROR o BINBLOB sin llamada pendiente, o BINBLOB para una llamada sin blob. `error(SslInvalidUserDataError)` y `disconnected`, sin caída del proceso |
  | `pendingQueueIsBounded` | El servidor no responde y el timeout es 0. Una llamada en vuelo y `kMaxPendingRpcCalls` en cola, ninguna con `done` ejecutado. La siguiente ejecuta su `done` dentro de `CallMethod`, con `Failed()` y un `ErrorString()` no vacío. Las de antes siguen sin `done` |
  | `callWhileUnconnectedFailsAtOnce` | Sin `establish()`: `CallMethod` ejecuta el `done` en el acto con `Failed()`. Después, `establish()` y una llamada normal con respuesta funcionan |
  | `timeoutMidResponseLeavesNoStaleState` | `setCallTimeout(200)`. El servidor envía la cabecera y la mitad del cuerpo, y calla: `callTimedOut` y `disconnected`. Después, `establish()` otra vez sobre el mismo servidor, una llamada nueva y una respuesta completa: el `done` se ejecuta sin `Failed()` y con los valores enviados |

- **CMake:** `ost_add_test(tst_pbrpcchannel LIBS pbrpc ostproto Qt6::Network)`. Si el enlace pide los símbolos de la aplicación, se añaden `SOURCES linkstubs.cpp` y `ostversion`, como `tst_userscript`. En un comentario de una línea: qué prueba.
- **Regresión:** los 19 tests actuales de ctest, también `tst_signalconnections`, que usa `PbRpcChannel`.
- **Windows:** build completo sin avisos nuevos y `ctest --preset msvc-release`.
- **Linux:** en WSL, `cmake --build --preset linux-release` y `ctest --preset linux-release`. Si WSL no está disponible, dilo con la salida real.
- **Comprobación manual: la hace Opus, no tú.** Sin tráfico; el Apply no transmite.
  1. Instalación limpia en `out/live-test/ost016`, con un `bin/ostinato.ini` y un `bin/drone.ini` con `[PortList]` `Include=Adapter for loopback traffic capture`.
  2. 10 000 streams en el puerto de loopback, de una importación PCAP (un PCAP de 10 000 paquetes generado sin red) o de una sesión `.ossn` generada, y Apply.
  3. Con el valor por defecto, el log no dice "No reply from drone", y "All port changes applied - in X s" da el tiempo total, que es una cota superior de la llamada más lenta.
     - Si X ≤ 3 s, los 30 s dan un margen de 10x o más.
     - Si no, se acota la llamada más lenta bajando `CallTimeout` en `ostinato.ini`, y el valor por defecto pasa a 10 veces esa llamada, redondeado a 10 s.
  4. Con `CallTimeout=1` en `ostinato.ini` (1 ms), una llamada corta la conexión: el log muestra "No reply from drone to ...", "PortGroup disconnected" y "Reconnect attempt after 2s", y la GUI vuelve a conectarse.

## Criterios de aceptación
- [x] Antes de implementar, `tst_pbrpcchannel` no compila o falla por los casos nuevos (`setCallTimeout`, `callTimedOut` o `kMaxPendingRpcCalls` no existen). Se muestra la salida. (Informe del implementer: errores de compilación solo por esos cuatro nombres.)
- [x] Pasan los 9 slots de `tst_pbrpcchannel`, con todas sus filas de datos (`Totals: 16 passed, 0 failed`).
- [x] `ctest --preset msvc-release`: 20/20, con la salida real. Ningún aviso de compilación nuevo respecto a la base (solo el C4805 de `client/streamconfigdialog.cpp:857`, que ya estaba).
- [x] `ctest --preset linux-release` en WSL en verde (20/20). Los dos avisos de GCC en `rpc/pbrpcchannel.cpp:218` y `:242` son líneas de upstream.
- [x] No queda ningún `Q_ASSERT` como única protección en los caminos tocados (`:123`, `:214`).
- [x] `SECURITY_MODEL.md` y el README describen el comportamiento nuevo, con citas `ruta:línea` que existen (corregidas por Opus en la revisión).
- [x] No se modificó ningún archivo fuera del alcance. Archivos en LF; el código y la documentación en inglés, en ASCII salvo los caracteres que el README ya tenía.
- [x] Comandos de test exactos y resultados reales en el informe.

## Riesgos y rollback
- **Un timeout falso** si drone pasa más de 30 s sin avanzar en una llamada legítima. La comprobación manual mide el Apply más pesado; `CallTimeout` se puede subir o poner a 0.
- **Un bucle de eventos de la GUI bloqueado más que el timeout** con una llamada en vuelo podría dar un timeout falso: el evento del temporizador puede llegar antes que el `readyRead` pendiente. Con 30 s y sin operaciones síncronas largas de la GUI durante una llamada, el riesgo es bajo. Se anota.
- **Un `done` que ahora se ejecuta dentro de `CallMethod`** (cola llena o sin conexión) es un camino que ya existía para "Required fields missing". Los callbacks de PortGroup miran `Failed()`.
- **Un drone colgado que sigue aceptando conexiones** se reconecta cada 30 s + 2 s, porque `reconnectAfter` vuelve a 2 s en cada conexión (`client/portgroup.cpp:172`). No es una tormenta de conexiones.
- **Un servidor malicioso** puede enviar un byte cada 29 s para que la llamada no caduque. El modelo de amenaza aquí es un drone colgado, no uno hostil, que queda para la autenticación y TLS (OST-018, OST-301/303).
- **Rollback:** `git revert` del commit de OST-016.

## Resultados (revisión de Opus, 2026-12-05)
- **Build y tests, ejecutados por Opus:**
  - Windows: `cmake --build --preset msvc-release` recompilando `rpc/pbrpcchannel.cpp`, `client/portgroup.cpp` y `tests/tst_pbrpcchannel.cpp`, sin avisos en ellos. `ctest --preset msvc-release`: `100% tests passed, 0 tests failed out of 20`; `tst_pbrpcchannel` tardó 5,16 s.
  - WSL: `ctest --preset linux-release`: `100% tests passed, 0 tests failed out of 20`; `tst_pbrpcchannel` tardó 4,11 s.
- **`qt-cpp-review`, linter:** solo reglas de estilo, que se aceptan:
  - `TMO-1`, ms en `int`: es lo mismo que usa `QTimer` y el resto de `PortGroup`;
  - `DEP-7`, `qMax`, y `VAR-3`, inicialización con llaves: estilo del repo;
  - `DEP-10`, `QSignalSpy::count()`.
  - El `ERR-1` de `tst_pbrpcchannel.cpp:297` es un falso positivo: `open()` va dentro de `QVERIFY`.
- **`qt-cpp-review`, análisis por dominios** (hecho en la sesión, sin agentes): sin defectos.
  - **Propiedad:** `callTimer_` tiene padre. El destructor desconecta el socket antes de borrar los streams. `resetConnectionState()` se puede llamar dos veces.
  - **Reentrada:** `on_mpSocket_disconnected()` recrea `inStream` dentro de `on_mpSocket_readyRead()` (abort o un `done` que llama a `tearDown()`). Después de eso, `readyRead` solo usa miembros y no desreferencia punteros del stream antiguo.
  - **`done` síncrono** (sin conexión o con la cola llena): ningún llamador de `PortGroup` usa el controller después de la llamada al stub. Los puntos de entrada miran ya `state() != ConnectedState`.
  - **Tras un timeout:** `on_rpcChannel_disconnected()` pone `isGetStatsPending_` a false (`client/portgroup.cpp:276`) y restaura la GUI si había un Apply en curso, así que las estadísticas vuelven al reconectar.
- **`security-review`:**
  - RESPONSE, ERROR y NOTIFY quedan limitados a 64 MiB al llegar la cabecera, antes de reservar nada.
  - ERROR y BINBLOB solo se aceptan como respuesta a la llamada en vuelo; BINBLOB, además, con un dispositivo.
  - Un tipo desconocido cierra la conexión.
  - Los logs solo llevan nombres de método, host y puerto.
  - Un valor no numérico o negativo en `CallTimeout` usa el valor por defecto en vez de quitar el límite.
  - Pendiente, anotado: el framing de OST-016b, y un servidor hostil que envíe un byte cada 29 s, que queda para OST-018 y OST-301/303.
- **Correcciones de Opus en la revisión** (solo documentación):
  - la ruta del registro en el README y en este brief es `HKCU\Software\Ostinato\Ostinato\RpcClient`, comprobado en el registro (`QSettings` con organización y aplicación "Ostinato");
  - las citas de `SECURITY_MODEL.md:28` pasan a `:306-337`, `:83-96`, `:190-202`, `:179-188` y `client/portgroup.cpp:73-81`;
  - la fila nombra lo pendiente de OST-016b.
- **Comprobación manual, sin tráfico** (instalación en `out/live-test/ost016`, `bin/drone.ini` con el `PortList` de solo loopback, drone a mano con `-a 127.0.0.1`, que escuchaba solo en `127.0.0.1:7878`, y la GUI con `-c <sesión>`):
  1. **Sesión de 10 000 streams** (`out/live-test/ost016-10k.ossn`, 15,5 MB, generada sin red) con `CallTimeout=2000`.
     - Abrir la sesión hace las mismas llamadas que un Apply: `deleteStream`, `modifyPort`, `addStream`, `modifyStream` de unos 15 MB y `build`.
     - El log solo dice "PortGroup connected", sin "No reply from drone" ni desconexiones.
     - Una sonda de solo lectura (`checkVersion` + `getStreamIdList`) confirmó `port 0: 10000 streams, ids 1..10000` en drone.
     - Ninguna llamada pasó 2 s sin progreso, así que el valor por defecto de 30 s da un margen de más de 15x y se mantiene.
     - Esta cota es más estricta que el tiempo total de "All port changes applied", que al abrir una sesión no se registra.
  2. **`CallTimeout=1`**, con la sesión de 3 streams. Log, en orden:
     - 20:03:46.806 "No reply from drone to checkVersion in 0.001 s: closing the connection"
     - 20:03:46.812 "PortGroup disconnected"
     - 20:03:46.815 "Reconnect attempt after 2s"
     - 20:03:48.826 "PortGroup connected"
     - 20:03:48.847 "No reply from drone to getStreamIdList in 0.001 s: closing the connection"

     La GUI se cerró por UIA (File → Exit) y drone con `Stop-Process`.
- **Veredicto: PASS.**

## Aprobaciones
- Revisión de Opus: PASS (2026-12-05), detalles en "Resultados".
- Aprobación del usuario: **no hace falta.** El riesgo es medio, sin dependencias, descargas, `sudo`, red real, push ni release. El usuario pidió empezar OST-016 ("Si", 2026-12-05). Desviaciones del plan, explicadas arriba y comunicadas al usuario:
  - el temporizador es de inactividad, no de tiempo total;
  - el límite de la cola es 1000, no 100;
  - se añaden los puntos 3, 4 (sin conexión) y 5.
