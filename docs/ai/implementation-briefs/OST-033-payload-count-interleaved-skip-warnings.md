# Brief de implementación — OST-033: recuento de variación del payload, paquetes vacíos en Interleaved y avisos de GCC

- **Plan:** "Ostinato Next Plan Maestro", "Mejoras pendientes", puntos D53 y D54 (revisión de OST-032) y D39.
- **Riesgo (§34.7):** medio.
  - D54 reescribe cómo recorre drone el horario de la lista en modo Interleaved: el código pasa a un helper puro, sin cambiar el horario.
  - D53 cambia el recuento de variación de UDP, TCP y 802.3 (no el del stream).
  - D39 es texto de depuración y llamadas de protobuf.
  - No toca el `.proto`, el RPC ni la GUI.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `8f9490c`.

## Objetivo
1. **D53.** `AbstractProtocol::protocolFramePayloadVariableCount()` devuelve el recuento que calcula, no `false`.
2. **D54.** En Interleaved, el paso que cuenta los paquetes y el que los construye recorren el mismo horario con un helper puro, y deciden igual qué paquetes se omiten:
   - un paquete de longitud `<= 0` se omite, pero el stream sigue su horario y su índice, como en el modo secuencial;
   - `totalPkts` es exactamente el número de paquetes que se añaden, así que el conjunto se cierra.
3. **D39.** No queda ningún aviso `-Wformat` ni de `ByteSize()` obsoleto en los archivos de la lista.

## Decisiones del usuario (2026-12-07)
- Pidió la tarea y después el push y el PR: "Haz lo recomendado y luego push y el pr" (lo recomendado eran D53, D54 y D39).
- Prueba en vivo: "Sí, sin tráfico (Recomendado)". Sesión generada en modo Interleaved, solo build, sin Start, solo UIA. La hace Opus después de la revisión.

## Decisiones de Opus (no preguntadas; se dicen al usuario al cerrar)
- **Un paquete de longitud `<= 0` se omite y el stream sigue su horario**, como hace el modo secuencial (`server/abstractport.cpp:390-391`, donde `j` avanza). La otra opción, rechazar el stream con un error, cambiaría lo que acepta drone, y la importación PCAP puede crear una longitud de 4 (`frame_len = inclLen + 4` con `inclLen` 0).
- **Marca T-Tag en Interleaved:** va en el primer paquete *añadido* de una ráfaga cuyo inicio está en o después de la marca siguiente del stream. Si ningún paquete se omite, es lo de hoy: el primer paquete de la ráfaga. Si se omite la ráfaga entera, la marca la pone la siguiente.
- **Sin paquetes que añadir** (`totalPkts == 0`): no se crea el conjunto. La lista queda vacía, como sin streams activos (`:548-552`).
- **El horario no cambia.** Se conserva la comparación de hoy, `schedSec > sec || schedNsec > nsec` (`:729`, `:806`), aunque no es lexicográfica: es D55, se anota en el plan y queda fuera de esta tarea.
- **D39 incluye los otros `ByteSize()` del árbol** (`common/nativefileformat.cpp`, 7 llamadas) y `%d` con `buf.size()` en `common/nativefileformat.cpp:337`. Son el mismo aviso y el scout los encontró.
- **El comentario de documentación de `protocolFramePayloadVariableCount()`** (`common/abstractprotocol.cpp:814-820`) es una copia del de `protocolFramePayloadSize()`. Se corrige.

## Comportamiento actual (evidencia del scout, verificada por Opus en `8f9490c`)
### D53
- `common/abstractprotocol.cpp:821-839`: calcula `count`, con el lcm de los recuentos de los protocolos siguientes que varían y, si hay `parent`, el de su payload, y devuelve `false` (`:838`).
- **Llamadores:** `common/udp.cpp:425-430` (salvo que se fijen a mano la longitud y el checksum), `common/tcp.cpp:591-598` (salvo checksum fijo) y `common/dot3.cpp:188-193`. Los tres pasan el resultado a `lcmCount()`, que trata el 0 como 1 (`common/abstractprotocol.cpp:1137-1138`). `common/userscript.cpp:660-672` solo lo reenvía a `parent_`.
- **Efecto:** UDP, TCP y 802.3 nunca suman la variación de su payload. El recuento del stream no cambia (`common/streambase.cpp:529-553` ya hace el lcm con el payload), pero el del protocolo, y su `isProtocolFrameValueVariable()` (`:719-722`, `> 1`), no son correctos.
- **Payload** (`common/payload.cpp:238-249`): con patrón Random, el recuento es `frameCount()` (como mucho `INT_MAX`); con otro patrón, el lcm con `frameSizeVariableCount()`.

### D54
- `server/abstractport.cpp`, `updatePacketListInterleaved()` (`:516-888`):
  - **Paso que cuenta** (`:724-773`): cada paquete programado suma 1 a `totalPkts`, sin mirar su longitud. También pone las marcas T-Tag (`:733-740`) y guarda la hora del último paquete (`:752-753`).
  - `loopNextPacketSet(totalPkts, 1, delaySec, delayNsec)` (`:785`).
  - **Paso que construye** (`:801-861`), con el mismo horario: `frameValue()` (variable) o la longitud guardada del paquete 0 (`:677-679`, fija). Con `len <= 0`, el `continue` de `:825-826` se salta el `appendToPacketList`, el `pktCount[i]++` y el avance del horario (`:835-842`).
- **`frameValue()` devuelve 0** solo si `frameLen(index) <= kFcsSize` (4; `common/streambase.cpp:594-600`, `common/streambase.h:29`). En los demás casos devuelve un valor > 0.
- **Resultado:** un stream con un paquete vacío se queda atascado en ese índice. En modo paquetes, su horario no avanza (`ibg` es 0), así que se vuelve a probar en cada tic. Se añaden **menos** paquetes que `totalPkts`.
  - El conjunto no se cierra (`server/pcaptxthread.cpp:217`): la pausa final queda en la primera secuencia y no en la última, y la secuencia de inicio no recibe `repeatSize_`.
  - Las marcas T-Tag (`:737`) y el intervalo de repetición (`:874-876`) cuentan paquetes que no están.
  - No hay ningún error. La revisión de OST-032 dijo "más paquetes"; el scout y Opus lo corrigen: son menos.
- **Ningún helper puro cubre el horario de Interleaved.** `server/packetlistcount.h` solo tiene los de la lista secuencial y `ttagRepeatPasses()`, y `tests/tst_packetlistcount.cpp` no prueba el horario.

### D39 (avisos de GCC, `-Wformat` con `qsizetype` y `ByteSize()` obsoleto)
- **`%d` con un argumento `qsizetype`:**
  - `common/pdmlreader.cpp:271-272`: `pktBuf_.size() - expPos_`;
  - `client/dumpview.cpp:182` y `:191`: `size()` de un `QByteArray`;
  - `common/abstractprotocol.cpp:634` (`proto.size()`), `:636` (`field.size()`) y `:1164` (`buf.size()`);
  - `client/packetmodel.cpp:189`: `mSelectedProtocols.size()`;
  - `common/nativefileformat.cpp:337`: `buf.size()`.
- **`ByteSize()`**, obsoleto en protobuf 3.21 (`message_lite.h:379-381`, "Please use ByteSizeLong() instead"):
  - `client/devicegroupmodel.cpp:239`;
  - `client/streammodel.cpp:257`;
  - `common/nativefileformat.cpp:67`, `:68`, `:179` (y el comentario de `:178`), `:291`, `:292`, `:296` y `:297`.
- **Cómo se hizo antes:** `%lld` con `qlonglong(...)` (`client/streamswidget.cpp:172-173`, `server/linuxport.cpp:478`) e `int(x.ByteSizeLong())` (`rpc/pbrpcchannel.cpp:238`, `rpc/rpcconn.cpp:188`).

## Comportamiento deseado
### 1. D53: `common/abstractprotocol.cpp`
- `protocolFramePayloadVariableCount()` devuelve `count`.
- El comentario de documentación dice lo que hace: el número de valores distintos que toma lo que va después del protocolo (los protocolos siguientes y, en un combo, el payload del padre), para los protocolos cuyos campos dependen del payload (el checksum de UDP o TCP, la longitud de 802.3).
- No cambia nada más. La recursión es la de hoy: solo cambia el valor de retorno.

### 2. D54: helper puro en `server/packetlistcount.h`
Interfaz (los nombres son fijos; el cuerpo lo decide el implementer):
```cpp
// One stream of the interleaved packet list. Gaps in ns: after packet k
// (counting from 0) the gap is ipg1 if k + 1 < np1, else ipg2; after burst b
// it is ibg1 if b + 1 < nb1, else ibg2 (what AbstractPort computes today)
struct InterleavedStream {
    quint64 burstSize = 1;
    quint64 ipg1 = 0, ipg2 = 0, np1 = 0;
    quint64 ibg1 = 0, ibg2 = 0, nb1 = 0;
};

enum class InterleavedVisit { Added, Skipped, Stop };

// Walks the schedule of the interleaved list from time 0, in steps of
// 'minGap' ns (0 counts as 1), while the time is below durSec.durNsec. At
// each step every stream whose next burst is due sends it: for each of its
// packets it calls
//   visit(int stream, quint64 index, quint64 sec, quint64 nsec,
//         quint64 burstSec, quint64 burstNsec)
// 'index' counts every packet of the stream, skipped ones too; sec.nsec is
// the time of the step and burstSec.burstNsec the scheduled time of the
// burst. The stream's schedule and index advance whatever 'visit' returns,
// so a skipped packet does not stall the stream. Returns false as soon as
// 'visit' returns Stop.
template <class Visit>
bool forEachInterleavedPacket(const QList<InterleavedStream> &streams,
                              quint64 minGap, quint64 durSec, quint64 durNsec,
                              Visit visit);
```
- **El horario es el de hoy**, con la misma comparación (`schedSec > sec || schedNsec > nsec` quiere decir "todavía no"), el mismo orden de streams en cada paso y los mismos acarreos de ns a s.
- Al final de cada paso, `nsec += minGap` y el acarreo.

### 3. D54: `server/abstractport.cpp`, `updatePacketListInterleaved()`
- Rellena una `QList<InterleavedStream>` con los mismos valores de hoy, en lugar de las listas `ibg1`, `ipg1`, `nb1`, `np1`, `burstSize`, `schedSec`, `schedNsec`, `pktCount` y `burstCount`.
  - `nb2` y `np2` desaparecen: nadie los lee (D52).
  - `isVariable`, `pktBuf`, `pktLen`, `hasTtag` y `streamId` se quedan.
- **Paso que cuenta:** `forEachInterleavedPacket()` con un visitante que decide la longitud sin construir el paquete:
  - streams fijos: `pktLen[i] > 0`;
  - streams variables: `frameLen(int(index)) > kFcsSize`, que equivale a que `frameValue()` devuelva > 0.

  Si el paquete se añadiría:
  - pone la marca T-Tag con la regla de "Decisiones de Opus", comparando `burstSec.burstNsec` con la marca siguiente del stream de forma lexicográfica, como hoy en `:733-740`;
  - guarda `lastPktTxSec/Nsec = sec/nsec`;
  - suma 1 a `totalPkts`;
  - devuelve `Added`.

  Si no, devuelve `Skipped`.
- **Si `totalPkts == 0`**, no llama a `loopNextPacketSet()` ni construye: va al final con `isSendQueueDirty_ = false` y devuelve los flags.
- **Paso que construye:** el mismo recorrido, con un visitante que:
  - construye el paquete como hoy (`frameValue(pktBuf_, sizeof(pktBuf_), int(index), &attrib)` en los variables, el buffer guardado en los fijos);
  - con `len <= 0` devuelve `Skipped`;
  - si `appendToPacketList(sec, nsec, buf, len)` falla, añade `packetListAppendFailed()` a los flags y devuelve `Stop`, y la función salta a `_out_of_memory` como hoy;
  - si no, devuelve `Added`.
- `delaySec/Nsec`, `setPacketListLoopMode(true, 0, 0)`, las marcas y su intervalo se calculan igual que hoy a partir de `totalPkts`, `lastPktTx*` y `ttagMarkers`.
- `qDebug("q(%d) TS = ...")` sigue en el paso que construye.

### 4. D39
- **`%d` con `qsizetype`:** `%lld` con `qlonglong(...)`. En `pdmlreader.cpp:271` se convierte la diferencia entera.
- **`ByteSize()`:** `ByteSizeLong()`, convertido como en `rpc/` (`int(...)`) cuando el destino es un `int`, y sin conversión donde el destino ya es `size_t` o `qsizetype`. Los `Q_ASSERT` comparan con el mismo tipo que la constante, sin cambiar la condición.
- El comentario de `common/nativefileformat.cpp:178` dice `ByteSizeLong()`.

## Alcance permitido
- `common/abstractprotocol.cpp`.
- `server/packetlistcount.h` y `server/abstractport.cpp`.
- `common/pdmlreader.cpp`, `common/nativefileformat.cpp`, `client/dumpview.cpp`, `client/packetmodel.cpp`, `client/devicegroupmodel.cpp` y `client/streammodel.cpp`, solo las líneas de D39.
- `tests/tst_streamcount.cpp`, `tests/tst_packetlistcount.cpp` y `tests/CMakeLists.txt` (solo si hace falta un `SOURCES` o un `LIBS` más).
- La sección "Informe del implementer" de este brief.

## Fuera de alcance
- D55: la comparación del horario de Interleaved. D38, el resto de G36, G43 y E42.
- El modo secuencial.
- La GUI, el `.proto`, el RPC, `README.md` y `docs/next`.
- El About (`client/mainwindow.cpp:439`, `:449`, `client/about.ui`): no se toca nunca.

## Interfaces y compatibilidad
- **Nuevas en `server/packetlistcount.h`:** `InterleavedStream`, `InterleavedVisit` y `forEachInterleavedPacket()`, todo header-only, sin Qt más allá de `QList` y `QtGlobal`.
- `protocolFramePayloadVariableCount()` mantiene su firma.
- **Sin cambios en el cable ni en archivos:** `ByteSizeLong()` da el mismo número que `ByteSize()` por debajo de 2 GiB.

## Dependencias y licencia
Ninguna nueva.

## Tests (TDD: primero en rojo)
### `tests/tst_packetlistcount.cpp` (ampliado)
- **`interleavedSchedule`**, horario de referencia con dos streams en modo paquetes, `minGap` 100, `durSec` 0 y `durNsec` 1000, y un visitante que añade todo:
  - stream 0: `ipg1 = ipg2 = 300`, `np1 = 0`;
  - stream 1: `ipg1 = ipg2 = 500`, `np1 = 0`;
  - ráfagas de 1 y gaps de ráfaga 0.

  Visitas esperadas, en orden, como `(stream, index, nsec)` con `sec` 0: `(0,0,0)`, `(1,0,0)`, `(0,1,300)`, `(1,1,500)`, `(0,2,600)`, `(0,3,900)`. Devuelve `true`. `burstSec.burstNsec` es igual a `sec.nsec` en cada visita.
- **`interleavedGapSplit`** (`minGap` 100, `durSec` 0, un solo stream):
  - stream 0 con `ipg1 = 400`, `ipg2 = 300`, `np1 = 2` y `durNsec` 1200: visitas en 0, 400, 700 y 1000 (el gap tras el paquete 0 es `ipg1` porque 1 < 2; los demás, `ipg2`);
  - ráfagas: `burstSize` 2, `ibg1 = 500`, `ibg2 = 400`, `nb1 = 2`, `ipg` 0 y `durNsec` 1400: visitas (índices 0 y 1) en 0, (2 y 3) en 500, (4 y 5) en 900 y (6 y 7) en 1300, con `burstNsec` igual a esos tiempos.
- **`interleavedSkippedKeepsSchedule`:** como `interleavedSchedule`, pero el visitante devuelve `Skipped` para `(0,1)`. Las visitas son las mismas seis, en el mismo orden y tiempo: el stream 0 sigue con los índices 2 y 3 en 600 y 900. Cinco `Added`.
- **`interleavedStop`:** el visitante devuelve `Stop` en la tercera visita. La función devuelve `false` y no hay cuarta visita.
- **`interleavedZeroMinGap`:** `minGap` 0, un stream con `ipg` 1 y `durNsec` 3: termina, con visitas en 0, 1 y 2.

### `tests/tst_streamcount.cpp` (ampliado)
- **`payloadVariableCountOfUdp`:** un stream Mac/Eth2/IPv4/UDP/Payload con 7 paquetes y payload Random (con `setRandomPayload()`). El UDP (`createProtocol(kUdpFieldNumber, &stream)` o el de la lista del stream) da `protocolFramePayloadVariableCount() == 7` y `protocolFrameVariableCount() == 7`. Con la longitud y el checksum fijados a mano en UDP, `protocolFrameVariableCount() == 1`.
- **`payloadVariableCountFixed`:** el mismo stream con payload de patrón fijo y longitud fija: `protocolFramePayloadVariableCount() == 1`.
- **`streamCountUnchanged`:** `StreamBase::frameVariableCount()` del stream con UDP sobre payload Random es 7, el mismo que hoy.

Si construir el stream con UDP exige más protocolos registrados que los de `initTestCase()`, se hace como en `ip4CountSaturates` (`tests/tst_streamcount.cpp:284-307`).

### Rojo esperado
- `tst_packetlistcount` no compila: faltan `InterleavedStream`, `InterleavedVisit` y `forEachInterleavedPacket`.
- `payloadVariableCountOfUdp` falla con `Actual 0` o `1`, y `Expected 7`.
- El informe copia la salida real.

### Lo que no cubren los tests unitarios (decirlo en el informe)
- `updatePacketListInterleaved()` entero: necesita un `AbstractPort` con pcap. Lo cubre la prueba en vivo de Opus.
- D39 no tiene test: se comprueba con el build de WSL sin esos avisos.

## Criterios de aceptación
- [ ] El rojo real de arriba, en el informe.
- [ ] **Windows:** build sin avisos nuevos y `ctest --preset msvc-release` con 35/35. Opus repite el build y `ctest` en WSL (`linux-release`): en los archivos de D39 no queda ningún aviso.
- [ ] **Búsquedas** (`git grep -n`, sin `git stash`):
  - `"ByteSize()" -- common client server rpc` no encuentra nada;
  - `"return false;" common/abstractprotocol.cpp` ya no está en `protocolFramePayloadVariableCount()`;
  - `"len <= 0" server/abstractport.cpp` solo en el modo secuencial y en el visitante que construye.
- [ ] **Linter:** `python <qt_review_lint.py>` sobre los archivos tocados, sin hallazgos nuevos en las líneas tocadas.
- [ ] `git diff --check` limpio. Ningún archivo fuera del alcance. Nada del About.
- [ ] El informe trae los comandos exactos y su salida real.

## Riesgos y rollback
- **El horario de Interleaved se mueve de sitio.** Los tests fijan el horario de referencia, que es el del código de hoy, y la prueba en vivo construye una lista Interleaved real.
- **D53 cambia el recuento de UDP, TCP y 802.3.** El del stream no cambia (lcm), y drone construye los mismos paquetes.
- **Rollback:** `git revert` del commit de la tarea.

## Aprobaciones
- Revisión de Opus: PASS en una ronda (2026-12-09).
- Usuario: riesgo medio, sin dependencias ni red. Prueba en vivo aprobada ("Sí, sin tráfico (Recomendado)"); la hace Opus.

## Informe del implementer
### Archivos
- `common/abstractprotocol.cpp`: D53 (`protocolFramePayloadVariableCount()` devuelve `count`, comentario corregido) y D39 (`:634`, `:636`, `:1164`, `%lld` con `qlonglong`).
- `server/packetlistcount.h`: `InterleavedStream`, `InterleavedVisit` y `forEachInterleavedPacket()`.
- `server/abstractport.cpp`: `updatePacketListInterleaved()` con `QList<InterleavedStream>`, el paso que cuenta y el que construye por el helper; sin `nb2`/`np2`.
- D39: `common/pdmlreader.cpp`, `common/nativefileformat.cpp`, `client/dumpview.cpp`, `client/packetmodel.cpp`, `client/devicegroupmodel.cpp`, `client/streammodel.cpp`.
- Tests: `tests/tst_packetlistcount.cpp` (5 tests nuevos) y `tests/tst_streamcount.cpp` (3 nuevos). `tests/CMakeLists.txt` sin cambios.

### Desviaciones del brief
- Ninguna de fondo. El helper usa `quint64` en todo el horario (hoy `ulong`, de 32 bits en Windows) y el acarreo de ns es por división y resto (mismo resultado que el `while`).

### Decisiones mínimas
- Marca T-Tag: `ttagDue[i]` se calcula en el primer paquete de la ráfaga (`index % burstSize == 0`, comparando `burstSec.burstNsec` con la marca siguiente) y se consume en el primer paquete *añadido*; si la ráfaga entera se omite, la marca sigue pendiente y la decide la ráfaga siguiente.
- `totalPkts == 0`: el bloque que crea el conjunto y construye va dentro de `if (totalPkts > 0)`, para poder saltar a `_out_of_memory` sin cruzar inicializaciones.
- Streams fijos: "vacío" es `pktLen == 0` (equivale a `len <= 0` con `ulong`); variables: `frameLen(int(index)) <= kFcsSize`.
- `common/nativefileformat.cpp`: los `Q_ASSERT` comparan `int(x.ByteSizeLong())` con la constante `int`; `qDebug("Writing ...")` con `%lld`.
- En `tests/tst_streamcount.cpp` los parámetros de `makeUdpStream()` son dos `enum class` (el linter marcaba ENM-9 con `bool`).
- En `common/abstractprotocol.cpp:1164` y `common/pdmlreader.cpp:272` se quitó el espacio final de la línea tocada.

### Rojo real
`cmake --build --preset msvc-release --target tst_packetlistcount tst_streamcount` (tests escritos, sin implementación):
```
tests/tst_packetlistcount.cpp(71): error C4430: falta el especificador de tipo; se presupone int. Nota: C++ no admite default-int
tests/tst_packetlistcount.cpp(71): error C2146: error de sintaxis: falta ';' delante del identificador 'perPacket'
tests/tst_packetlistcount.cpp(292): error C2923: 'QList': '`anonymous-namespace'::InterleavedStream' no es un argumento de tipo plantilla válido para el parámetro 'T'
tests/tst_packetlistcount.cpp(299): error C2653: 'InterleavedVisit': no es un nombre de clase o espacio de nombres
tests/tst_packetlistcount.cpp(295): error C3861: 'forEachInterleavedPacket': no se encontró el identificador
```
(`InterleavedStream`, `InterleavedVisit` y `forEachInterleavedPacket` no existían.)

`tst_streamcount.exe -o <archivo>,txt` (compilado con los tests nuevos, sin D53):
```
FAIL!  : TestStreamCount::payloadVariableCountOfUdp() Compared values are not the same
   Actual   (udp->protocolFramePayloadVariableCount()): 0
   Expected (7)                                       : 7
tests/tst_streamcount.cpp(371) : failure location
FAIL!  : TestStreamCount::payloadVariableCountFixed() Compared values are not the same
   Actual   (udp->protocolFramePayloadVariableCount()): 0
   Expected (1)                                       : 1
tests/tst_streamcount.cpp(393) : failure location
Totals: 27 passed, 2 failed, 0 skipped, 0 blacklisted, 7ms
```
(`streamCountUnchanged` pasó ya en rojo: el recuento del stream no cambia, como dice el brief.)

### Verde
Desde un shell de VS x64 con Qt en `PATH`:
- `cmake --build --preset msvc-release`: rc 0. Los únicos avisos son `common/nativefileformat.cpp(497)` y `(531)`: `warning C4068: pragma "GCC" desconocida`, ya existentes y en líneas no tocadas.
- `ctest --preset msvc-release`: `100% tests passed, 0 tests failed out of 35`.
- `tst_packetlistcount.exe`: `Totals: 34 passed, 0 failed, 0 skipped, 0 blacklisted, 11ms`.
- `tst_streamcount.exe` (tras el último cambio, el de los `enum class`): `Totals: 29 passed, 0 failed, 0 skipped, 0 blacklisted, 6ms`; el `ctest` final también dio 35/35.

### Búsquedas
- `git grep -n "ByteSize()" -- common client server rpc`: sin resultados.
- `git grep -n "len <= 0" -- server/abstractport.cpp`: `:390` (secuencial) y `:772` (visitante que construye).
- `protocolFramePayloadVariableCount()`: termina con `return count;` (`common/abstractprotocol.cpp:839`).
- `git diff --check`: limpio.
- `git status --short`: los 11 archivos del alcance modificados, más el brief sin seguir. Nada del About.

### Linter
`qt_review_lint.py` sobre los 11 archivos tocados: sin hallazgos en `server/abstractport.cpp`, `server/packetlistcount.h`, `tests/tst_packetlistcount.cpp` ni `tests/tst_streamcount.cpp`. Los hallazgos que quedan están en líneas no tocadas (`DEP-4`, `DEP-7`, `DEP-10`, `PAT-7`, `MDL-5` en `client/devicegroupmodel.cpp`, `client/dumpview.cpp`, `client/streammodel.cpp`, `common/abstractprotocol.cpp`, `common/pdmlreader.cpp`), salvo `DEP-10` en `common/abstractprotocol.cpp:1159`, que es un `.count()` previo cerca de la línea tocada.

### No ejecutado / riesgos
- No se construyó en Linux/WSL: D39 (que desaparezcan los avisos `-Wformat` y de `ByteSize()`) lo comprueba Opus allí.
- `updatePacketListInterleaved()` entero no tiene test unitario (necesita un `AbstractPort` con pcap): lo cubre la prueba en vivo de Opus. Los tests fijan el horario del helper, no la equivalencia byte a byte de la lista construida.
- Se asume que `frameLen(index) <= kFcsSize` equivale a `frameValue() <= 0` (como dice el brief); no hay test que lo compruebe para todos los modos de longitud.

## Revisión de Opus (2026-12-09)
**Veredicto: PASS** en una ronda.

### Diff
- **D53.** Solo cambian el valor de retorno y el comentario.
  - UDP, TCP y 802.3 suman ahora la variación de lo que va detrás.
  - `StreamBase::isFrameVariable()` no cambia: ya miraba cada protocolo del stream (`common/streambase.cpp:459-469`).
  - El recuento del stream tampoco cambia, porque ya hacía el lcm con el del payload.
  - El recuento se calculaba antes igual, aunque se devolvía `false`, así que no hay más trabajo que antes.
- **D54.** El helper recorre el mismo horario que el código anterior:
  - la misma comparación y el mismo orden de streams;
  - `pktCount++` antes de elegir `ipg1` o `ipg2`, y el mismo gap de ráfaga;
  - `do`/`while`, así que da al menos un paso;
  - cambian solo el tipo, `quint64` en vez de `ulong`, y el acarreo, por división.
- **Contar y construir deciden igual:**
  - `frameValue()` devuelve 0 exactamente cuando `frameLen(index) - kFcsSize <= 0` (`common/streambase.cpp:594-600`); si no, devuelve `min(pktLen, bufMaxSize)`, que es mayor que 0 (`:602-634`);
  - en los streams fijos, `pktLen` sale del mismo `frameValue()` del paquete 0 (`server/abstractport.cpp:656-658`).
- **T-Tag:**
  - se decide al empezar cada ráfaga (`index % burstSize == 0`) y se pone en el primer paquete añadido, como pide el brief;
  - `visit` solo se llama con `burstSize >= 1`, así que el módulo no divide entre cero;
  - si no se omite nada, el resultado es el de antes.
- **`lastPktTx*`** cuenta solo los paquetes añadidos: el retardo final se mide desde el último paquete real.
- **Con `totalPkts == 0`** no se crea el conjunto, y `_out_of_memory` deja `isSendQueueDirty_ = false` (`:807-808`). El `goto` sale del bloque hacia delante sin saltarse ninguna inicialización.
- **D39:** `%lld` con `qlonglong()` e `int(x.ByteSizeLong())`, como en OST-022b y OST-024.

### Comandos (salida real)
- **Windows**, tras `touch` de los 10 archivos tocados:
  - `cmake --build --preset msvc-release`: rc 0, `[92/93] Linking CXX executable ostinato.exe`. Solo avisa `nativefileformat.cpp(497)` y `(531)` (C4068), que ya existían;
  - `ctest --preset msvc-release`: `100% tests passed, 0 tests failed out of 35`;
  - `tst_packetlistcount.exe`: `Totals: 34 passed, 0 failed`; `tst_streamcount.exe`: `Totals: 29 passed, 0 failed`.
- **WSL** (`linux-release`, los mismos archivos tocados):
  - build rc 0, 60 unidades compiladas, `all warnings/errors: 0`. Ya no queda ningún aviso de D39;
  - `ctest`: 35/35; `tst_streamcount`: 29/29; `tst_packetlistcount`: 34/34.
- **Búsquedas:**
  - `git grep -n "ByteSize()" -- common client server rpc`: sin resultados;
  - `git grep -n "len <= 0" -- server/abstractport.cpp`: `:390` y `:772`;
  - `git diff --check`: limpio.
- **Linter:** 18 hallazgos, todos en líneas no tocadas (DEP-4, DEP-7, DEP-10, PAT-7, MDL-5).

### qt-cpp-review
No hay hallazgos de confianza ≥ 80 en las líneas tocadas:
- las lambdas capturan por referencia y se usan de forma síncrona;
- se usa `enum class`;
- no hay hilos nuevos;
- ningún camino por paquete usa los recuentos de protocolo.

Fuera de la tarea:
- D55, la comparación no lexicográfica del horario, se anota en el plan.
- `streamId.append(i)` va antes del `default: continue` del `switch` (`server/abstractport.cpp:558`, `:596-599`). Es de upstream e inalcanzable, porque el `.proto` solo tiene paquetes y ráfagas (`common/protocol.proto:67-68`).

## Prueba en vivo (2026-12-09)
**Condiciones:**
- Aprobada por el usuario ("Sí, sin tráfico (Recomendado)").
- Instalación en `out/live-test/ost033`, con `bin/drone.ini` `[PortList] Include=Adapter for loopback traffic capture` y `bin/ostinato.ini` `[RpcClient] CallTimeout=0`.
- `drone.exe -d -a 127.0.0.1`: escucha solo en `127.0.0.1:7878`, rechaza los 9 adaptadores que no son el loopback y usa solo `\Device\NPF_Loopback`.
- La GUI abrió con `-c` una sesión generada: el puerto de loopback en modo Interleaved, con tres streams Mac/Eth2/Payload a 10 paquetes/s:
  - 0, longitud fija 4;
  - 1, longitud fija 64;
  - 2, Increment de 4 a 68.
- Solo hubo Apply (build), sin Start y sin tráfico. La GUI se cerró con UIA (`WindowPattern.Close`), sin teclas.

| | Antes (build de OST-032) | Después (OST-033) |
|---|---|---|
| Conjunto | `Interleaved single PacketSet of size 300` | `Interleaved single PacketSet of size 198` |
| Paquetes construidos (`q(0)`/`q(1)`/`q(2)`) | 100 (0/100/0) | 198 (0/100/98) |
| Cierre del conjunto | ninguna línea `repeatSequenceStart_` | `repeatSequenceStart_=0, repeatSize_ = 198` |
| `PacketListAttrib` | 0 | 0 |

- **Antes**, el stream 2 se atascaba en su paquete 0, que estaba vacío, y no construía ninguno; el conjunto declaraba 300 paquetes y no se cerraba.
- **Después**, el stream 2 omite solo sus índices 0 y 65 (longitud 4, a 0,0 s y 6,5 s) y conserva la hora de los demás: 0,1, 0,2, 0,3… 6,4, 6,6.
- La GUI solo dio los avisos de upstream de antes ("current is either invalid or not a port", "invalid range in dataChanged()"), en el mismo número.
- **Resultado: PASS.**
