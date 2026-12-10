# Brief de implementación — OST-022a: correcciones del cliente (sesión, ids de puerto, blob y View Capture)

- **Plan:** Ostinato Next Plan Maestro, Tarea 22 ("Correcciones pequeñas"), puntos A3, C11, C12 y D13 de "Mejoras pendientes". La Tarea 22 se divide en dos briefs: este (cliente) y OST-022b (avisos del compilador, tipos de tiempo, drone y README: D14, D15, D16 y E20).
- **Riesgo (§34.7):** medio. Toca la lectura de sesiones `.ossn` (entrada externa), el canal RPC del cliente y las llamadas de `PortGroup` que nombran puertos.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `8a8b2db`.

## Objetivo

1. **A3:** una sesión con un puerto de servidor fuera de 1..65535 (o sin puerto) no se abre: se avisa y no se toca la sesión actual.
2. **C12:** si el cliente no puede escribir un blob recibido, la llamada falla en lugar de terminar bien; View Capture cierra su archivo también cuando la llamada falla, comprueba que lo pudo abrir y no borra el archivo de una captura que aún se está recibiendo.
3. **D13 y C11:** las llamadas de `PortGroup` envían a drone el id del puerto, no su posición, y comprueban la posición antes de usarla.

## Comportamiento actual (evidencia del scout, comprobada por Opus)

- **A3, sesión:**
  - `server_port` es `optional uint32` (`common/fileformat.proto:47-48`).
  - `PortsWindow::openSession` (`client/portswindow.cpp:213-236`) borra los port groups actuales (`:223`) y crea cada uno con `quint16(pgc.server_port())` (`:227-229`): 70000 se convierte en 4464 y 0 pasa sin aviso. El comentario de `:213` dice "Always return true".
  - `MainWindow::openSession` (`client/mainwindow.cpp:589`) no mira lo que devuelve; el mensaje de error se muestra en `:285-298` con `QMessageBox::setText`, que interpreta HTML si el texto lo parece.
  - Ningún test cubre la apertura de sesiones.
- **C12, blob:** `PbRpcChannel::receiveBlobBody` (`rpc/pbrpcchannel.cpp:323-346`) hace `blob->write(chunk)` (`:339`) sin mirar el resultado; el BINBLOB termina la llamada (`:513-517`) y el `done` no ve ningún fallo.
- **C12, View Capture** (`client/portgroup.cpp`):
  - `viewCapture` (`:1783-1812`) usa la posición como índice de `mPorts` sin comprobarla (`:1799`) y como id del puerto (`:1801`), e ignora si `open()` falla (`:1803`).
  - `Port::getCaptureFile()` (`client/port.h:150-158`) borra el archivo anterior y crea otro. Si el usuario pulsa View Capture dos veces en el mismo puerto antes de que llegue la primera captura, la primera llamada sigue apuntando al archivo borrado (`controller->setBinaryBlob(capFile)`, `:1805`) y escribirá en memoria liberada al llegar su blob.
  - `processViewCaptureAck` (`:1814-1852`): si la llamada falla (`:1825-1831`) sale sin cerrar el archivo; `flush()` y `close()` (`:1833-1834`) no se comprueban.
- **D13, ids y posiciones:**
  - drone numera sus puertos por orden tras el filtro `PortList` (`server/portmanager.cpp:76-112`, `i--` al descartar) y usa el id como índice (`server/myservice.cpp:189-190`). El cliente crea `mPorts` en el orden de la lista de ids (`client/portgroup.cpp:456`). Por eso hoy posición e id coinciden y no hay un fallo visible; pero el código los mezcla.
  - Las llamadas que reciben posiciones desde Port Statistics (`PortStatsModel::portListFromIndex`, `client/portstatsmodel.cpp:324-365`) envían la posición como id: `client/portgroup.cpp:1613` (startTx), `:1661` (stopTx), `:1709` (startCapture), `:1755` (stopCapture), `:1801` (viewCapture), `:1872` (resolveDeviceNeighbors), `:1920` (clearDeviceNeighbors), `:2018` (clearPortStats), `:2068` (clearStreamStats) y `:2111` (getStreamStats).
  - Al revés, `client/portswindow.cpp:589-592` pasa `Port::id()` a `when_configApply(int portIndex)` (`client/portgroup.cpp:580`), que lo usa como posición (`mPorts[portIndex]`). La fila del modelo es la posición en `mPorts` (`client/portgrouplist.cpp:82`).
  - `PortGroupList::portGroupByIndex` (`client/portgrouplist.h:71`) no comprueba el índice, pero sus llamadores de `client/portstatswindow.cpp` reciben índices de `portListFromIndex`, que desde OST-014 descarta las columnas que no son de un puerto (`client/portstatsmodel.cpp:337-340`). No se cambia.
- **C11, Stream Stats:**
  - `getStreamStats` (`client/portgroup.cpp:2095-2120`) no tiene guarda de llamada pendiente, pero no la necesita: cada clic crea su propio controller, dock y modelo (`client/portstatswindow.cpp:347-402`), y el canal limita la cola a 1000 llamadas (`rpc/pbrpcchannel.cpp:186-198`, `rpc/pbrpcchannel.h:40`). La guarda de las estadísticas de puerto (`isGetStatsPending_`) protege un controller compartido, que aquí no existe.
  - El fallo real: el aviso "Port is still transmitting" mira `mPorts.at(i)` con el índice del bucle, no el puerto de `portList->at(i)`, y registra `i` como id (`:2112-2113`). Avisa del puerto equivocado.

## Comportamiento deseado

1. **Sesión:** antes de cambiar nada, `PortsWindow::openSession` comprueba todos los port groups. Si alguno no tiene `server_port` o lo tiene fuera de 1..65535, devuelve false con el motivo en `error`, sin borrar los port groups actuales. `MainWindow::openSession` trata ese false como un fallo (mensaje crítico). El motivo nombra el port group por su posición (desde 1) y el valor del puerto, y nunca copia texto del archivo (como `server_name`), para que no se interprete como HTML.
2. **Blob:** si `write` devuelve algo distinto del tamaño del trozo, la llamada se marca como fallida (una sola vez, con el `errorString()` del dispositivo), se deja de escribir y se siguen leyendo los bytes del blob hasta su final, para que el siguiente mensaje se lea bien. La conexión sigue abierta y no se emite `error()`.
3. **View Capture:**
   - si la posición no es la de un puerto, o si ya hay un View Capture pendiente para ese puerto, no se envía nada y se registra con `logWarn`/`logError` (así nunca se borra el archivo de una captura en curso);
   - si `open()` falla, se registra el error con el motivo y no se envía la llamada;
   - al terminar, con fallo o sin él, se cierra el archivo; si `flush()` falla, se registra el error y no se abre Wireshark;
   - la marca de pendiente se quita en `processViewCaptureAck` (en todos los caminos) y en `on_rpcChannel_disconnected` (los `done` de las llamadas cortadas no se ejecutan).
4. **Ids:** las diez llamadas listadas envían `mPorts.at(posición)->id()`. Una posición fuera de rango se descarta con un `qWarning` (no se envía) y la llamada sigue con las demás. `client/portswindow.cpp:592` pasa la posición (`curPort.row()`) a `when_configApply`, y desaparece el `FIXME(MED)`.
5. **Stream Stats:** el aviso de transmisión mira el puerto de `portList->at(i)` y registra su id.

## Alcance permitido

- `client/sessioncheck.h` (nuevo): helper puro, inline, con la cabecera GPL del repo.
- `client/portswindow.cpp`: `openSession` y la línea de `when_configApply` (`:589-592`).
- `client/mainwindow.cpp`: solo la llamada de `:589`.
- `client/portgroup.h` y `client/portgroup.cpp`: el helper de posición a id, las diez llamadas, `viewCapture`, `processViewCaptureAck`, `getStreamStats` y `on_rpcChannel_disconnected`.
- `rpc/pbrpcchannel.cpp` (y `rpc/pbrpcchannel.h` si hace falta un miembro): `receiveBlobBody`.
- `tests/tst_sessioncheck.cpp` (nuevo), `tests/tst_pbrpcchannel.cpp` y `tests/CMakeLists.txt`.
- Este brief no lo toca el implementer.

## Fuera de alcance

- `PortGroupList::portGroupByIndex` y `client/portstatswindow.cpp` (ver "Comportamiento actual").
- Una guarda de llamada pendiente en `getStreamStats` (no hace falta, ver C11).
- Los `done` de las llamadas cortadas al reiniciarse la conexión (C8, OST-303).
- El lado de drone: `rpc/rpcconn.cpp` (por ejemplo `int len = blob->size()` en `:148`), `server/`.
- Validar `server_name` y el contenido de los puertos de la sesión.
- Los puntos de OST-022b.

## Interfaces y compatibilidad

`client/sessioncheck.h` (guarda `_SESSION_CHECK_H`):

```cpp
// Checks the port groups of a session read from a file, before anything is
// changed. Returns false, with the reason in 'error', if a port group has no
// server port or one outside 1..65535. The reason names the port group by its
// position (from 1) and the port value, never text from the file.
bool sessionPortGroupsValid(const OstProto::SessionContent &session,
                            QString *error);
```

- Textos (inglés, como el resto de la GUI): `Port group %1 of the session has no server port` y `Port group %1 of the session has server port %2; it must be 1 to 65535`. Pueden ir precedidos o seguidos de una frase como "The session was not opened."
- `client/portgroup.h`: `bool portIdAt(uint portIndex, quint32 *portId) const;` — false, sin escribir `*portId`, si `portIndex >= mPorts.size()`. Un miembro `QSet<uint> viewCapturePending_;` (posiciones) o equivalente.
- `PortsWindow::openSession`: llama al helper al principio, antes del diálogo de progreso y de `removeAllPortGroups()`; el comentario de `:213` pasa a describir el nuevo valor de vuelta.
- `MainWindow::openSession`: `if (!portsWindow->openSession(&session, error)) goto _fail;`.
- Sin cambios de protocolo, de settings ni de formatos. Las sesiones válidas se abren igual que antes.

## Dependencias y licencia

Ninguna nueva. `tst_sessioncheck` enlaza `ostprotogui` (donde se genera `fileformat.pb.h`) y `ostproto`; si el header generado no se encuentra, añadir su directorio a `INCLUDES`, como hace `tst_pcapimport` con el de uic.

## Tests

### Unitarios

**`tests/tst_sessioncheck.cpp` (nuevo)**, estilo de `tests/tst_portviewactions.cpp`; `ost_add_test(tst_sessioncheck INCLUDES ${PROJECT_SOURCE_DIR}/client LIBS ostprotogui ostproto)` con su comentario de una línea. Caso `portGroupsValid` con datos de tabla (lista de puertos por port group, `-1` = sin `server_port`; resultado; texto que debe contener el error):
- sesión vacía → true;
- `{7878}` → true;
- `{1, 65535}` → true;
- `{0}` → false, contiene `Port group 1` y `0`;
- `{7878, 65536}` → false, contiene `Port group 2` y `65536`;
- `{4294967295}` → false;
- `{-1}` → false, contiene `no server port`.
Y un caso `errorQuotesNoFileText`: un port group con `server_name` `<a href='x'>y</a>` y puerto 0 → false, y el error no contiene `<`.

**`tests/tst_pbrpcchannel.cpp`**, caso nuevo `blobWriteFailureFailsCall`, como `blobInPieces` (`:671-708`): el blob es un `QBuffer` abierto en `ReadOnly`; el BINBLOB llega en tres trozos; se espera `closure.runs == 1`, `controller.Failed()` con un `ErrorString()` no vacío, ninguna señal `error`, y que la siguiente llamada reciba su respuesta (el resto del blob no se leyó como cabecera). El aviso de Qt por escribir en un dispositivo de solo lectura se acepta con `QTest::ignoreMessage` si aparece.

### Sin test unitario

`client/portgroup.cpp`, `client/portswindow.cpp` y `client/mainwindow.cpp` no los enlaza ningún test. Sus cambios se revisan en el diff y con la prueba en vivo.

### Regresión y comandos

- Los 26 tests existentes siguen en verde; con el nuevo, 27.
- Windows: `cmake --build --preset msvc-release` y `ctest --preset msvc-release`.
- Linux (WSL): `cmake --build --preset linux-release` y `ctest --preset linux-release`.
- Sin avisos nuevos del compilador en los archivos tocados.

### Prueba en vivo (la hace Opus; necesita la aprobación del usuario)

Solo loopback: instalación portable en `out/live-test/ost022a`, `bin/drone.ini` con `PortList` limitado al adaptador de loopback, drone en 127.0.0.1, sin streams y sin captura (no se envía ni se captura ningún paquete), la GUI por UIA.

1. La GUI arranca su drone y el port group local se conecta. En Port Statistics se selecciona la columna del puerto de loopback.
2. Clear: sin errores en Logs.
3. Start Transmit y Stop Transmit sin streams: sin errores en Logs y Sent Frames sigue en 0.
4. Fetch Stream Stats: se abre el dock de Stream Stats sin el aviso "Port is still transmitting".
5. View Capture sin captura previa: la llamada termina y sale el aviso "Can't find Wireshark" (Wireshark no está instalado en este equipo).
6. View Capture dos veces seguidas sin esperar: como mucho un aviso por captura terminada; si la segunda llega con la primera pendiente, Logs lo dice. Con un buffer vacío la primera puede terminar antes: se anota lo que salga.

**Al acabar:** ningún proceso colgado, el puerto 7878 libre y `drone.ini` solo con `PortList`.

## Criterios de aceptación

- [ ] Una sesión con un puerto 0, mayor que 65535 o sin puerto no se abre, sale un mensaje crítico y los port groups actuales siguen ahí.
- [ ] Un fallo al escribir un blob hace fallar la llamada sin cortar la conexión, y la llamada siguiente funciona.
- [ ] View Capture cierra su archivo en todos los caminos, no sigue si no puede abrirlo y no borra el archivo de una captura pendiente.
- [ ] Las diez llamadas envían el id del puerto, y `when_configApply` recibe la posición.
- [ ] El aviso de transmisión de Stream Stats habla del puerto correcto.
- [ ] Los tests nuevos y los 26 existentes pasan en Windows y en WSL, sin avisos nuevos.
- [ ] No se modificó ningún archivo fuera del alcance.
- [ ] El informe trae los comandos exactos, la salida roja antes de implementar y la verde después.

## Riesgos y rollback

- **Ids:** con drone de Ostinato, id y posición coinciden, así que nada cambia en el cable; el riesgo es un error al reescribir una de las diez llamadas. Mitigación: revisión línea a línea y la prueba en vivo.
- **Sesiones antiguas sin `server_port`:** dejan de abrirse con un mensaje claro; hoy se abrían y fallaban al conectar al puerto 0.
- **Rollback:** revertir el commit de OST-022a.

## Resultados

**Implementer (Sonnet), una ronda:**
- **Rojo:**
  - `tests\tst_sessioncheck.cpp(20): fatal error C1083: No se puede abrir el archivo incluir: 'sessioncheck.h'`;
  - `FAIL! : TestPbRpcChannel::blobWriteFailureFailsCall() 'call.controller.Failed()' returned FALSE.`, con `Totals: 2 passed, 1 failed` en esa ejecución.
- **Verde:** `tst_sessioncheck` 10 passed; `tst_pbrpcchannel` 37 passed; `ctest --preset msvc-release` 27/27 y, en WSL, `ctest --preset linux-release` 27/27.
- **Decisiones propias:**
  - `viewCapturePending_` guarda ids de puerto, porque el ack conoce `portId->id()`;
  - el "fallo una sola vez" del blob usa `controller->Failed()` como marca, así que `rpc/pbrpcchannel.h` no cambia;
  - una posición fuera de rango la avisa `portIdAt()` con un `qWarning`;
  - el error de la sesión termina en ". The session was not opened."

**Revisión de Opus: PASS**
- **Diff leído entero:**
  - los 9 archivos del alcance, `git diff --check` limpio, LF, sin datos personales;
  - las diez llamadas comprobadas una a una;
  - una lista de puertos que quedara vacía no hace nada en drone, porque sus funciones recorren solo la lista recibida (`server/myservice.cpp:732` y `:764`, entre otras) y ninguna trata la lista vacía como "todos".
- **Ejecutado por Opus:**
  - build de Windows sin errores; su único aviso ya existía (`client/streamconfigdialog.cpp(857)` C4805, de OST-022b);
  - `ctest --preset msvc-release` 27/27, con `tst_sessioncheck` 10 passed y `tst_pbrpcchannel` 37 passed;
  - WSL `ctest --preset linux-release` 27/27;
  - recompilados en WSL los archivos tocados, sus únicos avisos de GCC están en líneas que no cambian (`rpc/pbrpcchannel.cpp:214` y `:238`, que pasan a OST-022b).
- **qt-cpp-review:** el linter no da nada en las líneas nuevas. Sus 5 avisos ya existían: DEP-4, TMO-1, API-5 y dos DEP-7.
- **security-review:**
  - la sesión se valida antes de tocar nada;
  - el error no copia texto del archivo: `QMessageBox` interpretaría HTML, y lo comprueba `errorQuotesNoFileText`;
  - un blob que no se puede escribir ya no da una captura truncada por buena;
  - la guarda de View Capture evita escribir en un archivo ya borrado (uso de memoria liberada).

**Prueba en vivo en loopback (2026-12-06)**
- **Montaje:**
  - instalación portable en `out/live-test/ost022a`, con `bin/drone.ini` en `Include=Adapter for loopback traffic capture`;
  - la GUI con `-d`, con su drone en `127.0.0.1:7878` y el token automático;
  - sin streams y sin captura: no se envió ni se capturó ningún paquete;
  - la GUI se manejó por UI Automation. Log, fuera de git: `out/live-test/gui-ost022a-1.log`.

1. Al seleccionar la columna del puerto en Port Statistics se activan todos los botones.
2. **Clear:** `clearStats` y `clearStreamStats` salen con `port_id { id: 0 }`. **PASS.**
3. **Start y Stop Transmit:** `startTransmit` y `stopTransmit` con `id: 0`, respuesta `Ack`, y Sent Frames sigue en 0. **PASS.**
4. **Fetch Stream Stats:** `getStreamStats` con `id: 0`, sin el aviso "Port is still transmitting", y se abre el dock "Stream Statistics". **PASS.**
5. **View Capture:** `getCaptureBuffer` con `id: 0`, llega el blob vacío (`bin blob rcvd 0/0`), se procesa el ack y sale "Can't find Wireshark". **PASS.**
6. **View Capture dos veces seguidas:** la primera terminó antes del segundo clic, así que la guarda no se pudo provocar en vivo; la cubre la revisión. El segundo quedó en cola detrás del aviso abierto y terminó al cerrarlo. En total, 3 View Capture, 3 acks y 3 avisos, sin fallos ni posiciones descartadas.
- **Archivo temporal:** sigue abierto tras `close()`. Es lo que documenta Qt: mientras exista el objeto, `QTemporaryFile` lo mantiene "open internally". No cambia respecto a upstream.
- **Hallazgo de upstream:** `Port` no borra su `capFile_` al destruirse, así que la última captura de cada puerto se queda en `%TEMP%` al salir. Se borró la de esta prueba (0 bytes) y se anota como pendiente.
- **Logs:** ningún error ni aviso, ningún hexadecimal de 64 caracteres, y el token automático sale como `"<redacted>"`.
- **Cierre:** la GUI salió con `WindowPattern.Close` y paró su drone; no quedó ningún proceso, el puerto 7878 quedó libre y `drone.ini` sigue solo con `PortList`.

## Aprobaciones

- Revisión de Opus: **PASS** (2026-12-06).
- Aprobación del usuario: la tarea, "Sigue con las correcciones" (2026-12-06). La prueba en vivo en loopback: "Sí, en loopback (Recomendado)" (2026-12-06). Sin dependencias, descargas, `sudo`, push ni release.
