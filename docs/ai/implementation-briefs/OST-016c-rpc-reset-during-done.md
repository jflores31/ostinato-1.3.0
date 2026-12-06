# Brief de implementación — OST-016c: conexión reiniciada durante `done->Run()`

- **Plan:** Plan Maestro, "Cierre de la Fase 1", tras la Tarea 16b. Sale de la revisión de OST-016b (`325d67a`). El usuario eligió hacerla ("Si continua", 2026-12-05), como respuesta a "¿Cierro ahora ese riesgo como OST-016c…?".
- **Riesgo (§34.7):** medio.
  - Toca el final de todas las llamadas RPC de la GUI.
  - El cambio es pequeño, sin dependencias ni cambios de protocolo.
  - Los tests usan un `QTcpServer` en `127.0.0.1:0`.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `325d67a`.

## Objetivo
1. Si la conexión se reinicia mientras corre el `done` de una llamada, `finishCall()` no toca, al volver, el estado de llamada ni la cola. Ese estado ya es de la conexión nueva.
2. Dos tests fijan lo que ya funciona y nadie había probado: durante un `done` largo no se lee nada más del socket, y el temporizador de la llamada no corta.
3. Se corrige el riesgo que anotó la revisión de OST-016b, que estaba mal explicado (lo hace Opus, no el implementer).

## Comportamiento actual (evidencia del scout, comprobada por Opus)
Las líneas son de `325d67a`.

**Lo que no pasa, aunque OST-016b lo anotó como riesgo:**
- `on_mpSocket_readyRead()` está conectado a `QTcpSocket::readyRead` con una conexión directa, en el mismo hilo (`rpc/pbrpcchannel.cpp` en el constructor, `connect(mpSocket, SIGNAL(readyRead()), ...)`).
- Qt no emite `readyRead()` de forma recursiva. Documentación de `QIODevice::readyRead` (Qt 6.11): "readyRead() is not emitted recursively; if you reenter the event loop ... inside a slot connected to the readyRead() signal, the signal will not be reemitted". La marca es `QAbstractSocketPrivate::emittedReadyRead` (`qabstractsocket_p.h:68`).
- Así que un diálogo modal dentro de un `done` no hace volver a entrar en el slot: lo que llega espera en el buffer y lo lee el bucle de fuera al volver de `finishCall()`.
- El temporizador está parado durante el `done`: `finishCall()` hace `callTimer_->stop()` (`rpc/pbrpcchannel.cpp:439`) antes de `done->Run()` (`:440`).
- Por eso no hay timeout falso por una notificación con el diálogo abierto, ni un `done` ejecutado dos veces por una RESPONSE duplicada. Una RESPONSE duplicada se lee después del `done`, con `isPending` a false, y corta la conexión (`:297-304`).

**Lo que sí pasa:**
- `finishCall()` (`:436-461`) ejecuta `done->Run()` y después, sin comprobar nada, reinicia `pendingMethodId`, `method`, `controller`, `done`, `response` e `isPending` (`:442-447`) y empieza la siguiente llamada de la cola (`:449-460`).
- Tres `done` de `PortGroup` abren un diálogo modal (`QMessageBox`), y su bucle de eventos procesa todo lo demás:
  - `processVersionCompatibility` (`client/portgroup.cpp:221-231`), que antes pone `reconnect = false` (`:218`);
  - `processPortConfigList` (`:534`, aviso "Open Session" de un puerto reservado);
  - `processViewCaptureAck` (`:1809`, "Can't find Wireshark").
- Si la conexión se cae con uno de los dos últimos abiertos:
  - `on_mpSocket_disconnected()` (`rpc/pbrpcchannel.cpp:551-560`) llama a `resetConnectionState()` (`:107-126`);
  - `PortGroup::on_rpcChannel_disconnected()` arranca la reconexión, 2 s (`client/portgroup.cpp:283`);
  - si el diálogo sigue abierto, la GUI reconecta y envía `checkVersion` (`client/portgroup.cpp:188-191`; `isPending = true` en `rpc/pbrpcchannel.cpp:234`, temporizador en `:261-262`).
- Al pulsar OK, `finishCall()` borra el estado del `checkVersion` nuevo y puede empezar una llamada encolada de la conexión nueva mientras otra está en vuelo.
- La respuesta del `checkVersion` llega entonces como inesperada:
  - `headerAcceptable()` llama a `abortBadData()`, que emite `error(SslInvalidUserDataError)`;
  - `PortGroup::on_rpcChannel_error()` muestra "Bad data received from portgroup … is it drone or some other process?" y pone `reconnect = false` (`client/portgroup.cpp:309-317`).
- **Resultado:** el port group queda desconectado y ya no reconecta solo, con un mensaje engañoso.

**Tests de hoy** (`tests/tst_pbrpcchannel.cpp`):
- helpers `CountingClosure` (`:42-47`), `TearDownClosure` (`:50-59`), `Call` (`:62-101`), `frame()` (`:105-115`), `compatibleBody()` (`:117`), `notificationBody()` (`:127`);
- fixture `collectNotifications()` (`:192`), `sendPiece()` (`:202`), `connectChannel()` (`:212-220`), `waitForRequest()` (`:223`), `server_`, `channel_`, `peer_` (`:228-230`), `init()`/`cleanup()` (`:233-247`).
- `connectChannel()` sobrescribe `peer_`. Ningún test reconecta, ni hace un `done` largo.

## Comportamiento deseado
**Contador de reinicios.**
- Un miembro nuevo en `rpc/pbrpcchannel.h`, `quint64 connectionResets_{0};`, con un comentario: lo usa `finishCall()` para saber si `done->Run()` reinició la conexión.
- `resetConnectionState()` lo incrementa. Que `abortBadData()` llame dos veces a `resetConnectionState()` no importa: solo se compara si cambió.

**`finishCall()`:**
1. `callTimer_->stop()`, como hoy.
2. Guarda `connectionResets_` en una variable local.
3. `done->Run()`.
4. Si `connectionResets_` cambió, sale sin tocar nada más: no reinicia el estado, no para el temporizador (puede ser de una llamada nueva) y no empieza la cola.
5. Si no cambió, lo de hoy: reinicia el estado y empieza la siguiente llamada de la cola.

Un comentario corto explica el porqué: un diálogo dentro del `done` puede ver caer la conexión y reconectar con una llamada nueva ya enviada.

**Lo que no cambia:**
- los mensajes de log;
- el orden de `done->Run()` frente a la cola: una llamada que el `done` hace con `isPending` todavía activo sigue yendo a la cola;
- la interfaz pública y el formato del cable;
- `on_mpSocket_readyRead()`: sin guardas nuevas, porque Qt ya evita la reentrada.

## Alcance permitido
- `rpc/pbrpcchannel.h`, `rpc/pbrpcchannel.cpp`
- `tests/tst_pbrpcchannel.cpp`: slots y helpers nuevos. Los 22 slots de hoy no cambian.

## Fuera de alcance
- `client/portgroup.*`. Que `processViewCaptureAck` no cierre el archivo cuando la llamada falla, y que un error de datos no vuelva a reconectar, son decisiones de upstream.
- Los `done` de las llamadas cortadas, que no se ejecutan (OST-303).
- Que una RESPONSE vieja se tome como respuesta de una llamada nueva del mismo método: hace falta un identificador de llamada (OST-301/303).
- La documentación: la corrige Opus.

## Interfaces y compatibilidad
Sin cambios públicos ni de protocolo. Un miembro privado nuevo.

## Dependencias y licencia
Ninguna nueva.

## Tests
Primero los tests; el primero debe fallar con el código de `325d67a`.

- **Closure con función:** un helper nuevo, `FunctionClosure`, que guarde un `std::function<void()>`. Su `Run()` incrementa `runs` y llama a la función.
- **Segunda conexión:** el test acepta la conexión nueva con `server_.hasPendingConnections()` y `nextPendingConnection()` en un `QTcpSocket *` local. El servidor sigue siendo su padre, así que `cleanup()` lo borra.

| Slot | Montaje | Se espera |
|---|---|---|
| `resetDuringDoneKeepsTheNewCall` | Llamada `first` con un `FunctionClosure` cuya función: `tearDown()`; espera a `UnconnectedState`; `establish()`; acepta la conexión nueva; espera a `ConnectedState`; `second.start(channel_)`; espera a que la petición de `second` llegue al servidor y la lee; vuelve **sin** responder. El test responde a `first` por `peer_`. Cuando el closure ha corrido, responde a `second` por el socket nuevo | El closure de `first`, una vez; `second.closure.runs == 1` sin `Failed()`; ninguna señal `error`; el canal sigue en `ConnectedState`. Hoy falla: `finishCall()` borra `isPending` y la respuesta de `second` corta la conexión con `SslInvalidUserDataError` |
| `longDoneReadsNothingMore` | `setCallTimeout(100)`, `collectNotifications()`. Llamada con un `FunctionClosure` cuya función programa con `QTimer::singleShot(50, ...)` una NOTIFY de 1 puerto por `peer_` (con `flush()`), espera 400 ms con `QTest::qWait` y anota `notifs_.size()`. El test responde a la llamada | Durante el closure, 0 notificaciones; al volver, 1, con 1 puerto; `callTimedOut` 0 veces, `disconnected` 0 veces, ninguna señal `error`; el canal sigue conectado. Ya debería pasar hoy (lo garantizan Qt y el `stop()` de `:439`): fija ese comportamiento |

- **Regresión:** los 22 slots de hoy, sobre todo `doneThatTearsDownStopsReading`, y los 19 tests restantes de ctest.
- **Windows:** build sin avisos nuevos y `ctest --preset msvc-release`.
- **Linux:** en WSL, `cmake --build --preset linux-release` y `ctest --preset linux-release`.

## Comandos
Desde el shell de VS (`Launch-VsDevShell.ps1 -Arch amd64 -HostArch amd64 -SkipAutomaticLocation`):
```powershell
cmake --build --preset msvc-release
$env:PATH = "C:\Qt\6.12.1\msvc2022_64\bin;$env:PATH"; $env:QT_QPA_PLATFORM = 'offscreen'
.\out\build\msvc-release\tst_pbrpcchannel.exe
ctest --preset msvc-release
```
En WSL: `wsl -d Ubuntu -- bash -lc "cd /mnt/d/Proyectos/ostinato-1.3.0/.claude/worktrees/next-fase1 && cmake --build --preset linux-release && ctest --preset linux-release"`.

## Criterios de aceptación
- [x] Rojo antes de implementar: `resetDuringDoneKeepsTheNewCall` falla contra `325d67a`, con la salida real. Se dice si `longDoneReadsNothingMore` ya pasaba.
- [x] Pasan los 24 slots de `tst_pbrpcchannel`, con todas sus filas.
- [x] `ctest --preset msvc-release` 20/20, sin avisos de compilación nuevos.
- [x] `ctest --preset linux-release` en WSL en verde, o el motivo real de que no se pudiera.
- [x] Ningún archivo fuera del alcance. Archivos en LF y ASCII.
- [x] Comandos exactos y resultados reales en el informe.

## Riesgos y rollback
- **Un `done` que reinicia la conexión y además depende de que la cola de la conexión vieja siga:** no puede pasar, porque `resetConnectionState()` ya vacía la cola.
- **El temporizador de una llamada nueva hecha dentro del `done`** sigue corriendo. La prueba a mano mostró que esto pasa siempre, no solo si el diálogo dura más que `CallTimeout`:
  - Qt tampoco emite `readyRead()` para la conexión nueva mientras el slot de fuera no vuelve. El socket es el mismo objeto.
  - Por eso la respuesta del `checkVersion` nuevo espera en el buffer, y la llamada caduca a los 30 s.
  - La GUI reconecta cada 32 s ("no progress on method 15:checkVersion … aborting"). No es `SslInvalidUserDataError`, así que `reconnect` sigue activo.
  - Al cerrar el diálogo, el bucle de fuera lee la respuesta que esperaba, o bien la siguiente reconexión termina bien.
  - Es una limitación de upstream: un `done` con un diálogo modal. Se anota.
- **Rollback:** `git revert` del commit de OST-016c.

## Resultados
**Implementer (Sonnet)**
- **Rojo**, con el canal de `325d67a` y los tests nuevos:
  - `FAIL! : TestPbRpcChannel::resetDuringDoneKeepsTheNewCall() Compared values are not the same`, `Actual (second.closure.runs): 0`, `Expected (1): 1`, `tests\tst_pbrpcchannel.cpp(922)`;
  - `Totals: 35 passed, 1 failed, 0 skipped, 0 blacklisted, 19731ms`;
  - `longDoneReadsNothingMore` ya pasaba, como esperaba el brief.
- **Verde:**
  - `tst_pbrpcchannel`: `Totals: 36 passed, 0 failed, 0 skipped, 0 blacklisted, 12232ms` (24 slots con sus filas);
  - `ctest --preset msvc-release`: `100% tests passed, 0 tests failed out of 20`;
  - en WSL, `ctest --preset linux-release`: `100% tests passed, 0 tests failed out of 20`.
- **Avisos de compilación, ninguno nuevo:**
  - Windows: `warning C4805` en `client/streamconfigdialog.cpp:857`, que ya existía. El archivo se recompila porque incluye el header del canal.
  - Linux: en `rpc/pbrpcchannel.cpp`, `%d` con `qsizetype` y `ByteSize()` obsoleto. Son líneas que ya existían y que el cambio solo desplaza.
- Los tres archivos están en LF y ASCII.

**Revisión de Opus**
- Diff leído entero: `rpc/pbrpcchannel.h` (+4), `rpc/pbrpcchannel.cpp` (+9) y `tests/tst_pbrpcchannel.cpp` (+111). Nada fuera del alcance.
- `tst_pbrpcchannel` ejecutado tres veces: `Totals: 36 passed, 0 failed` cada vez (12224, 12237 y 12199 ms).
- **qt-cpp-review:**
  - linter: en las líneas nuevas solo salen avisos de estilo, VAR-3 (inicialización con llaves) y DEP-10 (`QSignalSpy::count()`), iguales al resto del archivo;
  - revisión a mano: el contador se incrementa al principio de `resetConnectionState()`, que es donde pasan todos los reinicios (desconexión, `tearDown`, `abortBadData`, timeout). Con la salida temprana no queda estado a medias: lo dejó limpio el reinicio.
- **security-review:** no hay entrada nueva ni cambio de protocolo. Ahora una RESPONSE legítima de la conexión nueva ya no se toma como inesperada.

**Prueba a mano (Opus, por UIA; loopback, sin tráfico)**
- **Montaje:**
  - instalación en `out/live-test/ost016c`, fuera de git;
  - drone con `-a 127.0.0.1` y `PortList` de solo loopback;
  - la GUI con `-d` y `WiresharkPath` a una ruta que no existe;
  - Start y Stop Capture (captura pasiva) y después View Capture, que deja abierto "Can't find Wireshark" dentro del `done` de `getCaptureBuffer`.
- **Con el diálogo abierto**, paro drone y lo arranco otra vez. La GUI reconecta y envía `checkVersion`, y esa llamada caduca a los 30 s una y otra vez (ver Riesgos).
- **Primera pasada:** pulsé OK justo cuando caducaba una de esas llamadas, así que no probó el caso exacto. La reconexión siguiente terminó bien ("got version result", "got a portlist").
- **Segunda pasada**, la que vale:
  - reconexión en la línea 2105 del log de la GUI y `checkVersion` enviado en la 2113;
  - pulso OK en la línea 2118, con la llamada pendiente, sin respuesta ni timeout;
  - en seguida se lee la respuesta que esperaba en el buffer (`result: kCompatible`), y siguen "got version result" (2125) y "got a portlist" (2152);
  - sin "Bad data", "unexpected" ni timeout. La ventana Logs no tiene filas de error.
- Este camino, la respuesta leída por el bucle de fuera tras la salida temprana de `finishCall()`, no lo cubre el test: allí la respuesta llega después de volver del `done`, con un `readyRead()` nuevo.
- **Sin el arreglo** no lo repetí a mano. Por el código y por el rojo del test, `finishCall()` habría borrado `isPending` y la respuesta habría acabado en `abortBadData()` y "Bad data", con `reconnect = false`.

## Aprobaciones
- Revisión de Opus: **PASS** (2026-12-05).
- Aprobación del usuario: **no hace falta más.** El riesgo es medio, sin dependencias, descargas, `sudo`, red real, push ni release. El usuario eligió la tarea ("Si continua").
