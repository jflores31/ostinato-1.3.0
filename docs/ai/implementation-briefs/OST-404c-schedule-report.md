# Brief de implementación — OST-404c: informe del horario de Interleaved (GEN-002)

- **Plan:** `docs/superpowers/plans/2026-12-18-ostinato-next-fase3-motores-generacion-cli.md`, tarea OST-404c
- **Riesgo (§34.7):** bajo — un informe sin conexión; de drone solo se mueve un cálculo, con los mismos resultados
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase3-a8861c`, rama `JeshuF/next-fase3-a8861c`, base `fdebbbb`

## Objetivo
`ostinato-cli schedule <escenario>` dice, sin conectarse a nada, qué tasa da el horario de cada puerto `interleaved` a cada stream, cuánto se desvía de la pedida y si el puerto da abasto.

## Comportamiento actual (evidencia)
- `server/abstractport.cpp:561-683`: `updatePacketListInterleaved()` calcula los huecos de cada stream (`InterleavedStream`), el paso `minGap` (el hueco menor) y la duración del tramo: el hueco mayor, al menos 1000 ns y al menos 100 pasos. Con todos los streams sin tasa, paso y duración 1.
- `server/packetlistcount.h:160-209`: `forEachInterleavedPacket()` recorre el tramo.
- **Drone construye un solo tramo y lo repite** (`loopNextPacketSet(total, 1, resto)` y `setPacketListLoopMode(true, 0, 0)`). Por eso la tasa real es paquetes del tramo / duración del tramo. Con 1000, 7 y 5 pps, el tramo dura 0,2 s y el stream de 7 pps sale a 10 (+42,9 %). Es de 1.3.0 (ver el `FIXME` de `:562`) y aquí **no se corrige**: el informe lo enseña.
- `common/scenario.cpp`: `averageFrameLen()` (anónima) y `scenarioStreams()`, que con velocidad 0 da `out_of_range` para `line_percent`.
- `cli/clicommands.cpp:1120-1140`: la tabla de comandos.

## Comportamiento deseado

### 1. `server/packetlistcount.h`: el cálculo sale de `AbstractPort`
```cpp
// The rate of a stream: packets per second, or bursts of burstSize packets
struct InterleavedRate { bool bursts = false; double rate = 0; quint64 burstSize = 1; };
// What the port builds for them and then repeats: a turn of durationNs
struct InterleavedPlan { QList<InterleavedStream> streams; quint64 minGap = 1; quint64 durationNs = 100; };
inline InterleavedPlan interleavedPlan(const QList<InterleavedRate> &rates);
```
- Las mismas cuentas de hoy, con los mismos resultados. Por paquetes, `burstSize` del `InterleavedStream` es 1.
- Dos conversiones que hoy son comportamiento indefinido quedan definidas: una tasa que no es finita y mayor que 0 cuenta como 0, y un hueco de más de 1e18 ns cuenta como 1e18.
- `updatePacketListInterleaved()` la usa. Un stream de unidad desconocida se sigue saltando con su `qWarning`. Los `qDebug` por stream se pueden quitar; los de `minGap` y `duration` se quedan.

### 2. `server/schedulereport.h` (nuevo, solo cabecera)
```cpp
struct StreamShare {
    double targetPps = 0;               // 0: at top speed
    double scheduledPps = 0;
    std::optional<double> deviationPct; // none at top speed
    quint64 packets = 0;                // in a turn
    quint64 maxGapNs = 0;               // between packets, or bursts
    bool starved = false;               // maxGapNs over twice its period
};
struct ScheduleReport {
    QList<StreamShare> streams;
    quint64 turnNs = 0;
    double fairness = 1;                // Jain
    double lineLoadPct = 0;             // 0 without wireNs
    quint64 orderHash = 0;              // FNV-1a 64
};
constexpr quint64 kMaxReportPackets = 10'000'000;
constexpr quint64 kMaxReportVisits = 1'000'000'000; // steps by streams
// wireNs: ns on the wire of a frame of each stream; empty if not known.
// Nothing if the turn is over those limits
std::optional<ScheduleReport> interleavedScheduleReport(
    const QList<InterleavedRate> &rates, const QList<double> &wireNs = {});
```
- **Carga de la línea:** suma de paquetes × `wireNs` de cada stream, entre la duración del tramo. Por encima del 100 %, el tramo se alarga en esa proporción: drone manda la lista en orden y no puede ir más deprisa que la línea. Tasas y huecos salen ya alargados. Es una estimación.
- **`maxGapNs`** cuenta también el hueco entre el último paquete de un tramo y el primero del siguiente.
- **Jain:** `(Σx)² / (n·Σx²)`, con x = tasa dada / pedida. Los streams a máxima velocidad no cuentan, salvo que lo sean todos: entonces x es la tasa dada.
- **`orderHash`:** FNV-1a de 64 bits sobre la posición de cada paquete en la lista de streams, como 4 bytes little-endian.
- **Límite:** se comprueban los pasos (`durationNs / minGap`) por el número de streams antes de recorrer nada (cada paso mira todos los streams, y una ráfaga de 0 paquetes no llama a la visita), y los paquetes durante el recorrido.

### 3. CLI: `ostinato-cli schedule <file.json> [--speed <Mbps>]`
- Lee el escenario con `readScenario()`. Sin conexión, sin token.
- `--speed`: número finito y mayor que 0; si no, error de uso. Sirve para `line_percent` y para la carga de la línea. `wireNs` = (longitud media + `Packet::kEthOverhead`) × 8000 / Mbps. `averageFrameLen()` pasa a ser pública en `common/scenario.h`.
- Solo los streams con `is_enabled`, en el orden del documento. Los puertos `sequential` no salen.
- Los problemas de `scenarioStreams()` salen como en `run`: `invalid_scenario`, 2, con `ports[i].` delante. Para `line_percent` sin `--speed`, la recomendación nombra `--speed`.
- Sin ningún puerto `interleaved`: 2, `no_interleaved_port`. Con un tramo por encima del límite: 2, `schedule_too_long`, con el puerto en el mensaje.
- Una desviación o un stream sin su parte no es un error: sale con 0.

```json
{"command":"schedule","ok":true,"ports":[{"agent":"127.0.0.1:7878","port":"1","turn_ns":200000000,
 "fairness":0.9697,"line_load_pct":null,"order_hash":"87b542f55cdb9ea7","starvation":false,
 "streams":[{"stream_id":1,"packets":200,"target_pps":1000,"scheduled_pps":1000,"deviation_pct":0,"max_gap_ns":1000000,"starved":false}]}]}
```
- `line_load_pct` es `null` sin `--speed`; `deviation_pct`, `null` a máxima velocidad. Números sin redondear. `order_hash`, 16 cifras hexadecimales.

### 4. Documentos
- `docs/next/SCENARIO_FORMAT.md`: una sección corta `schedule`, con el ejemplo de 1000, 7 y 5 pps, por qué el de 7 sale a 10 y qué supone una carga de más del 100 %. Decir que las tramas de 4 bytes o menos no se envían y el informe sí las cuenta.
- `README.md` y `kUsage`: el comando.

## Cambios respecto al plan
- **Sin `--seconds`:** drone repite un tramo, y un informe por segundos diría que el stream de 7 pps sale a 7.
- **`--speed` nuevo:** sin la velocidad no se sabe si el puerto está saturado, que es lo que pide `saturatedPortFlagsStarvation`.
- **Sin `--port`:** el informe da todos los puertos `interleaved`.
- `orderHash` va sobre las posiciones, no sobre los ids.
- El cálculo del horario sale de `AbstractPort`, para que el informe no lo copie.

## Alcance permitido
`server/packetlistcount.h`, `server/abstractport.cpp` (solo `updatePacketListInterleaved()`), `server/schedulereport.h`, `common/scenario.{h,cpp}` (solo `averageFrameLen`), `cli/clicommands.cpp`, `cli/CMakeLists.txt`, `tests/CMakeLists.txt`, `tests/tst_schedulereport.cpp`, `tests/tst_packetlistcount.cpp`, `tests/tst_cli.cpp`, `docs/next/SCENARIO_FORMAT.md`, `README.md`.

## Fuera de alcance
- Cambiar el horario de drone: ni la duración del tramo ni el redondeo del paso.
- Algoritmos nuevos (round-robin, deficit), GUI y comprobaciones con un drone.
- `git`: el implementer no hace commits.

## Interfaces y compatibilidad
- C++/Qt/API: solo cabeceras internas. Protobuf, sesiones y PCAP: sin cambios.
- Windows y Linux: las mismas cuentas en doble precisión.
- Compatibilidad hacia atrás: los comandos de la CLI no cambian; uno nuevo.

## Dependencias y licencia
Ninguna.

## Tests
Primero los tests, vistos en rojo. Valores calculados aparte por Opus (`out/ost404b/ref404c.py`).

**`tst_packetlistcount`, `interleavedPlanAsToday` (por datos):**

| Tasas | minGap | duración | huecos |
|---|---|---|---|
| 1000, 7, 5 pps | 1000000 | 200000000 | el de 7: ipg1 142857143, ipg2 142857142, np1 6 |
| 300 pps | 3333333 | 333333300 | ipg1 3333334, ipg2 3333333, np1 100 |
| 10 ráfagas/s de 5, y 100 pps | 10000000 | 1000000000 | ibg1 = ibg2 = 100000000, nb1 0, burstSize 5 |
| 0 y 0 | 1 | 100 | todo 0 |
| infinito, NaN y −1 | 1 | 100 | todo 0 |
| 1e-12 pps | 10^18 | 10^18 (10^20 no cabe) | ipg2 10^18 |

En la última fila, `minGap * 100` no cabe en 64 bits: entonces la duración no se alarga y se queda en el hueco mayor.

**`tst_schedulereport`:**
- `equalRatesAreFair`: 1000 y 1000 pps: 100 paquetes cada uno, Jain > 0,999, desviación < 1 %, hash `0ad129ac11b52b65`.
- `ratiosFollowRates`: 1000 y 100 pps: 100 y 10 paquetes, huecos 1000000 y 10000000, hash `ab30c354d4a44395`.
- `orderIsReproducible`: el mismo hash dos veces, y otro al cambiar el orden de los streams.
- `reportsTheRepeatedTurn`: 1000, 7 y 5 pps: 200, 2 y 1 paquetes; el de 7 a 10 pps, +42,8571 %, hueco 143000000; Jain 0,969697; hash `87b542f55cdb9ea7`.
- `burstsCountTheirPackets`: 10 ráfagas/s de 5 y 100 pps: 50 y 100 pps, huecos 100000000 y 10000000.
- `topSpeedHasNoDeviation`: 0 y 1000 pps: 1000 pps los dos, el primero sin desviación.
- `saturatedPortFlagsStarvation`: 1e6 y 1e5 pps con 6720 ns por trama: carga 739,2 %, 135281 y 13528,1 pps, −86,4719 %, los dos `starved`. Con 1e6 y 1e6 a 672 ns: 134,4 %, 744048 pps y ninguno `starved`.
- `longTurnsAreRefused`: 1e6 y 0,0001 pps, y una ráfaga de 0 paquetes a 1e6 ráfagas/s con 0,0001 pps: nada, y sin tardar.

**`tst_cli`:** `scheduleReport` (el ejemplo de 1000, 7 y 5 pps; un stream sin `is_enabled` y un puerto `sequential` que no salen; `line_percent` con y sin `--speed`) y `scheduleRefuses` (`no_interleaved_port`, `schedule_too_long`, `--speed` 0, negativo, texto y `inf`, y las opciones de conexión).

**Regresión:** los tests que ya existen de `tst_packetlistcount`, `tst_pcapbackend` y `tst_txbench` no cambian.

## Criterios de aceptación
- [x] Los tests nuevos se vieron fallar antes de implementar y pasan después (con las excepciones del informe)
- [x] `interleavedPlanAsToday` da los valores de la tabla
- [x] El comando no abre ninguna conexión
- [x] ctest entero en las cinco configuraciones, con 0 informes de ASan y UBSan
- [x] No se modificó ningún archivo fuera del alcance
- [x] Comandos de test exactos y resultados reales en el informe

## Informe
- **Rojo:** `powershell.exe -NoProfile -ExecutionPolicy Bypass -File out/ost404c/dev.ps1 tst_schedulereport tst_packetlistcount tst_cli` (compila en msvc-release y ejecuta), con los cuerpos vacíos: 8, 6 y 7 fallos.
- **Verde:** ctest 53/53 en msvc-release, msvc-debug, linux-release, linux-clang-release y linux-asan, con 0 informes de ASan y UBSan.
- **El horario de drone no cambia:** el cálculo de `fdebbbb`, copiado aparte, y `interleavedPlan()` dan lo mismo en 2 000 000 de combinaciones al azar de 1 a 5 streams, de 0 a 10^10 por segundo (`out/ost404c/equiv.cpp`).
- **Sin ver fallar:** las filas de `scheduleRefuses` con `--drone`, `--token-file`, `--tls` y sin archivo, que el parser ya rechazaba, y los dos primeros rechazos de `longTurnsAreRefused`.

### Desviaciones aceptadas
- `interleavedUsableRate()`, para que el plan y el informe traten igual una tasa que no es un número.
- `streamId.append(i)` va después del `switch` en `updatePacketListInterleaved()`: antes, un stream de unidad desconocida desalineaba las listas.
- `turn_ns` y `max_gap_ns` se escriben como `double`: un tramo puede pasar de 64 bits con signo.

### Límites conocidos
- Es un cálculo, no una medida: no se comparó con lo que envía un drone.
- Un stream deshabilitado con `line_percent` también pide `--speed`, como en `run`.

## Riesgos y rollback
- Un cambio sin querer en el horario de drone: lo cubren `interleavedPlanAsToday` y la revisión del diff.
- Rollback: `git revert` del commit; no cambia formatos ni ajustes.

## Aprobaciones
- Revisión de Opus: hecha (`qt-cpp-review` con su linter, en línea). Cambiado en la revisión: el límite era de pasos y no contaba los streams; un documento con el máximo de 100 000 habría tardado unos 20 minutos. Ahora es de pasos por streams, con su test visto en rojo.
- Aprobación del usuario: no hace falta (riesgo bajo, sin red ni dependencias)
