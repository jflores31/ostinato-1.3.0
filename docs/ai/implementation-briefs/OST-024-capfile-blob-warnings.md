# Brief de implementación — OST-024: archivo de captura del cliente, blob de drone y avisos de GCC

- **Plan:** Plan Maestro, Tarea 24 (puntos D23, D24 y D25 de "Mejoras pendientes").
- **Riesgo (§34.7):** bajo. No hay tráfico ni dependencias: se borra un archivo temporal que hoy se queda, el envío del blob de drone se acota a su longitud y se quitan avisos del compilador.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `5835003` (OST-023).
- **Scout:** `general-purpose` con `model: haiku`, solo lectura. Opus comprobó las citas de abajo.

## Objetivo
1. **D23:** al destruirse un `Port` de la GUI, se borra su último archivo de captura.
2. **D24:** drone envía siempre exactamente la longitud que declara en la cabecera del blob, y rechaza con un error un blob que no cabe en esa longitud.
3. **D25:** desaparecen los avisos de GCC que quedaron fuera de OST-022b.

## Comportamiento actual (evidencia del scout, comprobada por Opus)

### D23: el archivo de captura se queda en `%TEMP%`
- `Port` guarda `QTemporaryFile *capFile_` (`client/port.h:47`), que empieza a `NULL` (`client/port.cpp:60`).
- `getCaptureFile()` (`client/port.h:150-158`) borra el anterior y crea `QTemporaryFile(<tempPath>/<alias>.XXXXXX)`. Es el único sitio que lo crea o lo borra.
- `Port::~Port()` (`client/port.cpp:64-69`) solo borra los streams. Así que la última captura de cada puerto, con el tráfico capturado dentro, se queda en `%TEMP%` al cerrar la GUI.
- **Su único llamador** es `PortGroup::viewCapture()` (`client/portgroup.cpp:1837`), y `processViewCaptureAck()` lo usa así:
  - cierra el archivo, tanto si hubo error como si no (`:1879`, `:1891`);
  - después pasa su ruta a Wireshark con `QProcess::startDetached` (`:1902`).
- **Los `Port` solo se borran con la conexión ya caída,** en `on_rpcChannel_disconnected()` (`client/portgroup.cpp:269-277`), al que también se llega desde `~PortGroup`. El canal ya descartó entonces las llamadas pendientes sin ejecutar su `done` (`rpc/pbrpcchannel.cpp:108-128`), así que ningún blob puede escribir en el archivo después.

### D24: la longitud del blob y el bucle de envío
- `RpcConnection::sendRpcReply()` (`rpc/rpcconn.cpp:122-170`), en la rama del blob:
  - `int len; ... len = blob->size();` (`:130`, `:148`): de `qint64` a `int` sin comprobar;
  - la cabecera lleva la longitud en un `quint32` (`writeHeader`, `:114-120`), así que el formato admite hasta 4 GiB − 1;
  - el bucle `while (!blob->atEnd())` (`:155-163`) lee de 8 en 8 bytes (`msgBuf` es `char[PB_HDR_SIZE]`), una escritura de socket por trozo, y no comprueba ni `read()` ni `write()` (`Q_ASSERT(l == len)` solo existe en depuración).
- **Dos fallos:**
  - si el archivo crece entre `size()` y el final del bucle, drone envía más bytes de los que declaró, y el cliente toma el resto por cabeceras;
  - con más de 4 GiB, la longitud se trunca en silencio.
- **El llamador** es `MyService::getCaptureBuffer()` (`server/myservice.cpp:605-632`), que pasa `captureData()`: el `QTemporaryFile` en el que escribe la captura (`server/pcapport.cpp:550`).
- **El cliente** acepta un BINBLOB de cualquier longitud de 32 bits (`rpc/pbrpcchannel.cpp:269-354`, OST-016b). Un `PB_MSG_TYPE_ERROR` hace fallar la llamada pendiente con su texto (`:399-403`), y `processViewCaptureAck()` cierra entonces el archivo (OST-022a).
- **Tests:** el camino del blob del servidor no tiene ninguno.

### D25: avisos de GCC
- **`%d` con un `qsizetype`:**
  - `client/streamswidget.cpp:171`, `:215` y `:303`;
  - `client/xtableview.h:88`, `:106`, y el segundo `%d` de `:91` (el argumento de `:93`);
  - `server/linuxport.cpp:478`, `:666` y `:680` (`buf.size()`).
- **Operación de bits obsoleta en C++20:** `layoutDirection() | Qt::AlignCenter` mezcla `Qt::LayoutDirection` con `Qt::AlignmentFlag` (`client/xtableview.h:134`, `client/xlistwidget.h:39`).
  - Además es un fallo latente: `Qt::RightToLeft` vale 1, que es `Qt::AlignLeft`.
  - `drawItemText()` ya recibe la dirección por el painter, así que basta con `Qt::AlignCenter`.

## Comportamiento deseado
- **D23:** `Port::~Port()` borra `capFile_`. `QTemporaryFile` borra su archivo al destruirse, salvo que otro proceso lo tenga abierto sin permiso de borrado, como hoy con el `delete` de `getCaptureFile()`.
- **D24:**
  - un blob de más de 4 GiB − 1 hace fallar la llamada con un error (el camino de error que ya existe) en lugar de enviarse truncado;
  - drone envía exactamente los bytes que declaró, en trozos de 64 KiB;
  - si no puede enviarlos todos (el archivo es más corto o falla una escritura), el marco ya está roto, así que avisa con `qWarning` y cierra la conexión con `controller->TriggerDisconnect()`, que `_exit` ya atiende (`rpc/rpcconn.cpp:205-229`).
- **D25:** sin esos avisos en GCC 13, y el texto de las listas vacías se centra igual en LTR (y bien en RTL).

## Alcance permitido
- `client/port.cpp`: el destructor.
- `rpc/rpcblob.h` (nuevo, con la cabecera GPL de `rpc/rpcmsglimit.h`).
- `rpc/rpcconn.cpp`: solo `sendRpcReply()`.
- `client/streamswidget.cpp`, `client/xtableview.h`, `client/xlistwidget.h` y `server/linuxport.cpp`: solo las líneas de los avisos.
- `tests/tst_rpcblob.cpp` (nuevo), `tests/tst_portcapture.cpp` (nuevo) y `tests/CMakeLists.txt`.
- Este brief: la sección "Informe del implementer".

## Fuera de alcance
- El formato del cable (la cabecera sigue con 32 bits) y el cliente (`rpc/pbrpcchannel.*`).
- `client/port.h` (no hace falta tocarlo), `client/portgroup.*` y `server/myservice.cpp`.
- Que `stopCapture()` espere a cerrar el volcado: el blob ya se acota a su longitud.
- Los hallazgos de OST-023: D26 a D29 y G30 a G35.
- Cambiar la forma de los mensajes de log, más allá del especificador de formato.

## Interfaces y compatibilidad
- **C++/Qt/API**, en `rpc/rpcblob.h` (todo `inline`, sin `.cpp`):
  - `constexpr qint64 kMaxRpcBlobLen = 0xFFFFFFFF;` (la longitud de la cabecera es un `quint32`);
  - `constexpr qint64 kRpcBlobChunkLen = 64 * 1024;`
  - `inline bool rpcBlobLengthAcceptable(qint64 len)`: `0 <= len <= kMaxRpcBlobLen`;
  - `inline qint64 rpcCopyBlobBody(QIODevice *blob, QIODevice *out, qint64 len)`. Hace `blob->seek(0)` y copia como mucho `len` bytes a `out`, en trozos de `kRpcBlobChunkLen`. Para en la primera lectura que devuelve ≤ 0 y en la primera escritura que no escribe el trozo entero. Devuelve los bytes escritos en `out`. Nunca lee más allá de `len`.
- **`sendRpcReply()`:**
  1. Si hay blob, la llamada no ha fallado y `!rpcBlobLengthAcceptable(blob->size())`: `controller->SetFailed(QString("Binary blob too large to send (%1 bytes; limit %2 bytes)")...)`, antes del bloque `if (controller->Failed())`, que entonces envía el ERROR.
  2. En la rama del blob: la longitud en una variable `qint64`, el `qDebug` con `%lld` y la cabecera con esa longitud.
  3. `const qint64 sent = rpcCopyBlobBody(blob, clientSock, len)`. Si `sent != len`: `qWarning("...: sent %lld of %lld blob bytes, closing connection", ...)` y `controller->TriggerDisconnect()`.
- **Protobuf:** sin cambios.
- **Sesiones y PCAP:** sin cambios.
- **Windows:** si Wireshark tiene abierta la captura sin permiso de borrado, el archivo se queda, como hoy.
- **Linux:** los avisos de `server/linuxport.cpp` solo se ven en el build de Linux.
- **Compatibilidad hacia atrás:** un cliente 1.3.0 recibe lo mismo que antes en los casos válidos.

## Dependencias y licencia
- Ninguna.

## Tests
- **`tests/tst_rpcblob.cpp`** (`ost_add_test(tst_rpcblob INCLUDES ${PROJECT_SOURCE_DIR}/rpc LIBS Qt6::Core)`), con `QBuffer`:
  - `lengthLimit` (con tabla): 0 y `0xFFFFFFFF` se aceptan; `0x100000000` y −1 se rechazan;
  - `copiesWholeBlob`: 200 000 bytes con un patrón fijo y `len` igual al tamaño: devuelve 200 000 y `out` es idéntico;
  - `stopsAtDeclaredLength`: un blob de 300 bytes con `len` 100 (la captura creció después de `size()`): devuelve 100 y `out` son los 100 primeros bytes;
  - `shortBlobReturnsWhatItHad`: un blob de 50 bytes con `len` 100: devuelve 50;
  - `startsFromTheBeginning`: el blob con la posición al final: copia desde el byte 0;
  - `writeFailureStops`: `out` abierto solo para lectura: devuelve 0;
  - `emptyBlob`: `len` 0: devuelve 0 y `out` queda vacío.
- **`tests/tst_portcapture.cpp`** (offscreen; mismas fuentes, INCLUDES y LIBS que `tst_signalconnections`, `tests/CMakeLists.txt:66-86`, o las mínimas con las que `client/port.cpp` enlace):
  - `destructorRemovesCaptureFile`: `new Port(0, 0)`, `getCaptureFile()`, `open()`, escribir, guardar `fileName()` y `close()`. El archivo existe; `delete` del port; el archivo ya no existe. **Este es el test rojo de D23;**
  - `newCaptureFileRemovesThePrevious`: la segunda llamada a `getCaptureFile()` borra el primer archivo (regresión del comportamiento actual);
  - `portWithoutCaptureFile`: borrar un `Port` que nunca creó archivo no falla.
- **Rojo:** `tst_portcapture` falla en `destructorRemovesCaptureFile`, y `tst_rpcblob` no compila porque `rpc/rpcblob.h` no existe. Se copia el error real al informe.
- **Windows:** `cmake --build --preset msvc-release` y `ctest --preset msvc-release`, todo en verde (27 tests más los 2 nuevos), sin avisos nuevos.
- **Linux (WSL):** `cmake --build --preset linux-release` y `ctest --preset linux-release` en verde. Que no salga ningún aviso en `client/streamswidget.cpp`, `client/xtableview.h`, `client/xlistwidget.h`, `server/linuxport.cpp` ni `rpc/rpcconn.cpp`: forzar su recompilación (tocar los archivos, o `--clean-first` si hace falta) y filtrar la salida con `grep -E "warning"`.
- **Fixtures:** solo `QBuffer` y archivos temporales que el propio test crea y borra. Sin red.

## Criterios de aceptación
- [x] D23: `tst_portcapture` en verde; antes, `destructorRemovesCaptureFile` fallaba.
- [x] D24: `tst_rpcblob` en verde; `sendRpcReply()` usa `rpcBlobLengthAcceptable()` y `rpcCopyBlobBody()` como dicen las interfaces.
- [x] D25: ningún aviso de GCC en los archivos del alcance, con su recompilación forzada en WSL.
- [x] Windows y WSL: build y ctest en verde, con su salida real en el informe.
- [x] `git diff --check` limpio.
- [x] No se modificó ningún archivo fuera del alcance.

## Riesgos y rollback
- **Borrar `capFile_`:** no hay escritura posterior posible, porque los `Port` solo se destruyen con la conexión caída (ver arriba). Si Wireshark tiene el archivo abierto en Windows, este se queda, como hoy.
- **Cerrar la conexión ante un blob incompleto:** el cliente ve una desconexión y reconecta. Antes recibía datos desalineados.
- **Rollback:** `git revert` del commit de la tarea; no hay migraciones ni datos.

## Aprobaciones
- Revisión de Opus: aprobada en la segunda ronda (ver "Revisión de Opus").
- Aprobación del usuario: no hace falta (riesgo bajo, sin dependencias, descargas, red real, push ni release). La tarea la pidió el usuario: "Sigue con las pruebas y continúa con la siguiente tarea" (2026-12-06).

## Informe del implementer
- Rojo: `tst_rpcblob` no compilaba (`fatal error C1083: ... 'rpcblob.h': No such file or directory`); `tst_portcapture` fallaba en `destructorRemovesCaptureFile` (`'!QFile::exists(name)' returned FALSE. (capture file left behind: ...)`).
- Verde Windows: `100% tests passed, 0 tests failed out of 29`. Verde WSL (`linux-release`): `100% tests passed, 0 tests failed out of 29`.
- D25: recompilación forzada en WSL de los 5 archivos del alcance; `grep -n warning out/ost024-linux-build.txt` sin resultados.
- `git diff --check` limpio. Archivos: `client/port.cpp`, `rpc/rpcblob.h`, `rpc/rpcconn.cpp`, `client/streamswidget.cpp`, `client/xtableview.h`, `client/xlistwidget.h`, `server/linuxport.cpp`, `tests/tst_rpcblob.cpp`, `tests/tst_portcapture.cpp`, `tests/CMakeLists.txt`.
- Ronda 2: cabecera GPL en `tests/tst_rpcblob.cpp` y `tests/tst_portcapture.cpp` (copiada de `tests/tst_sessioncheck.cpp`); `sendRpcReply()` lee `blob->size()` una sola vez (`blobLen`) para el límite, el mensaje, la cabecera y `rpcCopyBlobBody()`, y se quitó la segunda asignación de `blob`. Windows: `100% tests passed, 0 tests failed out of 29`. WSL (tras `touch rpc/rpcconn.cpp`): `build_rc=0`, `grep warning` vacío, `100% tests passed, 0 tests failed out of 29`. `git diff --check` limpio.

## Revisión de Opus

**Ronda 1: FAIL** por dos puntos pequeños:
- a los dos tests nuevos les faltaba la cabecera GPL, que el plan exige a todo archivo nuevo;
- `sendRpcReply()` leía `blob->size()` dos veces, una para el límite y otra para la cabecera. Una captura que cruzara los 4 GiB entre las dos lecturas se habría declarado truncada otra vez.

**Ronda 2: PASS.** Comprobado por Opus con salidas propias, no con las del informe:
- **Diff.** Solo toca los archivos del alcance:
  - `Port::~Port()` borra `capFile_`;
  - `sendRpcReply()` lee `blobLen` una vez, falla con un ERROR si no cabe en 32 bits, envía exactamente `blobLen` bytes con `rpcCopyBlobBody()` y, si se queda corto, avisa y llama a `TriggerDisconnect()`;
  - `%lld` con `qlonglong(...)` en las diez líneas de D25;
  - `Qt::AlignCenter` en `client/xtableview.h:134` y `client/xlistwidget.h:39`.

  Las cabeceras GPL de los tests son idénticas a la de `tests/tst_sessioncheck.cpp` (comparadas con `diff`).
- **Windows.** Se forzó la recompilación de los 8 archivos cambiados (`[38/39] Linking CXX executable ostinato.exe`, salida 0), y `warning` no aparece en toda la salida. `ctest --preset msvc-release`: `100% tests passed, 0 tests failed out of 29`.
- **WSL.** `touch` de los 9 archivos, incluido `server/linuxport.cpp`, y `cmake --build --preset linux-release` con salida 0: 25 objetos recompilados, entre ellos `linuxport.cpp.o`, `rpcconn.cpp.o`, `port.cpp.o` y `streamswidget.cpp.o`. `grep -n warning` sobre la salida completa sale vacío. `ctest --preset linux-release`: `100% tests passed, 0 tests failed out of 29`.
- **`git diff --check`:** limpio.
- **`qt-cpp-review` (linter):** nada en `rpc/rpcblob.h`, `rpc/rpcconn.cpp` ni `tests/tst_portcapture.cpp`.
  - En los otros archivos solo marca líneas anteriores a la tarea (`foreach`, DEP-4).
  - Los ERR-1 de `tests/tst_rpcblob.cpp` son falsos positivos: cada `open()` va dentro de un `QVERIFY`.
- **Seguridad:**
  - el error de blob demasiado grande solo lleva tamaños;
  - drone ya no puede declarar una longitud y enviar otra;
  - el cliente no cambia.
- **Nits aceptados:**
  - `rpcCopyBlobBody()` usa un búfer de 64 KiB en la pila del hilo de la conexión;
  - no hay test de integración de `sendRpcReply()` con un socket real (el brief no lo pedía). Las ramas de `SetFailed` y `TriggerDisconnect` se revisaron leyendo el código.
