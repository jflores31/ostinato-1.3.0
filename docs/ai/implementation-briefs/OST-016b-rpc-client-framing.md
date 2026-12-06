# Brief de implementación — OST-016b: framing del cliente RPC

- **Plan:** Plan Maestro, "Cierre de la Fase 1", Tarea 16 (Review Focus 7 y 8). Sale de la revisión de OST-016 (`d2a8bb8`). El usuario la pidió: "Si continua con ost-016b" (2026-12-05).
- **Riesgo (§34.7):** medio.
  - Afecta a todo lo que la GUI lee de drone.
  - No hay dependencias nuevas ni cambios de protocolo.
  - Los tests usan un `QTcpServer` en `127.0.0.1:0`. La comprobación manual va contra el drone local y no transmite.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `d2a8bb8`.

## Objetivo
La GUI lee bien cualquier secuencia válida de mensajes de drone, la parta TCP como la parta. Ante una secuencia que no tiene sentido, cierra la conexión en lugar de desincronizarse.
1. Una cabecera partida entre dos lecturas se recompone.
2. Una notificación, un error o una respuesta cuyo cuerpo llega en trozos se procesa cuando está entero.
3. Una RESPONSE sin llamada pendiente, o para otro método, cierra la conexión, como ERROR y BINBLOB desde OST-016.
4. Un BINBLOB de más de 2 GiB no desborda los contadores.
5. Un cuerpo que no es protobuf válido no cuenta como éxito:
   - en una respuesta, la llamada falla con un error;
   - en una notificación, se descarta con un aviso.

## Comportamiento actual (evidencia del scout, comprobada por Opus)
Las líneas son de `rpc/pbrpcchannel.cpp` en `d2a8bb8`, salvo que se diga otra cosa.

**Cómo se lee.** `on_mpSocket_readyRead()` (`:271-575`) lee mediante `inStream`, un `CopyingInputStreamAdaptor` sobre `PbQtInputStream` (`rpc/pbqtio.h:6-20`).

**Cabecera partida, el fallo principal:**
- Si hay menos de 8 bytes, `:290-294` los devuelve con `BackUp` y salta a `_exit`.
- En `_exit` (`:562-570`), `Next()` vuelve a dar esos mismos bytes. Como son menos de 8, no se hace `BackUp` y se pierden.
- Lo mismo pasa con 1 a 7 bytes sobrantes al final de un mensaje.
- Además, tras `BackUp(n)` el adaptador devuelve primero solo esos `n` bytes, sin juntarlos con los nuevos (`vcpkg_installed/x64-windows-static-md/include/google/protobuf/io/zero_copy_stream_impl_lite.h:254-256`). Así una cabecera partida no se leería entera aunque no se perdiera.

**Notificación partida:**
- `ParseFromBoundedZeroCopyStream(inStream, len)` (`:499`) no espera al cuerpo entero, e ignora el resultado.
- Lo que falta del cuerpo se lee después como si fuera una cabecera.

**RESPONSE inesperada:**
- Sin llamada pendiente (`:385-389`) o para otro método (`:391-396`), salta a `_error_exit` (`:557-561`).
- Allí `Skip(len)` salta solo lo que ha llegado, con el resultado ignorado: se desincroniza.
- Para otro método, además, la llamada se queda pendiente.

**BINBLOB de más de 2 GiB:**
- Su longitud no se limita (`:306-310` excluye BINBLOB, a propósito: va a un archivo).
- Pero `l = qMin(msgLen, int(len - cumLen))` (`:360`) da un negativo por encima de 2^31.

**Cuerpo mal formado:**
- `response->ParseFromArray(...)` (`:422-423`) ignora el resultado. Unos bytes que no son protobuf pueden dejar una respuesta a medias que pasa `IsInitialized()` (`:438-448`) y cuenta como éxito.
- La notificación igual (`:499`).

**`PbQtInputStream::Read()`** (`rpc/pbqtio.h:11-16`) devuelve 0 cuando no hay datos. Por eso `Next() == false` no significa fin de la conexión.

**Tipos:** `cumLen` es `quint32` (`rpc/pbrpcchannel.h:89`) y `len` es `quint32` (`:92`). `buffer` (`:87`) y `errorBuf` (`:88`) acumulan los cuerpos.

**Lo que envía drone** (`rpc/rpcconn.cpp`):
- ERROR: `:127-138`.
- BINBLOB: `:140-161`. Es **solo un BINBLOB, sin RESPONSE detrás**: el `goto _exit` de `:160` salta la respuesta. Un blob vacío es una cabecera de longitud 0 sin cuerpo.
- RESPONSE: `:174-191`.
- NOTIFY: `:206-242`, en cualquier frontera de mensaje, también entre una petición y su respuesta.
- drone lee cada mensaje mirando la cabecera con `peek` y esperando a tener el mensaje entero (`:279-311`).

**Lo que espera la GUI:**
- La descarga de una captura (`client/portgroup.cpp:1753-1782`) pone un `QFile` como blob, y su `done` (`:1784-1822`) cierra el archivo y abre el visor.
- La notificación (`common/protocol.proto:308-315`: `required NotifType notif_type = 1; optional PortIdList port_id_list = 6;`) la copia el slot (`client/portgroup.cpp:333-379`) antes de que el canal la borre.

## Comportamiento deseado
**Lectura.** El canal deja de leer con un `CopyingInputStreamAdaptor`: lee directamente del `QTcpSocket`, como drone.
- `inStream` desaparece; `outStream` se queda para escribir las peticiones.
- `buffer` y `errorBuf` desaparecen.
- `cumLen` pasa a 64 bits.

**Bucle de `on_mpSocket_readyRead()`.** Conserva `restartCallTimer()` al entrar y procesa mensajes mientras `mpSocket->state() == QAbstractSocket::ConnectedState`. La condición se vuelve a mirar después de cada `done->Run()` y de cada `emit notification(...)`, porque los dos pueden cerrar la conexión: un `done` que llama a `tearDown()`, por ejemplo.

Para cada mensaje:
1. **Cabecera.** Si no se está leyendo un mensaje:
   - con menos de `PB_HDR_SIZE` bytes disponibles (`bytesAvailable()`), se sale y se espera al siguiente `readyRead`;
   - si no, se leen los 8 bytes y se sacan `type`, `methodId` y `len`.
2. **Comprobaciones de la cabecera**, antes de esperar el cuerpo. Cada una hace `qWarning`, `abortBadData()` y sale:
   - RESPONSE, ERROR o NOTIFY con `!rpcMessageLengthAcceptable(len, true)` (como ahora);
   - **RESPONSE**, ERROR o BINBLOB sin llamada pendiente o con `methodId != pendingMethodId` (lo nuevo es RESPONSE);
   - BINBLOB cuyo controller no tiene `binaryBlob()` (como ahora);
   - **un tipo que no es RESPONSE, BINBLOB, ERROR ni NOTIFY**. Hoy lo para el `default:` (`:524-527`); con lectura directa hay que pararlo aquí, para no esperar un cuerpo de hasta 4 GiB.

   Pasadas las comprobaciones, se marca que se está leyendo un mensaje (`parsing = true`, `cumLen = 0`).
3. **Cuerpo de un BINBLOB.** Se escribe en el dispositivo por trozos, según llega:
   - cada trozo es como mucho `min(bytesAvailable(), len - cumLen, 64 KiB)`;
   - la aritmética es de 64 bits, sin `int(len - cumLen)`;
   - si `cumLen < len` cuando ya no hay más datos, se sale y se espera.
4. **Cuerpo de los demás tipos** (≤ 64 MiB por el paso 2):
   - si `bytesAvailable() < len`, se sale y se espera;
   - si no, `mpSocket->read(len)` lo lee entero. Si `read` no da `len` bytes, `abortBadData()`.
   - El buffer del socket no se limita: `readBufferSize()` sigue en 0.
5. **Mensaje entero**: `parsing = false`, y según el tipo:
   - **RESPONSE:**
     - si `len > 0` y `ParsePartialFromArray` falla, `controller->SetFailed("Malformed reply from drone")`;
     - si el parseo va bien, o si `len == 0`, y la respuesta no está inicializada, el `SetFailed("Required fields missing")` de hoy, con sus `qDebug`;
     - después se termina la llamada.
   - **ERROR:** `SetFailed(QString::fromUtf8(body))` y se termina la llamada.
   - **BINBLOB:** se termina la llamada. Un blob de longitud 0 la termina enseguida.
   - **NOTIFY:**
     - se crea con `notifPrototype.New()`;
     - si `len > 0` y `ParsePartialFromArray` falla, `qWarning` y se descarta, sin cortar la conexión;
     - si no está inicializada, los avisos de hoy y se descarta;
     - si no, `emit notification(methodId, notif)`;
     - en todos los casos se borra (puede ser un `std::unique_ptr` local; el miembro `notif` puede desaparecer);
     - no termina ninguna llamada.

**Terminar la llamada** es lo de hoy (`:531-553`), en una función privada:
1. `callTimer_->stop()`;
2. `done->Run()`;
3. reiniciar `pendingMethodId`, `method`, `controller`, `response` e `isPending`;
4. empezar la siguiente llamada de la cola, si la hay.

**Al desconectar o al vencer el timeout**, `resetConnectionState()` limpia también el estado de lectura: `parsing`, `cumLen` y la cabecera. Solo recrea `outStream`.

**Lo que no cambia:**
- los mensajes de log y su nivel;
- los `qDebug` de las respuestas (salvo el método 13) y de las notificaciones;
- `restartCallTimer()` al entrar en `readyRead`;
- la interfaz pública de `PbRpcChannel`: constructor, `establish`, `tearDown`, `setCallTimeout`, `callTimeout`, `CallMethod` y las señales;
- el formato del cable.

**Estilo:** el del archivo (`qDebug`/`qWarning` estilo printf, miembros existentes). En el código nuevo, un bucle y funciones pequeñas, sin `goto`.

## Alcance permitido
- `rpc/pbrpcchannel.h`, `rpc/pbrpcchannel.cpp`
- `tests/tst_pbrpcchannel.cpp`: slots y helpers nuevos; los 9 slots de hoy no cambian de comportamiento.
- `docs/next/SECURITY_MODEL.md`, solo la fila de `:28`:
  - quitar "Still open (OST-016b)…";
  - decir que la cabecera y los cuerpos se recomponen y que una RESPONSE inesperada corta la conexión;
  - citas `ruta:línea` actualizadas.

## Fuera de alcance
- `rpc/pbqtio.h` y todo el lado de drone (`rpc/rpcconn.*`, `rpc/rpcserver.*`). drone sigue usando `PbQtInputStream`.
- `int len = blob->size()` en drone (`rpc/rpcconn.cpp:125`, `:143`) para blobs de más de 2 GiB.
- Un fallo al escribir el blob (`QIODevice::write` que escribe menos, por ejemplo con el disco lleno), y que `processViewCaptureAck` no cierre el archivo cuando la llamada falla (`client/portgroup.cpp:1795-1801`).
- Los `done` que no se ejecutan al desconectar (OST-303) y `getStreamStats` (`client/portgroup.cpp:2040-2065`).
- README: el cambio no se ve desde fuera.

## Interfaces y compatibilidad
- Sin cambios públicos ni de protocolo. Un drone 1.3.0 de upstream envía exactamente lo que se acepta aquí: no envía RESPONSE sin petición, ni RESPONSE tras un BINBLOB, ni tipos desconocidos.
- Memoria: un cuerpo de hasta 64 MiB espera entero en el buffer del socket y luego se copia una vez. Es del mismo orden que hoy (`buffer`, más `ParseFromArray`).

## Dependencias y licencia
Ninguna nueva.

## Tests
Primero los tests, que deben fallar con el código actual; después la implementación.

Slots nuevos en `tests/tst_pbrpcchannel.cpp`, con los helpers que ya hay (`frame()`, `Call`, `compatibleBody()`, `connectChannel()`, `waitForRequest()`):
- Para las notificaciones, un helper que construya un `OstProto::Notification` (`portConfigChanged` con N `port_id`).
- La notificación se copia en una lambda conectada directamente a `PbRpcChannel::notification`: el canal la borra al volver del `emit`, así que un `QSignalSpy` guardaría un puntero inválido.
- Cada escritura parcial va con `flush()` y una espera (`QTest::qWait`) para que llegue en otra lectura.

| Slot | Montaje | Se espera |
|---|---|---|
| `splitHeaderIsReassembled` (filas: corte en 1, 4, 7, 8 y 9 bytes) | RESPONSE de `checkVersion` con notas de 60 bytes; se envía `left(corte)` y, 100 ms después, el resto | El `done` se ejecuta una vez, sin `Failed()`, con las notas enviadas; no hay `error` |
| `replyByteByByte` | El mismo mensaje, un byte por escritura | Igual que la anterior |
| `messageAndNextHeaderInOneWrite` | Una escritura con una NOTIFY entera (3 puertos) y los 3 primeros bytes de la cabecera de la RESPONSE; 100 ms después, el resto | Una notificación con los 3 puertos; el `done` sin `Failed()`; no hay `error` |
| `notificationInPieces` | NOTIFY con 300 puertos, con el cuerpo en dos mitades separadas 100 ms; detrás, en la segunda escritura, la RESPONSE entera de la llamada pendiente | Una sola notificación, con los 300 puertos; el `done` sin `Failed()`; no hay `error` |
| `errorInPieces` | ERROR de la llamada pendiente con el texto "drone says no", cortado dentro de la cabecera (5 bytes) y dentro del cuerpo | El `done` una vez, con `Failed()` y `ErrorString() == "drone says no"` |
| `blobInPieces` | Blob `QBuffer`; BINBLOB de 1000 bytes en 3 escrituras; después, otra llamada con su respuesta | El blob tiene esos 1000 bytes; el primer `done` una vez, sin `Failed()`; la segunda llamada termina bien (no queda nada del blob) |
| `emptyBlobCompletesCall` | BINBLOB de longitud 0 | El `done` una vez, sin `Failed()`; el blob vacío; no hay `error` |
| `blobBeyond2GiB` | BINBLOB que declara `0x80000000 + 100` bytes y 100 bytes de datos | Tras 500 ms, el blob tiene esos 100 bytes; no hay `error` ni desconexión; el `done` no se ejecutó (falla hoy por `int(len - cumLen)`) |
| `unexpectedResponseAborts` (filas: `withoutCall`, `otherMethod`) | RESPONSE con cuerpo válido, sin llamada pendiente o para `checkVersionId() + 1` | `error(SslInvalidUserDataError)` y `disconnected` en menos de 2 s; el `done` no se ejecutó |
| `unknownTypeAbortsAtHeader` | Solo una cabecera de tipo 7 que declara 1000 bytes, sin cuerpo | `error(SslInvalidUserDataError)` y `disconnected` en menos de 2 s |
| `malformedReplyFailsCall` | RESPONSE de la llamada pendiente con cuerpo `"\xff\xff\xff\xff\xff"` | El `done` una vez, con `Failed()`; la conexión sigue abierta y una llamada siguiente termina bien |
| `malformedNotificationIsDropped` | NOTIFY con cuerpo `"\xff\xff\xff\xff\xff"` y detrás una NOTIFY válida | Solo se recibe la válida; no hay `error`; la conexión sigue abierta |
| `doneThatTearsDownStopsReading` | Un closure que llama a `tearDown()` del canal en `Run()`. En una escritura, la RESPONSE de la llamada y otra RESPONSE del mismo método (que sería inesperada) | El `done` una vez; ninguna señal `error`; `disconnected` llega |

- **Regresión:** los 9 slots de hoy y los 19 tests restantes de ctest, incluido `tst_signalconnections`.
- **Windows:** build sin avisos nuevos y `ctest --preset msvc-release`.
- **Linux:** en WSL, `cmake --build --preset linux-release` y `ctest --preset linux-release`. Si WSL no está disponible, dilo con la salida real.
- **Comprobación manual: la hace Opus, no tú.** Sin transmitir.
  1. Instalación limpia en `out/live-test/ost016b`, con el `drone.ini` de solo loopback y un `ostinato.ini` sin `CallTimeout` (30 s), con `WiresharkPath` apuntando a un archivo que no existe.
  2. drone a mano con `-a 127.0.0.1`; la GUI con `-c out/live-test/ost016-10k.ossn`. Se espera: el log sin avisos ni desconexiones, y la sonda `count_streams.py` da 10 000 streams.
  3. Captura en el puerto de loopback, que es pasiva y no envía nada: Start Capture, unos segundos, Stop Capture y View Capture. La descarga es un BINBLOB. Se espera que termine sin "Bad data" ni desconexión, y que el log diga "Wireshark does not exist at …", que solo aparece si la llamada terminó sin fallo.

## Criterios de aceptación
- [x] Rojo antes de implementar: se muestra la salida de los slots nuevos contra el código de `d2a8bb8`. Deben fallar al menos `splitHeaderIsReassembled` (alguna fila), `replyByteByByte`, `notificationInPieces`, `blobBeyond2GiB`, `unexpectedResponseAborts` y `malformedReplyFailsCall`. Los que pasen ya, se dicen. (Informe del implementer, en "Resultados".)
- [x] Pasan los 22 slots de `tst_pbrpcchannel`, con todas sus filas (`Totals: 34 passed, 0 failed`).
- [x] `ctest --preset msvc-release` 20/20 con la salida real, sin avisos de compilación nuevos.
- [x] `ctest --preset linux-release` en WSL en verde (20/20). Los dos avisos de GCC son de líneas de upstream.
- [x] En `rpc/pbrpcchannel.cpp` no quedan `inStream`, `Skip(`, `BackUp(`, `ParseFromBoundedZeroCopyStream` ni `int(len - cumLen)`.
- [x] La fila de `SECURITY_MODEL.md` describe el comportamiento nuevo, con citas que existen (una corregida por Opus en la revisión).
- [x] Ningún archivo fuera del alcance. Archivos en LF y ASCII.
- [x] Comandos exactos y resultados reales en el informe.

## Riesgos y rollback
- **Más memoria transitoria con mensajes grandes:** hasta 64 MiB en el buffer del socket, más la copia. Es del mismo orden que hoy y lo acota el límite de OST-016.
- **Un drone que no es de upstream** y envía una RESPONSE sin petición ahora pierde la conexión, en vez de ver el mensaje descartado. Es lo coherente con ERROR y BINBLOB; con un drone 1.3.0 no pasa (`rpc/rpcconn.cpp:117-191`).
- **Reentrada:** un `done` o un slot de notificación que cierra la conexión o borra el canal. Lo primero se cubre mirando el estado del socket tras cada `Run()` y cada `emit`. Que se borre el canal desde un `done` no pasa en `PortGroup` y queda fuera.
- **Rollback:** `git revert` del commit de OST-016b.

## Resultados (revisión de Opus, 2026-12-05)
- **Informe del implementer, rojo y verde:**
  - Contra `d2a8bb8` fallaron:
    - `splitHeaderIsReassembled`, filas 1, 4 y 7;
    - `replyByteByByte` y `messageAndNextHeaderInOneWrite`;
    - `notificationInPieces`, `errorInPieces` y `blobInPieces`;
    - `unexpectedResponseAborts`, las dos filas;
    - `malformedReplyFailsCall` y `malformedNotificationIsDropped`.
  - `blobBeyond2GiB` hizo caer el test con `libprotobuf FATAL ... BackUp() can't be negative`.
  - Ya pasaban, y quedan como regresión: `splitHeaderIsReassembled` (filas 8 y 9), `emptyBlobCompletesCall`, `unknownTypeAbortsAtHeader` y `doneThatTearsDownStopsReading`.
  - Desviación del brief, que se acepta: en `malformedReplyFailsCall`, el cuerpo es `compatibleBody()` seguido de basura, no solo basura.
    - Con solo basura falta el campo obligatorio, así que el código viejo ya fallaba la llamada con "Required fields missing" y el test no habría estado en rojo.
    - Con el campo y basura detrás, el `ParseFromArray` viejo devuelve false, pero deja una respuesta que parece completa.
    - El test pide además "Malformed" en `ErrorString()`.
- **Build y tests, ejecutados por Opus:**
  - **Windows:**
    - Con `rpc/pbrpcchannel.cpp` y `tests/tst_pbrpcchannel.cpp` tocados, `cmake --build --preset msvc-release` compila sin avisos.
    - `tst_pbrpcchannel`: `Totals: 34 passed, 0 failed, 0 skipped, 0 blacklisted, 11566ms` (22 slots, 32 casos).
    - `ctest --preset msvc-release`: `100% tests passed, 0 tests failed out of 20`.
  - **WSL:**
    - `cmake --build --preset linux-release` y `ctest --preset linux-release`: `100% tests passed, 0 tests failed out of 20`.
    - GCC da dos avisos en líneas de upstream que el cambio no toca: `rpc/pbrpcchannel.cpp:212` (`%d` con `qsizetype`) y `:236` (`ByteSize()` obsoleto). Son los mismos de OST-016, que entonces estaban en `:218` y `:242`.
- **Comprobaciones del diff:**
  - En `rpc/pbrpcchannel.cpp` no queda `inStream`, `Skip(`, `BackUp(`, `ParseFromBoundedZeroCopyStream` ni `int(len - cumLen)`.
  - `PbQtInputStream` sigue solo en el lado de drone (`rpc/pbqtio.h`, `rpc/rpcconn.*`).
  - `git diff --check` no da nada.
  - Los cuatro archivos están en LF y ASCII; el brief, en español como los anteriores.
- **`qt-cpp-review`, linter:** solo reglas de estilo, que se aceptan como en OST-016:
  - `VAR-3`;
  - `TMO-1`, que es la API de OST-016;
  - `DEP-10`, por `QSignalSpy::count()`.
  - Los `ERR-1` de `tst_pbrpcchannel.cpp:370`, `:661`, `:700` y `:721` son falsos positivos: `blob.open()` va dentro de `QVERIFY`.
- **`qt-cpp-review`, análisis por dominios** (en la sesión, sin agentes): sin defectos nuevos.
  - **Propiedad:** la notificación es un `std::unique_ptr` local.
    - En `d2a8bb8` también se borraba al volver del `emit`.
    - `PortGroup` la recibe en el mismo hilo, con conexión directa (`client/portgroup.cpp:94-97`), y la copia en el slot.
  - **Aritmética:**
    - `cumLen` es de 64 bits;
    - `qint64(len - cumLen)` no es negativo, porque `cumLen <= len`;
    - `int(len)` cabe en `ParsePartialFromArray`, porque la cabecera limita `len` a 64 MiB.
  - **Reentrada:** `abortBadData()`, y un `done` o un slot que llaman a `tearDown()`, dejan el socket fuera de `ConnectedState`, así que el bucle sale.
  - **Memoria:**
    - `ParsePartialFromArray` vacía el mensaje antes de leer.
    - Un cuerpo espera entero en el buffer del socket, 64 MiB como mucho.
    - Un `readyRead` que llega sin el cuerpo entero solo mira `bytesAvailable()`.
- **`security-review`:**
  - Ninguna cabecera hace esperar más de 64 MiB en memoria: un tipo desconocido corta la conexión al llegar la cabecera, y RESPONSE, ERROR y NOTIFY están limitados.
  - Una RESPONSE, un ERROR o un BINBLOB que no responden a la llamada en vuelo cortan la conexión, así que el flujo no se desincroniza.
  - Un cuerpo mal formado hace fallar la llamada, o se descarta si es una notificación, sin leer más allá de `len`.
  - **Riesgo abierto, que ya existía:** `finishCall()` conserva el orden de upstream, así que `done->Run()` se ejecuta con `isPending` todavía activo. Si el `done` abre un diálogo modal, como el aviso de Wireshark de `processViewCaptureAck` (`client/portgroup.cpp:1808-1811`), mientras está abierto puede entrar otro `readyRead`:
    1. Una notificación reinicia el temporizador. Si el diálogo sigue abierto más de `CallTimeout`, la conexión se corta sin motivo.
    2. Un drone hostil que envíe otra RESPONSE del mismo método haría ejecutar el mismo `done` dos veces.

    Un drone 1.3.0 no hace lo segundo, y lo primero necesita una notificación con el diálogo abierto 30 s. Se cierra con una guarda en `on_mpSocket_readyRead()` mientras corre `done->Run()`: el bucle de fuera sigue leyendo al volver.

    **Corrección (OST-016c):** este riesgo estaba mal explicado y no existe así.
    - Qt no emite `readyRead()` de forma recursiva ("readyRead() is not emitted recursively", documentación de `QIODevice::readyRead`), y el slot está conectado de forma directa.
    - Por eso, mientras corre `done->Run()`, no se vuelve a entrar en `on_mpSocket_readyRead()`: lo que llega espera en el buffer.
    - Además, el temporizador está parado durante el `done`.
    - Lo que sí pasaba era otra cosa: que la conexión se reinicie, y se reconecte, durante el `done`. Al volver, `finishCall()` borraba el estado de la conexión nueva. Lo corrige OST-016c (`docs/ai/implementation-briefs/OST-016c-rpc-reset-during-done.md`).
- **Corrección de Opus:** en `SECURITY_MODEL.md:28`, la cita de las comprobaciones de la cabecera pasa de `:267-319` a `:267-317`.
- **Comprobación manual, sin tráfico.** Montaje:
  - instalación limpia en `out/live-test/ost016b`;
  - `bin/drone.ini` con el `PortList` de solo loopback;
  - `bin/ostinato.ini` sin `CallTimeout`, es decir 30 s, y con `WiresharkPath=C:/nonexistent/wireshark.exe`;
  - drone a mano con `-a 127.0.0.1`: escuchaba solo en `127.0.0.1:7878` y su único puerto era Loopback;
  - la GUI con `-d -c out/live-test/ost016-10k.ossn`.

  Pasos:
  1. **Primer intento, con drone en `-d`.**
     - drone escribió unos 6 MB de depuración al crear los 10 000 streams, y `addStream` pasó 30 s sin enviar nada.
     - La GUI registró "no progress on method 5:addStream from 127.0.0.1:7878 in 30000 ms; aborting" y reconectó. drone respondió después, por la conexión ya cerrada.
     - Es el timeout de OST-016 funcionando como debe. Lo provocó la depuración de drone, que en OST-016 no se usó.
     - Para depurar drone con sesiones grandes, conviene subir `CallTimeout` o ponerlo a 0.
  2. **Con drone sin `-d`.** La sesión se aplicó entera:
     - en el log de la GUI están `addStream`, `modifyStream` y `build`, sin avisos ni desconexiones;
     - la sonda `count_streams.py` dio `port 0: 10000 streams, ids 1..10000`.
  3. **Captura en el puerto Loopback, por UIA:**
     - Se selecciona la columna "Port 0-0" con `SelectionItemPattern` sobre una celda, porque la tabla usa `SelectColumns`; sobre la cabecera no funciona.
     - Start Capture, 5 s, Stop Capture y View Capture.
     - En el log: `startCapture` y `stopCapture` con respuesta; después `getCaptureBuffer`, "bin blob rcvd 1714/1714" y `processViewCaptureAck`.
     - Se abrió "Can't find Wireshark" con "C:/nonexistent/wireshark.exe does not exist!", y la ventana de logs tiene una entrada Error a las 20:44:35. Esa rama solo se alcanza si la llamada terminó sin fallo.
     - Con el diálogo abierto otros 35 s, más que `CallTimeout`, no hubo timeout ni desconexión.
  4. **Cierre:** el OK del diálogo y File → Exit por UIA, y drone con `Stop-Process`. Las únicas desconexiones del log son las del cierre.
- **Veredicto: PASS.**

## Aprobaciones
- Revisión de Opus: PASS (2026-12-05), detalles en "Resultados".
- Aprobación del usuario: **no hace falta más.** El riesgo es medio, sin dependencias, descargas, `sudo`, red real, push ni release. El usuario pidió la tarea ("Si continua con ost-016b").
