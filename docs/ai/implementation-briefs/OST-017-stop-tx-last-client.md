# Brief de implementación — OST-017: parar la transmisión al irse el último cliente (opcional)

- **Plan:** Plan Maestro, "Cierre de la Fase 1", Tarea 17; primera pieza de SEC-006. El usuario pidió empezarla ("Si continua", 2026-12-05), como respuesta a "¿Empiezo OST-017…?".
- **Riesgo (§34.7):** medio.
  - Toca el servidor RPC de drone y la parada de la transmisión.
  - La opción viene desactivada: sin ella, drone se comporta como upstream.
  - Los tests usan un `RpcServer` en `127.0.0.1:0`, sin tráfico.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `2040b39`.

## Objetivo
1. Opción de drone `RpcServer/StopTransmitOnLastDisconnect`, desactivada por defecto. Con ella activa, cuando se cierra la última conexión RPC, drone para la transmisión de todos los puertos que estén transmitiendo.
2. `RpcServer` cuenta las conexiones abiertas y avisa cuando llegan a 0.
3. Una conexión cuyo socket no se puede inicializar se cierra y avisa, como las demás, en vez de quedarse viva para siempre: si no, el recuento nunca bajaría.

## Comportamiento actual (evidencia del scout, comprobada por Opus)
Las líneas son de `2040b39`.

**Conexiones:**
- `RpcServer::incomingConnection()` (`rpc/rpcserver.cpp:63-85`), en el hilo principal: crea un `QThread` y un `RpcConnection` y mueve la conexión a ese hilo (`:65-69`).
  - `started` arranca `RpcConnection::start()` (`:71`).
  - El `closed()` de la conexión para el hilo (`:75`), y el hilo se borra solo al terminar (`:78`).
  - El `closed()` de `RpcServer` también para los hilos (`:82`); solo se emite en el destructor (`:34-38`).
- `RpcConnection::start()` (`rpc/rpcconn.cpp:78-107`) corre en el hilo de la conexión.
  - Si `setSocketDescriptor()` falla (`:82-85`), registra un `qWarning` y vuelve: no conecta señales, no emite `closed()` y no se borra.
  - El hilo y el objeto se quedan vivos hasta que se cierra drone.
- `RpcConnection::on_clientSock_disconnected()` (`:244-252`): `deleteLater(); emit closed();`, una vez por conexión.
  - Llegan ahí el cierre del cliente y los cierres de drone, porque `sendRpcReply` hace `disconnectFromHost()` cuando `controller->Disconnect()` (`:198-200`). Esos cierres de drone son: un mensaje demasiado grande (`:295-304`), una llamada antes de `checkVersion` (`:329-335`) y una versión incompatible (`server/myservice.cpp:811`).
  - `on_clientSock_error()` (`:254-257`) solo registra.
- `RpcConnection` no tiene padre. Su destructor (`:60-76`) usa `clientSock`, que ya existe aunque `setSocketDescriptor()` falle; `inStream` y `outStream` empiezan en `NULL` (`:50-51`).

**Transmisión:**
- Las llamadas RPC corren en el hilo de cada conexión (`rpc/rpcconn.cpp:411-413`, llamada directa a `service->CallMethod`). `MyService` vive en el hilo principal (`server/drone.cpp:48`).
- `MyService::stopTransmit()` (`server/myservice.cpp:480-514`), para cada puerto pedido:
  - `portLock[portId]->lockForWrite()`, `portInfo[portId]->stopTransmit()` y `unlock()` (`:502-504`);
  - no mira antes `isTransmitOn()`.
- `portInfo` y `portLock` son privados y van en paralelo, con el mismo índice (`server/myservice.h:182-193`). `portLock` son `QReadWriteLock` recursivos (`server/myservice.cpp:56`).
- `AbstractPort::stopTransmit()` / `isTransmitOn()` (`server/abstractport.h:116-117`) no se protegen solas: el bloqueo lo pone quien llama.
- `PcapTxThread::stop()` (`server/pcaptxthread.cpp:470-482`):
  - si transmite, pone `stop_` y espera en un bucle de 10 ms a que el hilo de TX termine; como mucho, lo que tarde la cola o el paquete en curso. El hilo de TX no necesita al hilo principal para terminar (`:392-393`, `:436-452`);
  - si no transmite, registra `qWarning("Transmit stop requested but is not running!")` (`:479`).
- Nada para la transmisión al cerrarse un cliente: en OST-012 siguió a 1 paquete/s tras caer la GUI.

**Drone y ajustes:**
- `Drone` es un `QObject` (`server/drone.h:28-43`) con `rpcServer` y `service`, y una sección `private slots:` (`:37-38`).
- `Drone::init()` (`server/drone.cpp:62-92`) lee `RpcServer/Address` con `appSettings->value(kRpcServerAddress)` (`:65`), registra el servicio (`:82`) y conecta las notificaciones (`:88-89`).
- Sin `-d`, el gestor de mensajes de drone descarta los avisos. Por eso los errores de arranque van a `stderr` con `fprintf` (`server/drone.cpp:73-77`).
- `server/settings.h:34-37`: la sección RpcServer solo tiene `kRpcServerAddress("RpcServer/Address")`.

**Tests de hoy:**
- No hay test de `RpcServer` ni de `RpcConnection`.
- `tst_pbrpcchannel` enlaza `pbrpc ostproto Qt6::Network` (`tests/CMakeLists.txt:139-140`). `pbrpc` contiene `rpcserver.cpp` y `rpcconn.cpp` (`rpc/CMakeLists.txt:2-18`).
- `OstProto::OstService` viene de `common/protocol.proto:369`, con `cc_generic_services` (`:21`): sus métodos tienen una implementación por defecto, así que una subclase vacía se puede instanciar.

## Comportamiento deseado
**`RpcServer`** (`rpc/rpcserver.h`, `rpc/rpcserver.cpp`):
- Miembro privado `int connections_ = 0;`.
- `int connectionCount() const`: las conexiones abiertas.
- Señal `void lastClientDisconnected();`.
- En `incomingConnection()`: `connections_++` y `connect(conn, &RpcConnection::closed, this, &RpcServer::onConnectionClosed)`. Es automática, así que va en cola, porque `conn` emite desde su hilo.
- Slot privado `onConnectionClosed()`, en el hilo principal:
  - baja `connections_`, sin pasar de 0, con un `Q_ASSERT(connections_ > 0)`;
  - si llega a 0, emite `lastClientDisconnected()`.
- Las conexiones que ya existen siguen igual. Las nuevas pueden ir con punteros a miembro.

**`RpcConnection::start()`** (`rpc/rpcconn.cpp:82-85`): si `setSocketDescriptor()` falla, conserva el `qWarning` y después hace `deleteLater(); emit closed();` antes de `return`. Igual que un cierre normal, así el hilo termina y el recuento baja.

**`MyService`** (`server/myservice.h`, `server/myservice.cpp`):
- Método público nuevo `int stopTransmitOnAllPorts();`.
- Para cada índice de `portInfo`, con su `portLock` en escritura:
  - si `isTransmitOn()`, llama a `stopTransmit()` y cuenta el puerto;
  - después, `unlock()`.
- Devuelve cuántos puertos paró.
- Mirar `isTransmitOn()` evita el aviso de `pcaptxthread.cpp:479`.
- Corre en el hilo principal; espera, como mucho, lo que tarde la cola en curso de cada puerto.

**Ajuste** (`server/settings.h`): `const QString kRpcServerStopTxOnLastDisconnect("RpcServer/StopTransmitOnLastDisconnect");`, debajo de `kRpcServerAddress`.

**`Drone`** (`server/drone.h`, `server/drone.cpp`):
- En `init()`, después de conectar las notificaciones (`:88-89`), lee el ajuste con `appSettings->value(kRpcServerStopTxOnLastDisconnect, false).toBool()`.
- Si está activo:
  - conecta `rpcServer` `&RpcServer::lastClientDisconnected` con un slot privado nuevo, `Drone::onLastClientDisconnected()`. Es una conexión directa, porque los dos viven en el hilo principal: entre el recuento a 0 y la parada no puede entrar otra conexión;
  - escribe en `stderr` (`fprintf` + `fflush`, como `:73-77`) una línea: `Transmit stops when the last client disconnects (RpcServer/StopTransmitOnLastDisconnect)`.
- `onLastClientDisconnected()`:
  - `const int n = service->stopTransmitOnAllPorts();`
  - si `n > 0`, escribe en `stderr` `Last client disconnected: stopped transmit on %d port(s)`; si no, solo un `qDebug`.
- Sin el ajuste, no conecta nada: drone sigue como upstream.

**Documentación:**
- `README.md:34`: después de la frase de `Address=` bajo `[RpcServer]`, una frase en inglés:
  - `StopTransmitOnLastDisconnect=true` en `[RpcServer]` para la transmisión de todos los puertos cuando se cierra la última conexión RPC;
  - por defecto está desactivado, para que una prueba larga siga sin GUI.
- `docs/next/SECURITY_MODEL.md:81-87`, tabla "Other keys of `drone.ini`": fila nueva `RpcServer/StopTransmitOnLastDisconnect`, con su uso y su evidencia (`server/drone.cpp`, `rpc/rpcserver.cpp`, `server/settings.h`, con las líneas finales).

**Lo que no cambia:**
- el protocolo y el `.proto`;
- la GUI;
- el comportamiento por defecto de drone;
- los mensajes que ya existían;
- cómo se crean y se borran las conexiones y los hilos, salvo el camino del socket que falla.

## Alcance permitido
- `rpc/rpcserver.h`, `rpc/rpcserver.cpp`
- `rpc/rpcconn.cpp`: solo el camino de fallo de `start()`
- `server/settings.h`, `server/myservice.h`, `server/myservice.cpp` (solo el método nuevo), `server/drone.h`, `server/drone.cpp`
- `tests/tst_rpcserver.cpp` (nuevo, con la cabecera GPL de `tests/tst_pbrpcchannel.cpp:1-16`) y su regla en `tests/CMakeLists.txt`
- `README.md` y `docs/next/SECURITY_MODEL.md`, solo lo de arriba

## Fuera de alcance
- Parar la captura, o parar al cerrar drone: `~RpcServer` no cierra las conexiones (`rpc/rpcserver.cpp:34-38`).
- Parar solo los puertos de un cliente: drone no sabe qué cliente usa cada puerto. Eso son los leases (AUT-005) y el watchdog (SEC-006).
- Cerrar el descriptor nativo cuando `setSocketDescriptor()` falla.
- El `waitForDisconnected()` del destructor de `RpcConnection`.
- Los `volatile` de `PcapTxThread`.
- Los caminos de `qFatal` de `rpcconn.cpp`.

## Interfaces y compatibilidad
- **Nuevas:**
  - `RpcServer::lastClientDisconnected()`, `RpcServer::connectionCount() const` y el slot privado `RpcServer::onConnectionClosed()`;
  - `MyService::stopTransmitOnAllPorts()`;
  - `Drone::onLastClientDisconnected()`;
  - la constante `kRpcServerStopTxOnLastDisconnect`.
- Sin cambios de protocolo. Un `drone.ini` sin la clave funciona como antes.

## Dependencias y licencia
Ninguna nueva.

## Tests
Primero los tests, en `tests/tst_rpcserver.cpp`.

**Montaje:**
- Regla: `ost_add_test(tst_rpcserver LIBS pbrpc ostproto Qt6::Network)`, con un comentario como el de `tst_pbrpcchannel`.
- Un `class EmptyService : public OstProto::OstService {};`.
- Una subclase `class TestRpcServer : public RpcServer` que hace pública `incomingConnection` (`using RpcServer::incomingConnection;`). Se construye con `RpcServer(false)`, para no instalar el gestor de mensajes por conexión.
- `registerService(&service, QHostAddress::LocalHost, 0)`, y los clientes se conectan a `serverPort()`.
- Clientes: `QTcpSocket` locales.
- Para cerrar: `disconnectFromHost()`, y esperar a `UnconnectedState`.
- Las esperas con `QTRY_*`, como mucho 5 s.
- Tras cada recuento final, `QTest::qWait(200)` comprueba que no llega una señal de más.
- `cleanup()` cierra los sockets y borra el servidor.

| Slot | Montaje | Se espera |
|---|---|---|
| `lastOfTwoClientsSignalsOnce` | Dos clientes conectados; `QTRY_COMPARE(connectionCount(), 2)`. Se cierra el primero y luego el segundo | Tras el primero, `connectionCount() == 1` y 0 señales; tras el segundo, 1 señal, `connectionCount() == 0` y ninguna más |
| `reconnectAfterLastSignalsAgain` | Un cliente se conecta y cierra; otro se conecta y cierra | 1 señal tras el primer cierre; 2 tras el segundo |
| `serverSideCloseSignals` | Un cliente envía una petición de un método que no es `checkVersion` (cabecera de 8 bytes: tipo 1 = REQUEST, método 0 `getPortIdList`, longitud 0) antes de `checkVersion`, así que drone responde y cierra (`rpc/rpcconn.cpp:329-335`) | El cliente queda desconectado; 1 señal y `connectionCount() == 0` |
| `failedSocketDoesNotStickCount` | `incomingConnection(qintptr(-1))`: un descriptor no válido | 1 señal y `connectionCount() == 0`. Hoy falla, porque `start()` vuelve sin `closed()`. Si en alguna plataforma `setSocketDescriptor(-1)` no fallara, se informa con la salida real |

- **Regresión:** los 20 tests de ctest.
- **Windows:** build sin avisos nuevos y `ctest --preset msvc-release`.
- **Linux:** en WSL, `cmake --build --preset linux-release` y `ctest --preset linux-release`.
- `MyService::stopTransmitOnAllPorts()` y `Drone` no tienen test unitario, porque viven en el ejecutable `drone`. Los cubren la revisión de Opus y la prueba a mano.

## Comandos
Desde el shell de VS (`Launch-VsDevShell.ps1 -Arch amd64 -HostArch amd64 -SkipAutomaticLocation`):
```powershell
cmake --preset msvc-release
cmake --build --preset msvc-release
$env:PATH = "C:\Qt\6.12.1\msvc2022_64\bin;$env:PATH"; $env:QT_QPA_PLATFORM = 'offscreen'
.\out\build\msvc-release\tst_rpcserver.exe -o "<scratch>\tst_rpcserver.txt,txt"
ctest --preset msvc-release
```
- El `cmake --preset` hace falta porque `tests/CMakeLists.txt` cambia.
- Con `-o archivo,txt` la salida del test sale entera; la captura directa en PowerShell 5.1 sale vacía.
- En WSL: `wsl -d Ubuntu -- bash -lc "cd /mnt/d/Proyectos/ostinato-1.3.0/.claude/worktrees/next-fase1 && cmake --preset linux-release && cmake --build --preset linux-release && ctest --preset linux-release"`.

## Criterios de aceptación
- [x] Rojo antes de implementar, con la salida real: `tst_rpcserver` no compila sin la API nueva. En cuanto exista la API, sin el arreglo de `start()`, falla `failedSocketDoesNotStickCount`. Se dice cuáles fallaban y por qué. (El rojo por no compilar no se mostró; ver Resultados.)
- [x] Pasan los 4 slots de `tst_rpcserver`.
- [x] `ctest --preset msvc-release` 21/21, sin avisos de compilación nuevos.
- [x] `ctest --preset linux-release` en WSL en verde, o el motivo real de que no se pudiera.
- [x] Ningún archivo fuera del alcance. Archivos en LF y ASCII.
- [x] Comandos exactos y resultados reales en el informe.

## Riesgos y rollback
- **La parada corre en el hilo principal de drone:**
  - espera, como mucho, lo que tarde la cola en curso de cada puerto que transmite;
  - mientras tanto, una conexión nueva y las notificaciones esperan. Solo pasa cuando ya no queda ningún cliente.
- **Para todos los puertos, también los que dejó transmitiendo otro cliente que ya se fue.** Para eso está la opción: por defecto, drone sigue como upstream.
- **Un cliente que reconecta en seguida** (la GUI reconecta a los 2 s) encuentra la transmisión parada, si la opción está activa. Es lo que pide la opción.
- **Al cerrar drone** no se emite `closed()` de las conexiones vivas, así que no se para nada por esta vía (fuera de alcance).
- **Rollback:** `git revert` del commit de OST-017.

## Prueba a mano (Opus, con aprobación del usuario)
Es tráfico real en el adaptador de loopback de Npcap, así que necesita la aprobación del usuario justo antes.
- **Montaje:**
  - instalación en `out/live-test/ost017`, fuera de git;
  - `bin/drone.ini` con `PortList/Include` de solo loopback y `[RpcServer] StopTransmitOnLastDisconnect=true`;
  - drone arrancado a mano con `-a 127.0.0.1`.
- **Pasos:**
  1. La GUI se conecta.
  2. Un stream continuo a 10 paquetes/s en el loopback.
  3. Start y comprobación de que transmite.
  4. Se cierra la GUI.
- **Se espera:**
  - el `stderr` de drone dice `Last client disconnected: stopped transmit on 1 port(s)`;
  - al reconectar la GUI, el puerto no transmite y Sent Frames no sube.
- **Comprobación negativa:** sin la clave, al cerrar la GUI la transmisión sigue, como upstream.

## Resultados
**Implementer (Sonnet)**
- **Desviación:** escribió el test y las declaraciones de la API a la vez, así que el rojo por no compilar no se vio. El rojo que vale es el funcional.
- **Rojo**, con la API pero sin el arreglo de `start()`:
  - `FAIL! : ...failedSocketDoesNotStickCount() Compared values are not the same`, `Actual (last.count()): 0`, `Expected (1): 1`, `tst_rpcserver.cpp(140)`;
  - antes, `QWARN : Unable to initialize TCP socket for incoming connection`: `setSocketDescriptor(-1)` falla en Windows;
  - `Totals: 5 passed, 1 failed, 0 skipped`. Los otros 3 slots ya pasaban.
- **Verde:**
  - `tst_rpcserver`: `Totals: 6 passed, 0 failed` (los 4 slots más `initTestCase` y `cleanupTestCase`);
  - `ctest --preset msvc-release`: `100% tests passed, 0 tests failed out of 21`;
  - en WSL, `ctest --preset linux-release`: `100% tests passed, 0 tests failed out of 21`.
- **Avisos de compilación, ninguno en los archivos cambiados:**
  - MSVC: `client/streamconfigdialog.cpp(857)` C4805 y `server/portmanager.cpp(40,42)` C4273, que ya existían;
  - GCC: `ByteSize()` obsoleto en `rpc/rpcconn.cpp:178` y `:234`, que ya existía.
- **Ronda 2,** tras la revisión: `#include <memory>` sobraba y faltaba `<vector>`; `QTEST_MAIN` pasa a `QTEST_GUILESS_MAIN`, como `tst_pbrpcchannel`. Build sin avisos, `tst_rpcserver` 6 passed y ctest 21/21.

**Revisión de Opus**
- Diff leído entero:
  - `rpc/rpcserver.*` (+25), `rpc/rpcconn.cpp` (+4);
  - `server/drone.*` (+24), `server/myservice.*` (+21), `server/settings.h` (+2);
  - `tests/CMakeLists.txt` (+4), `tests/tst_rpcserver.cpp` (nuevo);
  - `README.md` y `docs/next/SECURITY_MODEL.md` (una frase y una fila).
  - Nada fuera del alcance.
- **Ejecutado por Opus:**
  - `tst_rpcserver` tres veces: `Totals: 6 passed, 0 failed` cada vez (1787, 1791 y 1793 ms);
  - `ctest --preset msvc-release`: `100% tests passed, 0 tests failed out of 21`;
  - LF, ASCII y `git diff --check` limpios.
- **qt-cpp-review:**
  - el linter solo da DEP-10 (`QSignalSpy::count()`) en el test;
  - `connections_` solo se toca en el hilo principal, porque `incomingConnection` corre ahí y `closed()` llega en cola;
  - la conexión al slot se hace antes de `thread->start()`, así que no se pierde la señal;
  - el camino de fallo libera el hilo y el objeto: el destructor usa `clientSock`, que existe, y `inStream`/`outStream` son `NULL`;
  - `stopTransmitOnAllPorts()` bloquea como `stopTransmit`;
  - las citas de `SECURITY_MODEL.md` son correctas.
- **security-review:**
  - una clave de INI nueva, booleana y desactivada por defecto;
  - ninguna entrada de red nueva;
  - quien llega al puerto ya podía parar la transmisión por RPC, así que la opción no le da nada nuevo;
  - el arreglo de `start()` quita una fuga de hilo y objeto por conexión.

**Prueba a mano (Opus, por UIA; aprobada por el usuario: "Continua con la prueba")**
- **Montaje:**
  - instalación en `out/live-test/ost017`, fuera de git;
  - `drone.ini` con `PortList/Include` de solo loopback;
  - drone a mano con `-a 127.0.0.1` (escucha solo en `127.0.0.1:7878`), primero sin `-d` y luego con `-d`;
  - la GUI con `-c` (sin drone propio) y sesiones generadas;
  - un único puerto en la GUI: "Port 0-0", el loopback.
- **Con la opción activa:**
  - drone escribe al arrancar `Transmit stops when the last client disconnects (RpcServer/StopTransmitOnLastDisconnect)`;
  - **1a:** la primera sesión no servía. Su stream terminaba al cabo de 1 s ("Tx duration = 1.001381s"), porque drone solo repite la lista si el último stream tiene `next: e_nw_goto_id` (`server/abstractport.cpp:426-450`). Además, sin Signature, Windows envía por cola, que el loopback rechaza ("10 of 10 packets could not be sent", `server/pcaptxthread.cpp:330-336`). Al cerrar la GUI, drone escribió `Last client disconnected: no port was transmitting` (con `-d`), que era lo correcto;
  - **1b:** sesión con Signature y estadísticas por stream (envía paquete a paquete) y `e_nw_goto_id`.
    - Start: Sent Frames 36 → 86, a 10 fps.
    - Al cerrar la GUI, drone escribió `Tx duration = 21.515534s` y `Last client disconnected: stopped transmit on 1 port(s)`.
    - Reconexión con una sesión que solo tiene el port group (no reconfigura nada): Sent Frames se queda en 216 durante 4 s, a 0 fps.
- **Sin la opción** (`StopTransmitOnLastDisconnect=false`):
  - drone no anuncia la parada;
  - Start: 42 tramas a los 5 s;
  - al cerrar la GUI, drone solo registra `connection closed`;
  - al reconectar, Sent Frames sigue subiendo (365 → 405, 10 fps) y el estado es `Link Up;Tx On`, como upstream;
  - después Opus paró la transmisión con Stop: `stopTransmit`, `Tx duration = 73.304557s`, Sent Frames fijo en 734.
- **Cierre:** ni drone ni la GUI siguen en marcha. El `drone.ini` de la instalación de prueba queda con la opción en `false`.

## Aprobaciones
- Revisión de Opus: **PASS** (2026-12-05), tras la ronda 2.
- Aprobación del usuario:
  - **para el código no hace falta más:** el riesgo es medio, la opción viene desactivada y no hay dependencias, descargas, `sudo`, push ni release. El usuario pidió la tarea ("Si continua");
  - **la prueba a mano necesita su aprobación**, porque transmite en el loopback.
