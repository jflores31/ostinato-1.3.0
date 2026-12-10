# Brief de implementación — OST-031: tasa con 0 paquetes por ráfaga, recuento de paquetes en 64 bits y marcas T-Tag en ráfagas

- **Plan:** "Ostinato Next Plan Maestro", "Mejoras pendientes", puntos D47, D49 y D50 (vistos al preparar OST-030).
- **Riesgo (§34.7):** medio. Toca el modelo de stream que comparten la GUI y drone, y la lista de paquetes de drone. No toca el `.proto`, el RPC ni la GUI.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `bd20b31`.

## Objetivo
1. **D47.** `StreamBase::setAveragePacketRate()` ya no deja una tasa de ráfagas infinita o NaN cuando el stream tiene 0 paquetes por ráfaga.
2. **D49.** `StreamBase::frameCount()` da el número exacto de paquetes, hasta (2^32 − 1)^2. Ningún recuento que acabe en un `int` sale negativo o truncado: se satura a 2 147 483 647.
3. **D50.** En ráfagas, drone pone una marca T-Tag cada 5 s de ráfagas, en el primer paquete de una ráfaga. La duración de la lista se calcula por ráfagas. El factor de repetición de las marcas no convierte a `uint` un valor fuera de rango.

## Decisiones del usuario (2026-12-07)
- El usuario eligió la tarea: "D47, D49 y D50".
- D49, payload Random con más de 2 147 483 647 paquetes: "Saturar (Recomendado)". `frameCount()` pasa a 64 bits, y el payload Random usa como mucho 2 147 483 647 paquetes distintos, como ya pasa por debajo de esa cifra.
- D50: "Inicio de ráfaga (Recomendado)". Una marca cada 5 s de ráfagas, como mínimo una ráfaga, en el primer paquete de una ráfaga, como en el modo Interleaved.
- Que drone construya en memoria un paquete por cada combinación de campos variables: "Anotarlo en el plan (Recomendado)". Queda como D51, fuera de esta tarea.
- Prueba en vivo de D50: "Sí, con teclas (Recomendado)". La hace Opus después de la revisión, no el implementer.

## Comportamiento actual (evidencia del scout, verificada por Opus en `bd20b31`)
### D47
- `common/streambase.cpp:439-454`, `setAveragePacketRate()`: en ráfagas hace `setBurstRate(packetsPerSec/double(burstSize()))` (`:444`) sin mirar el 0, y siempre devuelve `true`. Con `burstSize()` 0 guarda infinito o NaN en `bursts_per_sec`.
- Llamadores: `client/port.cpp:205` (`Port::setAveragePacketRate`) y `:284` (`Port::setAverageBitRate`). Los dos ignoran lo que devuelve. Si la media del puerto es 0, `client/port.cpp:200` y `:279` ponen la tasa pedida tal cual, y en ráfagas eso acaba en la división entre 0.
- Cómo llega un 0: `common/protocol.proto:86` (`packets_per_burst`, por defecto 10) admite un 0 explícito. La GUI lo rechaza desde OST-030 (`client/streamconfigdialog.cpp:1156-1159`), pero no lo valida nadie al abrir una sesión (`client/port.cpp:338`, `:395`), ni drone en `modifyStream` (`server/myservice.cpp:383-390`).

### D49
- `common/streambase.cpp:569-581`, `int frameCount()`: `count = numPackets()` (un `quint32` en un `int`) y `count = numBursts() * burstSize()` (producto `quint32` en 32 bits, después en un `int`). Con más de 2 147 483 647 paquetes sale negativo, y con más de 2^32 da la vuelta.
- `:498-524`, `frameSizeVariableCount()`: `count = qMin(range, frameCount())` (`:512`). Con `frameCount()` negativo queda 1, así que Increment, Decrement y Random usan una sola longitud en vez del rango.
- `:526-549`, `int frameVariableCount()`: calcula `lcm` en `quint64` (`:529`, `:544`) y lo devuelve truncado a `int` (`:548`). drone lo pasa a `ulong` (`server/abstractport.cpp:277`). Un lcm de más de 2^31 sale truncado o negativo, y en `ulong` negativo es enorme.
- `common/payload.cpp:236-246`, `PayloadProtocol::protocolFrameVariableCount()`: con patrón Random devuelve `mpStream->frameCount()` (`:241`). Por encima de 2^31 sale negativo, `frameVariableCount()` lo corrige a 1 (`common/streambase.cpp:540-542`) y el payload no cambia nunca.
- `common/streambase.cpp:779-808`, `preflightCheck()`: compara `frameVariableCount() > frameCount()` y pasa `frameCount()` a `QString::arg` con `%L1`.
- Otros llamadores: `server/abstractport.cpp:1031` (`int frameCount = stream->frameVariableCount();`, en `resolveDeviceNeighbors`) y `tests/tst_framelen.cpp:141`. Ningún llamador en `client/`.

### D50 (`server/abstractport.cpp`, `updatePacketListSequential()`, `:244-497`)
- En ráfagas, `loopDelay = ibg2` (`:308`): los ns entre ráfagas, con `ibg2 = floor(1e9/burstRate())` (`:301-303`). Por paquetes, `loopDelay = ipg2` (`:328`): los ns entre paquetes.
- Si `loopDelay` es 0 (velocidad máxima), `:423-429` lo vuelve a calcular como el tiempo de un paquete a la velocidad del enlace. Desde ahí es un tiempo por paquete, también en ráfagas.
- `:433-434`: `appendTtagMarkers(&ttagMarkers, totalPkts, pktCount, kTtagTimeInterval_*1e9/loopDelay)`. El intervalo se usa como paquetes, pero en ráfagas cuenta ráfagas. Con 10 paquetes por ráfaga y 1 ráfaga/s da 5 en vez de 50: 10 marcas en 5 s en vez de una.
- `:443`: `duration += pktCount*loopDelay`. En ráfagas sale `burstSize` veces mayor, y además se puede desbordar en `quint64` con (2^32 − 1)^2 paquetes.
- `:483-485` y, en Interleaved, `:857-859`: `qMax(uint(kTtagTimeInterval_*1e9/duration), 1U) * totalPkts`. Si la duración da 0 o es tan pequeña que el cociente pasa de 2^32 − 1 (por ejemplo tras desbordarse), la conversión de `double` a `uint` es comportamiento indefinido.
- En Interleaved (`:709-748`) las marcas ya van por tiempo, en el primer paquete de una ráfaga (`ttagMarkers.append(totalPkts)` en `:720`, y `ttagSchedSec[i] = schedSec.at(i) + kTtagTimeInterval_` en `:721`). Ahí no se cambia nada salvo el factor de repetición.
- Cómo se usan: una marca es un índice de paquete de la lista (`server/pcaptxthread.cpp:208-227`, `:531`). `ttagId_` es un `quint8` (`server/pcaptxthread.h:99`), así que con marcas de más dan la vuelta los 256 ids antes de tiempo.

## Comportamiento deseado
### D47: `common/streambase.cpp` y `.h`
- `bool StreamBase::setAveragePacketRate(double packetsPerSec)`: en ráfagas, si `burstSize()` es 0, no cambia nada y devuelve `false`. Un comentario de una línea dice por qué: con 0 paquetes por ráfaga no hay ninguna tasa de ráfagas que dé esa tasa de paquetes.
- Por paquetes y con `burstSize()` mayor que 0, todo sigue igual. `averagePacketRate()` no cambia: con 0 da 0.

### D49: `common/streambase.cpp` y `.h`, `common/payload.cpp`
- `quint64 StreamBase::frameCount() const`: `numPackets()`, o `quint64(numBursts()) * burstSize()` (en 64 bits, antes de multiplicar).
- `frameSizeVariableCount()`: el `qMin` en 64 bits. El resultado, que nunca pasa de 65535, sigue siendo `int`.
- `int frameVariableCount()`: devuelve el lcm saturado a `std::numeric_limits<int>::max()`, en vez de truncado. La corrección de los recuentos `<= 0` a 1 (`:540-542`) se queda.
- `PayloadProtocol::protocolFrameVariableCount()` con patrón Random: `frameCount()` saturado a `std::numeric_limits<int>::max()`.
- `preflightCheck()`: compara en 64 bits, sin avisos de signo, y los textos y el `.arg()` no cambian.
- Los recuentos de cada protocolo (`AbstractProtocol::_frameVariableCount` y los overrides de 13 archivos) no se tocan: van con D51.

### D50: `server/packetlistcount.h` (helpers nuevos, header-only, en el estilo de los que ya tiene)
```cpp
// Packets between two T-Tag markers of a stream in the sequential list: one
// marker every 'intervalNs' of transmission. 'loopDelayNs' (> 0) is the time
// between two groups of 'groupSize' packets: a burst, or 1 packet when the
// stream is sent per packet or at line rate. 0 counts as 1. With groups of
// more than one packet, the interval is whole groups, at least one, so the
// markers fall on the first packet of a burst.
inline double ttagMarkerInterval(double intervalNs, quint64 loopDelayNs,
                                 quint64 groupSize);

// Transmission time, in ns, of 'pktCount' packets sent as groups of
// 'groupSize' (0 counts as 1) every 'loopDelayNs': the groups, rounded up,
// times 'loopDelayNs'. A double, so it never overflows.
inline double streamDurationNs(quint64 pktCount, quint64 loopDelayNs,
                               quint64 groupSize);

// How many passes of the packet list make up 'intervalNs': the T-Tag markers
// repeat every that many passes. floor(intervalNs / durationNs), clamped to
// [1, 4294967295]; a duration of 0, negative or NaN gives 1.
inline uint ttagRepeatPasses(double intervalNs, double durationNs);
```
- Con grupos de un paquete, `ttagMarkerInterval()` devuelve `intervalNs / loopDelayNs` tal cual: `appendTtagMarkers()` ya lo trunca y lo acota, y por paquetes todo sigue igual.
- Con grupos de más de un paquete: `max(1, floor(intervalNs / loopDelayNs)) * groupSize`. Si el resultado pasa de 2^32 − 1, `appendTtagMarkers()` lo acota y la marca puede no caer al principio de una ráfaga. Es un caso límite (más de 2^32 paquetes entre marcas), y se dice en un comentario.

### D50: `server/abstractport.cpp`
- `updatePacketListSequential()`:
  - Una variable con los paquetes por cada `loopDelay`: `burstSize` en ráfagas y 1 por paquetes.
  - Pasa a 1 dentro del `if (loopDelay == 0)` de `:423-429`, porque ahí `loopDelay` pasa a ser por paquete.
  - `appendTtagMarkers()` recibe `ttagMarkerInterval(kTtagTimeInterval_*1e9, loopDelay, grupo)`, y `duration` (que pasa a `double`) suma `streamDurationNs(pktCount, loopDelay, grupo)`.
  - El factor de repetición de `:483-485` usa `ttagRepeatPasses(kTtagTimeInterval_*1e9, duration)`. Lo multiplica por `totalPkts` y lo guarda en `uint`, igual que ahora (los marcadores van módulo 2^32 desde OST-030).
- `updatePacketListInterleaved()`: solo `:857-859` pasa a `ttagRepeatPasses(kTtagTimeInterval_*1e9, durSec*1e9 + durNsec) * totalPkts`.
- El resto del cálculo no cambia: el reparto `n`, `x`, `y`, los tiempos y los `qDebug`.

## Alcance permitido
- `common/streambase.cpp`, `common/streambase.h`, `common/payload.cpp`.
- `server/packetlistcount.h`, `server/abstractport.cpp`.
- `tests/tst_packetlistcount.cpp`, `tests/tst_streamcount.cpp` (nuevo), `tests/CMakeLists.txt`.
- La sección "Informe del implementer" de este brief.

## Fuera de alcance (anotado en el plan)
- **D51:** drone construye en memoria un paquete por cada combinación de campos variables, o por cada paquete con payload Random, sin tope, y agota la memoria antes de avisar. Además, los recuentos de cada protocolo se calculan con `lcm` en 64 bits y se guardan en `int`.
- `server/abstractport.cpp:618` y `:640`: `nb2.append(_nb1)` y `np2.append(_np1)` copian el valor equivocado, pero nadie lee esas listas. Se anota en el plan; no se toca.
- La GUI (`client/`), el `.proto`, el RPC y la validación de `packets_per_burst` en drone o al abrir una sesión.
- El espaciado de las marcas por paquetes y en Interleaved, salvo el factor de repetición.

## Interfaces y compatibilidad
- **C++:**
  - `StreamBase::frameCount()` pasa de `int` a `quint64`. Solo lo llaman `common/streambase.cpp` y `common/payload.cpp`.
  - `setAveragePacketRate()` puede devolver `false`. Sus llamadores lo ignoran, igual que ahora.
- **Protobuf, sesiones y PCAP:** sin cambios.
- **Comportamiento:**
  - Por debajo de 2 147 483 647 paquetes, D49 no cambia nada.
  - Por paquetes, D50 no cambia las marcas. En ráfagas, hay una marca cada 5 s de ráfagas en vez de `burstSize` veces más.
- **Windows y Linux:** el mismo código. `ulong` es de 32 bits en Windows, y `frameVariableCount()` ya nunca es negativo.

## Dependencias y licencia
Ninguna dependencia nueva. `tests/tst_streamcount.cpp` lleva la cabecera GPL del repo (como `tests/tst_framelen.cpp`).

## Tests (TDD: primero en rojo)
### `tests/tst_streamcount.cpp` (nuevo)
`ost_add_test(tst_streamcount SOURCES linkstubs.cpp LIBS ostproto ostversion)`, como `tst_framelen` (`tests/CMakeLists.txt:194-198`), con un comentario de una línea encima. `initTestCase` crea el `ProtocolManager`, como `tests/tst_streamrandom.cpp:32-35`. Con `QTEST_GUILESS_MAIN`.
- `averageRateBursts`: en ráfagas, 10 paquetes por ráfaga, `setAveragePacketRate(100)` devuelve `true`, `burstRate() == 10` y `averagePacketRate() == 100`.
- `averageRateZeroBurstSize`: en ráfagas, 0 paquetes por ráfaga y `burstRate()` 7. `setAveragePacketRate(100)` devuelve `false`, `burstRate()` sigue en 7 y es finito, y `averagePacketRate() == 0`.
- `averageRatePackets`: por paquetes, `setAveragePacketRate(250)` devuelve `true` y `packetRate() == 250`.
- `frameCount_data` / `frameCount`:
  - por paquetes, 4 294 967 295 da 4294967295;
  - en ráfagas, 100 000 × 100 000 da 10000000000;
  - en ráfagas, 4 294 967 295 × 4 294 967 295 da 18446744065119617025;
  - en ráfagas, con 0 paquetes por ráfaga, da 0.
- `frameSizeVariableCountAboveIntMax`: Increment de 64 a 1518, con 3 000 000 000 paquetes, da 1455. Antes daba 1.
- `randomPayloadVariableCount_data` / `randomPayloadVariableCount`: un stream con un protocolo Payload en patrón Random da como `frameVariableCount()`:
  - 1000 con 1000 paquetes;
  - 2147483647 con 3 000 000 000. Antes daba 1.
- `frameVariableCountSaturates`: payload Random con 2 147 483 647 paquetes, más Increment de 64 a 65 (dos longitudes). El lcm es 4 294 967 294 y `frameVariableCount()` da 2147483647. Antes daba un negativo.

Cómo poner un payload Random en un stream: crear el protocolo con `OstProtocolManager->createProtocol(OstProto::Protocol::kPayloadFieldNumber, &stream)`, añadirlo a la lista del stream y fijar el patrón con un `OstProto::Protocol` (extensión `OstProto::payload`, `pattern_mode = e_dp_random`). Mira cómo lo hacen los tests y el código existentes antes de inventar otro camino. Si no hay forma de hacerlo sin tocar código fuera del alcance, para y dilo en el informe.

### `tests/tst_packetlistcount.cpp` (ampliado)
- `ttagIntervalPerPacket`: `ttagMarkerInterval(5e9, 1000000, 1) == 5000.0`.
- `ttagIntervalBursts_data` / `ttagIntervalBursts`, con `(intervalNs, loopDelayNs, groupSize) → esperado`:
  - (5e9, 1e9, 10) da 50;
  - (5e9, 3e9, 10) da 10, porque son 1,67 ráfagas y cuenta una;
  - (5e9, 7e9, 10) da 10, porque siempre al menos una ráfaga;
  - (5e9, 1e9, 0) da 5, porque 0 cuenta como 1.
- `ttagMarkersAtBurstStarts`: `appendTtagMarkers()` desde 0 sobre 200 paquetes con `ttagMarkerInterval(5e9, 1e9, 10)` da {0, 50, 100, 150}. Todas son múltiplos de 10.
- `streamDuration_data` / `streamDuration`:
  - (200, 1e9, 10) da 2e10;
  - (200, 1e6, 1) da 2e8;
  - (25, 1e9, 10) da 3e9, porque las ráfagas se redondean hacia arriba;
  - (200, 1e9, 0) da 2e11;
  - ((2^32 − 1)^2, 1e9, 1) da un valor finito mayor que 1e28, sin desbordar.
- `ttagRepeatPasses_data` / `ttagRepeatPasses`:
  - (5e9, 2e10) da 1;
  - (5e9, 1e9) da 5;
  - (5e9, 4e9) da 1;
  - (5e9, 0) da 1;
  - (5e9, NaN) da 1;
  - (5e9, 1e-3) da 4294967295.

### Rojo esperado
`tst_streamcount` no compila (o falla) porque `frameCount()` devuelve `int` y no hay guarda, y `tst_packetlistcount` no compila porque faltan los tres helpers. Anota el rojo real en el informe.

## Criterios de aceptación
- [ ] Los tests nuevos pasan, igual que los demás: `ctest --preset msvc-release` con 34/34.
- [ ] Build de Windows sin avisos nuevos en los archivos tocados. Opus repite el build en WSL (`linux-release`) en la revisión.
- [ ] `python <qt_review_lint.py> common/streambase.cpp common/streambase.h common/payload.cpp server/packetlistcount.h server/abstractport.cpp tests/tst_streamcount.cpp tests/tst_packetlistcount.cpp` sin hallazgos nuevos en las líneas tocadas.
- [ ] `git diff --check` limpio. Ningún archivo fuera del alcance. Nada del About.
- [ ] El informe trae los comandos exactos y su salida real.

## Riesgos y rollback
- **D50 cambia lo que envía drone en ráfagas con Signature:** menos paquetes con T-Tag. Es lo que pide el diseño (una marca cada 5 s), y la prueba en vivo lo compara con la distribución de OST-030.
- **D49:** con payload Random y más de 2^31 paquetes, drone intenta construir 2 147 483 647 paquetes distintos y se queda sin memoria. Es lo que eligió el usuario, y D51 lo tratará.
- **Rollback:** `git revert` del commit de la tarea.

## Aprobaciones
- Revisión de Opus: pendiente.
- Aprobación del usuario: riesgo medio, sin dependencias ni red. La prueba en vivo en el loopback está aprobada ("Sí, con teclas (Recomendado)") y la hace Opus.

## Informe del implementer
### Archivos
- `common/streambase.cpp`, `common/streambase.h`: `setAveragePacketRate()` devuelve `false` con 0 paquetes por ráfaga; `frameCount()` pasa a `quint64`; `frameSizeVariableCount()` con `qMin` en 64 bits; `frameVariableCount()` satura a `INT_MAX`; `preflightCheck()` compara en 64 bits.
- `common/payload.cpp`: `protocolFrameVariableCount()` con patrón Random satura `frameCount()` a `INT_MAX` (más `#include <limits>`).
- `server/packetlistcount.h`: helpers `ttagMarkerInterval()`, `streamDurationNs()`, `ttagRepeatPasses()` (más `#include <cmath>`).
- `server/abstractport.cpp`: `updatePacketListSequential()` (variable `loopGroupSize`, `duration` pasa a `double`, intervalo de marcas, duración y repetición con los helpers) y `updatePacketListInterleaved()` (solo el factor de repetición).
- `tests/tst_streamcount.cpp` (nuevo), `tests/tst_packetlistcount.cpp` (ampliado), `tests/CMakeLists.txt` (`ost_add_test(tst_streamcount ...)`).

### Desviaciones del brief
- Ninguna de comportamiento. El test nuevo necesita `#include "payload.pb.h"` (no estaba previsto en el brief, pero es solo del test).

### Decisiones mínimas
- El payload Random se pone en el stream con `protoDataCopyInto()` -> `MutableExtension(OstProto::payload)->set_pattern_mode(e_dp_random)` -> `protoDataCopyFrom()`, sobre el payload que ya trae un stream por defecto (sin tocar código fuera del alcance).
- En `tst_packetlistcount` el slot `ttagRepeatPasses` tapa el helper del mismo nombre: la prueba llama a `::ttagRepeatPasses()`.
- `ttagMarkerInterval()` con grupos de 1 devuelve `intervalNs / loopDelayNs` tal cual (con `loopDelayNs` 0 sería infinito, que `appendTtagMarkers()` ya acota; el contrato dice `> 0`).
- `preflightCheck()`: `quint64(frameVariableCount()) > frameCount()` con un comentario (el recuento nunca es menor que 1).

### Rojo real
Comando: `cmake --build --preset msvc-release --target tst_packetlistcount tst_streamcount`
- `tst_packetlistcount` no compila: `error C3861: 'ttagMarkerInterval': no se encontró el identificador`, `'streamDurationNs': no se encontró el identificador`, `"ttagRepeatPasses": no es un miembro de "`global namespace'"`.
- `tst_streamcount`, tras añadir el `#include "payload.pb.h"` y compilar, `.\out\build\msvc-release\tst_streamcount.exe -o 'out\tst_streamcount_red.txt,txt'`: `Totals: 6 passed, 7 failed`. Fallos:
  - `averageRateZeroBurstSize`: `'!stream.setAveragePacketRate(100)' returned FALSE`
  - `frameCount(packets 2^32-1)`: Actual 18446744073709551615, Expected 4294967295
  - `frameCount(bursts 10^10)`: Actual 1410065408, Expected 10000000000
  - `frameCount(bursts (2^32-1)^2)`: Actual 1, Expected 18446744065119617025
  - `frameSizeVariableCountAboveIntMax`: Actual 1, Expected 1455
  - `randomPayloadVariableCount(3 000 000 000 packets saturates)`: Actual 1, Expected 2147483647
  - `frameVariableCountSaturates`: Actual -2, Expected 2147483647

### Verde
Comando (PowerShell, Launch-VsDevShell + PATH Qt + `Set-Location` al worktree):
`cmake --preset msvc-release; cmake --build --preset msvc-release > out\build_green.txt 2>&1` -> `exit 0`; `Select-String -Pattern 'warning|error|FAILED' out\build_green.txt` -> sin resultados (ningún aviso, tampoco en los archivos tocados).
- `ctest --preset msvc-release`: `100% tests passed, 0 tests failed out of 34`.
- `tst_streamcount.exe -o 'out\tst_streamcount.txt,txt'`: `Totals: 13 passed, 0 failed, 0 skipped, 0 blacklisted, 6ms`.
- `tst_packetlistcount.exe -o 'out\tst_packetlistcount.txt,txt'`: `Totals: 28 passed, 0 failed, 0 skipped, 0 blacklisted, 12ms`.
- `git diff --check`: sin salida. `git status --short`: solo `common/payload.cpp`, `common/streambase.cpp`, `common/streambase.h`, `server/abstractport.cpp`, `server/packetlistcount.h`, `tests/CMakeLists.txt`, `tests/tst_packetlistcount.cpp`, `tests/tst_streamcount.cpp` (nuevo) y este brief.

### Linter
`python .../qt_review_lint.py common/streambase.cpp common/streambase.h common/payload.cpp server/packetlistcount.h server/abstractport.cpp tests/tst_streamcount.cpp tests/tst_packetlistcount.cpp` (salida 1):
- En líneas que toqué: `common/payload.cpp:243` DEP-7 (`qMin`), `:244` HDR-3 (`std::numeric_limits<int>::max()`), `common/streambase.cpp:514` DEP-7 (`qMin`), `:553` HDR-3 y `:552` DEP-7. Siguen el estilo del archivo (`streambase.cpp:38` ya usa `qMin` y `numeric_limits::max()` sin proteger; compila sin avisos en MSVC). No los cambié.
- Previos, en líneas que no toqué: `streambase.cpp:135, 160` (DEP-4), `:515, 526, 603, 619` (DEP-7), `:38` (HDR-3), `:843` (TRN-3), `streambase.h:51, 59, 64, 69` (ENM-2).
- Sin hallazgos en `server/packetlistcount.h`, `server/abstractport.cpp` ni en los tests.

### No ejecutado / riesgos
- No se hizo el build de Linux/WSL (lo repite Opus) ni la prueba en vivo de D50 con teclas (la hace Opus).
- `ttagMarkerInterval()` con más de 2^32 - 1 paquetes entre marcas: `appendTtagMarkers()` acota el paso y la marca puede no caer al inicio de una ráfaga (caso límite, comentado).
- Los helpers de D50 están probados por separado; `updatePacketListSequential()` no tiene prueba unitaria propia (depende de `AbstractPort`).
- Con payload Random y más de 2^31 paquetes, drone intenta construir 2 147 483 647 paquetes distintos (D51, decidido por el usuario).

### Corrección de la revisión
- Cambio: en `tests/tst_packetlistcount.cpp` se añade el slot `streamDurationNoOverflow()`: `streamDurationNs(18446744065119617025ULL, 1000000000, 1)` con `QVERIFY(std::isfinite(d))` y `QVERIFY(d > 1e28)` (no es un valor exacto, así que va aparte de `streamDuration_data`). No se tocó nada más.
- Comandos: `cmake --build --preset msvc-release --target tst_packetlistcount` (sin avisos ni errores); `.\out\build\msvc-release\tst_packetlistcount.exe -o 'out\tst_packetlistcount.txt,txt'`; `git diff --check`.
- Salida real: `PASS   : TestPacketListCount::streamDurationNoOverflow()` y `Totals: 29 passed, 0 failed, 0 skipped, 0 blacklisted, 11ms`; `git diff --check` sin salida (código 0).

## Revisión de Opus
**Veredicto: PASS en la segunda ronda.** La primera ronda dejó fuera la fila de desbordamiento de `streamDurationNs()` que pedía el brief (`(2^32 − 1)^2` paquetes). La corrección volvió al implementer, que añadió `streamDurationNoOverflow()`, y no cambió nada más.

### Lo que ejecutó Opus
- **Windows**, con `touch` de `common/streambase.cpp`, `common/payload.cpp`, `server/abstractport.cpp` y los dos tests:
  - `cmake --build --preset msvc-release`, con código 0, 31 pasos de build y ningún `warning` ni `error`;
  - `ctest --preset msvc-release`: 34/34;
  - `tst_streamcount`: 13 pasan, 0 fallan;
  - `tst_packetlistcount`: 28 pasan, y 29 tras la corrección.
- **WSL**, con el script `scratchpad/ost031/wsl-review.sh` y los mismos `touch`:
  - `cmake --build --preset linux-release` con `build=0` y 73 objetos (cambió `streambase.h`);
  - `ctest --preset linux-release`: 34/34;
  - `tst_streamcount` 13/13 y `tst_packetlistcount` 28/28.
  - Ningún aviso en los archivos tocados. Los que salen ya existían, en archivos que se recompilaron por la cabecera:
    - `-Wformat` en `common/abstractprotocol.cpp:630`, `:632` y `:1142`, y en `common/pdmlreader.cpp:271`;
    - `ByteSize()` obsoleto en `client/devicegroupmodel.cpp:239` y `client/streammodel.cpp:257`.
    - Se anotan en el plan.
- **Linter** sobre los 7 archivos del alcance:
  - DEP-7 (`qMin`) y HDR-3 (`std::numeric_limits<int>::max()`) en `common/payload.cpp:243-244` y `common/streambase.cpp:514`, `:552-553`. Siguen el estilo del archivo, que ya los tiene en `common/streambase.cpp:38` (OST-026), y compilan sin avisos en MSVC y GCC.
  - El resto ya existía: `foreach`, enums sin tipo y un ternario, en líneas que no se tocan.
- `git diff --check`: limpio. `git status`: solo los archivos del alcance, el test nuevo y este brief.

### Revisión del diff (`qt-cpp-review`)
- **D47:** la guarda va antes de dividir y no toca la tasa. `Port::setAveragePacketRate()` y `setAverageBitRate()` (`client/port.cpp:205`, `:284`) ignoran el `false` y vuelven a leer `averagePacketRate()`, que con 0 paquetes por ráfaga da 0. Correcto.
- **D49:**
  - `frameCount()` multiplica en 64 bits antes de convertir.
  - Sus tres llamadores compilados (`frameSizeVariableCount()`, el payload y `preflightCheck()`) comparan en 64 bits. `.arg(frameCount())` usa la sobrecarga `qulonglong`, con `%L1`.
  - El bloque `#if 0` de `preflightCheck()` no se compila.
  - `frameVariableCount()` ya no puede ser negativo, así que el `ulong` de `server/abstractport.cpp:277` recibe como mucho 2 147 483 647.
- **D50:**
  - `loopGroupSize` vale `burstSize` solo cuando `loopDelay` sale de `ibg2`, y vuelve a 1 cuando se recalcula a velocidad máxima. En la rama `default:` se queda sin valor, pero esa rama hace `continue` y nunca lo lee.
  - Las marcas empiezan en el primer paquete del stream (`totalPkts`) y avanzan en ráfagas enteras.
  - `ttagRepeatPasses()` da lo mismo que el antiguo `qMax(uint(...), 1U)` en el rango normal (truncar un positivo es `floor`), sin la conversión indefinida.
  - `ttagRepeatInterval` sigue siendo `uint` (módulo 2^32), como desde OST-030.
- **Hallazgos confirmados:** ninguno.
- **Para verificar a mano (confianza 70):** un stream con payload Random de entre 2^31 y 2^32 − 1 paquetes, que antes se enviaba con un payload fijo, ahora hace que drone intente construir 2 147 483 647 paquetes y se quede sin memoria. Es lo que eligió el usuario ("Saturar"); el tope es D51.

### `qt-ui-design`
No aplica: la tarea no toca la interfaz.

## Prueba en vivo
**PASS (V1 a V4)**, el 2026-12-07, en el adaptador de loopback de Npcap. El usuario la aprobó con "Sí, con teclas (Recomendado)". Al final no hizo falta ninguna tecla: todo se hizo con patrones de UI Automation (Select, Invoke y Expand) y con una sesión generada.

### Preparación
- **Distribuciones, fuera de git:**
  - `out/live-test/ost030`: el build de OST-030, sin esta corrección;
  - `out/live-test/ost031`: `cmake --install` de este build, con código 0.
  - Las dos llevan `bin/drone.ini` con `[PortList]` e `Include=Adapter for loopback traffic capture`, y `bin/ostinato.ini` en modo portable, así que no se toca el registro.
- **Arranque:**
  - drone, a mano, con `drone.exe -d -a 127.0.0.1`. Escuchaba solo en `127.0.0.1:7878` (`Get-NetTCPConnection`), solo aceptó `\Device\NPF_Loopback` y rechazó las otras 9 interfaces ("rejected by filter").
  - La GUI, con `ostinato.exe -c -d <sesión>`.
- **Sesión:** `scratchpad/ost031/ost031.ossn`, generada desde un texto protobuf con el `make_session.py` de OST-012b. Lleva el puerto 0 con estadísticas por stream y un stream Mac/Eth II/IPv4/UDP/Payload/Signature de 100 bytes, con las dos MAC fijas en ceros. Se envía en ráfagas: 20 ráfagas de 10 paquetes, a 1 ráfaga/s, y después Stop. La GUI la abre y la aplica, y drone construye la lista en el `build`.

### Resultados
- **V1, build de OST-030, sin transmitir:** el `build` registra `TtagRepeatInterval: 200`, `FirstTtagPkt: 0` y `TtagMarkers: QList(5, 5, …, 5)`, con 40 entradas (`drone-ost031-old.log:925-927`). Son 40 marcas, una cada 5 paquetes. Es el fallo de D50.
- **V2, build de OST-031, sin transmitir:** `TtagRepeatInterval: 200`, `FirstTtagPkt: 0` y `TtagMarkers: QList(50, 50, 50, 50)` (`drone-ost031.log:925-927`). Son 4 marcas, en los paquetes 0, 50, 100 y 150: el primer paquete de las ráfagas 0, 5, 10 y 15, una cada 5 s. Ningún `kRpcError`.
- **V3, transmisión de OST-031:** con la columna "Port 0-0" seleccionada (Select de una celda por UIA), se pulsó Start por UIA.
  - drone registra `startTransmit`, `sendQ[0]: pkts = 10` y `First Ttag:  0 Ttag Markers: QList(50, 50, 50, 50)`, sin `send failed`, `partly sent` ni `could not be sent`.
  - A los 28 s, Port Statistics marca Sent Frames 200, Sent Bytes 19,200 (200 × 96) y Send Frame Rate 0.
- **V4, estadísticas por stream y cierre:**
  - Fetch Stream Stats da Tx 200, una duración de 20.0002 s, 10.000 paquetes/s de media y 9.600 Kbps.
  - Rx 0 y "Pkt Loss" 200 son lo esperado con un solo puerto en el loopback, como en OST-012b, y no cuentan.
  - La GUI se cerró con File → Exit por UIA y drone con `Stop-Process`. No quedó ningún `ostinato.exe` ni `drone.exe`, ni nada escuchando en el 7878.
  - El log de la GUI (`gui-ost031.log`, 1012 líneas) no tiene ninguna línea de error. El de drone (`drone-ost031.log`, 1165 líneas) no tiene ningún `kRpcError`.

### Lo que no se probó en vivo
- **D47 y D49:** necesitan un stream con 0 paquetes por ráfaga, o con más de 2^31 paquetes y payload Random. Solo los cubren los tests de `tst_streamcount`.
- **El factor de repetición de Interleaved:** solo lo cubren los tests de `ttagRepeatPasses()`.
- **La latencia por stream:** necesita dos puertos (laboratorio).
