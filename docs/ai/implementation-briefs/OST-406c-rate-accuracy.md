# Brief de implementación — OST-406c: tasa pedida y conseguida, y puertos que solo reciben

- **Plan:** `docs/superpowers/plans/2026-12-18-ostinato-next-fase3-motores-generacion-cli.md`, tarea OST-406b, parte de tasa (ANA-004, GEN-008; F-08), separada el 2026-12-23
- **Riesgo (§34.7):** alto — cambia el reloj con el que drone espera entre paquetes en Linux, añade campos al protocolo y amplía el formato de escenario
- **Worktree:** `.claude/worktrees/next-fase3-a8861c`, rama `JeshuF/next-fase3-a8861c`, base `2e6ee27`

## Objetivo
`ostinato-cli run` dice qué tasa se pidió, cuál se consiguió y cuánto varió segundo a segundo. Un escenario puede incluir el puerto que recibe, con sus estadísticas de stream.

## Comportamiento actual
- `server/timestamp.h:50-54` y `server/pcaptxthread.cpp:836-866`: en Linux, la duración del envío y la espera entre paquetes usan `gettimeofday()`. Si el reloj del sistema salta (NTP, WSL), el envío se alarga o se acorta.
- `server/timestamp.h:30-48`: la rama `USE_NSEC_TIMESTAMP` nunca se compila.
- `server/pcaptxstats.cpp:105-125`: drone copia los contadores de envío cada segundo, pero nadie mide la tasa a lo largo del envío.
- `cli/clicommands.cpp:629`: `tx_seconds` es la duración exacta de drone solo si el puerto tiene estadísticas de stream; si no, el reloj de la CLI, que pregunta cada 100 ms.
- `common/scenario.cpp:85`: un puerto sin streams se rechaza, y la CLI no puede activar **Stream Statistics**. Un escenario no puede medir nada en el puerto que recibe.

## Comportamiento deseado

### 1. Reloj monótono en Linux
- `TimeStamp` pasa a `struct timespec` y `getTimeStamp()` a `clock_gettime(CLOCK_MONOTONIC)`. `udiffTimeStamp()` sigue en µs, y 0 si el final es anterior.
- `udelay()` espera con `getTimeStamp()`. Se borran la rama `USE_NSEC_TIMESTAMP` y lo que solo usaba ella.
- La latencia no cambia: usa la hora de los paquetes que da pcap.

### 2. drone mide (`server/txpacket.h`, `server/pcaptxthread.{h,cpp}`)
- La tasa la mide el propio hilo de envío, en ventanas de **1 s o algo más**: cada una empieza y acaba justo antes de enviar un paquete (o un lote, en Windows), con la hora que el hilo ya lee ahí.
```cpp
struct TxWindowStats { quint32 count = 0; double minPps = 0, maxPps = 0; };
class TxWindows {
public:
    void clear();
    // Just before a send: usec since the transmit began, and the packets sent
    // before it. The first call opens the first window
    void mark(qint64 usec, quint64 sent);
    TxWindowStats stats() const; // from any thread
};
```
- `mark()` cierra la ventana si han pasado 1 000 000 µs o más: tasa = paquetes enviados (`txPktsAttempted_` − `txFailures_`) entre el tiempo real. El mutex se toma solo al cerrar una ventana y al leer.
- Se llama con el `ovrStart` de cada paquete en `sendQueueTransmit()`, tras la espera, y con el de `pcap_sendqueue_transmit()`. Un Start la vacía antes de que `isRunning()` pase a cierto. La ventana sin cerrar no cuenta: un envío de menos de 1 s no tiene ninguna.
- **Por qué no la copia de contadores de cada segundo** (`PcapTxStats`): en Windows un lote dura hasta 1 s y se cuenta entero al acabar. Un envío regular de 1000 pps en lotes de 950 paquetes saldría entre 950 y 1900 pps; así sale 1000. Comprobado con un modelo en Python.
- `AbstractPort` tiene `virtual TxWindowStats txWindows()`, que por defecto da una vacía; `PcapPort` la pide a su `PcapTransmitter`.
- Campos nuevos de `PortStats`: `tx_duration = 29` (double, segundos), `tx_windows = 30` (uint32), `tx_window_pps_min = 31` y `tx_window_pps_max = 32` (double). Los tres últimos solo van con alguna ventana. `tx_duration` es `lastTransmitDuration()`, y solo va si el puerto no está enviando y es mayor que 0. Son del último envío: `clearStats` no los borra.

### 3. Capas de tasa (`common/ratelayers.h`)
```cpp
// 'bytes' as drone counts them: without the FCS
struct RateLayers { quint64 l1, l2; std::optional<quint64> l3; };
RateLayers rateLayers(quint64 pkts, quint64 bytes, std::optional<quint32> l2HeaderBytes);
```
L2 = `bytes + 4·pkts`; L1 = `L2 + 20·pkts`; L3 = `bytes − cabecera·pkts`. Hay L3 si todos los streams activos empiezan por Ethernet II, con las mismas etiquetas VLAN. Si no, `null`.

### 4. CLI: `rate` en el resultado de cada puerto que envía
```json
{"target_pps": 1000, "achieved_pps": 999.8, "deviation_percent": -0.02,
 "achieved_bps": {"l1": 0, "l2": 0, "l3": 0},
 "windows": {"count": 9, "min_pps": 998.1, "max_pps": 1001.5}}
```
- **Tasa pedida:** en modo secuencial, el total de paquetes entre la suma de lo que debería durar cada stream; en modo intercalado, la suma de las tasas. `null` si algún stream va a la máxima velocidad.
- En modo secuencial se siguen `next` y la vuelta al primero. Con vuelta, la tasa es la de una vuelta.
- **Tasa conseguida:** paquetes enviados entre `tx_duration`. Con un drone 1.3.0, que no da la duración, `rate` es `null`, y `tx_seconds` sigue como hoy.
- `deviation_percent` es `null` con menos de 100 paquetes enviados: un solo hueco de más o de menos ya sería más del 1 %.
- `tx_seconds` pasa a ser la duración de drone siempre que venga.
- El modo intercalado de hoy se desvía de lo pedido (hasta un +43 % visto en OST-404c). Esta tarea lo enseña; no lo corrige.

### 5. Escenario: puertos que reciben
- Clave opcional de un puerto, `"stream_stats": true`: la CLI activa **Stream Statistics** en ese puerto antes de enviar, con `modifyPort`. Queda activada al terminar, como el modo de transmisión.
- Con ella, `streams` puede faltar o estar vacío: el puerto solo recibe. La CLI no toca sus streams, no lo arranca ni lo para, y borra sus estadísticas de stream justo antes del primer Start. Da error si ningún puerto del escenario envía.
- **Un puerto que recibe tampoco puede estar transmitiendo:** el escenario se rechaza con `port_busy`, como con los que envían, antes de cambiar nada. Borrar sus estadísticas borraría también lo enviado por cada stream de quien lo esté usando (`AbstractPort::resetStreamStatsAll()`). Tener streams, en cambio, no lo impide.
- Lo que no se puede saber es si otra persona está usando el puerto solo para recibir: `SCENARIO_FORMAT.md` dirá que sus estadísticas de stream se borran.
- Su resultado tiene `role` (`"receive"`; `"transmit"` en los demás), `rx_pkts`, `rx_bytes` y `stream_stats`, leídos cuando los contadores de sus streams ya no cambian, con un máximo de 10 lecturas. No se miran los del puerto, que cambian con cualquier tráfico ajeno.
- **La configuración del puerto se cambia solo con todo el escenario comprobado,** igual que hoy con el modo de transmisión.

### 6. Documentos
`SCENARIO_FORMAT.md` (claves, `rate`, `role`), `ARCHITECTURE.md` (definiciones y límites), `README.md` (una línea) y `FINDINGS-1.3.0.md` (F-08 a `fixed`, con el recuento).

## Alcance permitido
`server/timestamp.h`, `server/pcaptxthread.{h,cpp}`, `server/txpacket.h`, `server/pcaptransmitter.{h,cpp}`, `server/pcapport.{h,cpp}`, `server/abstractport.{h,cpp}`, `server/myservice.cpp`, `common/protocol.proto`, `common/ratelayers.h`, `common/scenario.{h,cpp}`, `cli/clicommands.cpp`, `tests/tst_timestamp.cpp`, `tests/tst_txpacket.cpp`, `tests/tst_txbench.cpp`, `tests/tst_pcapbackend.cpp`, `tests/tst_myservice.cpp`, `tests/tst_scenario.cpp`, `tests/tst_cli.cpp`, `tests/fakedrone.h`, `tests/benchport.h`, `tests/compatfixtures.h`, `tests/CMakeLists.txt` y los documentos.

## Fuera de alcance
- Corregir las tasas del modo intercalado: es otra tarea, pendiente de que el usuario decida.
- Mostrar estos datos en la GUI.
- Sellos de tiempo del hardware.

## Interfaces y compatibilidad
- **Protobuf:** cuatro campos opcionales. Un cliente 1.3.0 los ignora, y con un drone 1.3.0 `rate` es `null`.
- **Escenarios:** los de hoy siguen valiendo igual. Uno con `stream_stats` no lo acepta una CLI anterior, que rechaza las claves que no conoce.
- **Sesiones, PCAP y Windows:** sin cambios en el envío.

## Dependencias y licencia
Ninguna nueva.

## Tests (primero en rojo)
| Test | Qué comprueba |
|---|---|
| `tst_timestamp`: `linuxClockIsMonotonic` | el reloj no es el del sistema; en Windows, `QSKIP`, que no cuenta |
| `tst_pcapbackend`: `udelayWaits` (Linux, donde cambia) | espera al menos lo pedido |
| `tst_scenario`: `rateLayers_data` | 64 bytes y 14 de cabecera, con y sin VLAN, y cabeceras distintas: L3 `null` |
| `tst_scenario`: `targetRate_data` | secuencial con dos tasas, con vuelta, con parada, ráfagas, intercalado y máxima velocidad |
| `tst_scenario`: `receiveOnlyPort` | `streams` vacío solo vale con `stream_stats`, y no si ningún puerto envía |
| `tst_txpacket`: `txWindows_data` | con un reloj de test: paquete a paquete y en lotes de 950 a 1000 pps, 1,5 pps y 0,4 pps dan esa tasa exacta; una parada de 3 s baja la mínima; una ventana sin cerrar no cuenta; `clear()` |
| `tst_pcapbackend`: `windowsOfTheLastRun` (Linux) | el hilo real la mide, y un envío nuevo empieza de cero |
| `tst_myservice` | qué campos van, también mientras envía |
| `tst_cli`: `rateIsReported` | cuentas contra números conocidos, `deviation_percent` `null` con 99 paquetes y no con 100, y `rate` `null` con un drone 1.3.0 |
| `tst_cli`: `receiveOnlyPortIsRead` | orden de llamadas: configura, borra, arranca solo el que envía, lee los dos; el que recibe tiene streams y los conserva |
| `tst_cli`: `receivePortStopsReading` | con contadores que no paran de cambiar, la CLI termina |
| `tst_cli`: `receivePortUntouchedOnError` | un escenario rechazado no cambia ningún puerto; entre los casos, el puerto que recibe está transmitiendo (`port_busy`) |

## Criterios de aceptación
- [x] Los tests anteriores, en rojo antes y en verde después (con las excepciones del informe)
- [x] Ningún uso de `gettimeofday` ni de `USE_NSEC_TIMESTAMP` en `server/`
- [x] El coste por paquete no sube de forma apreciable: `mark()` en `tst_txbench`, y los dos relojes de Linux comparados
- [x] ctest entero en las cinco configuraciones, con ASan y UBSan sin avisos
- [x] No se modificó ningún archivo fuera del alcance
- [x] Comandos de test exactos y resultados reales en el informe

## Informe
- **Rojo:** `powershell.exe -NoProfile -ExecutionPolicy Bypass -File out/ost406c/dev.ps1 <tests>` en msvc-release y `out/ost406c/dev.sh <tests>` en linux-release: 7 fallos en `tst_txpacket`, 1 en `tst_myservice`, 1 en `tst_timestamp` y 1 en `tst_pcapbackend` (los dos últimos en Linux), 27 en `tst_scenario` y 8 en `tst_cli`. El del arreglo de la revisión, 1 en `tst_cli`.
- **Verde:** ctest 57/57 en msvc-release, msvc-debug, linux-release, linux-clang-release y linux-asan, con 0 informes de ASan y UBSan.
- **Sin ver fallar:** `udelayWaits`, que fija el comportamiento de antes; cinco filas que ya valían con los cuerpos vacíos (cuatro de `targetRate` sin tasa y `empty without stream_stats`); y el paso de `linuxDurations` a `timespec`, que habría sido un fallo de compilación.
- **Coste por paquete:** `mark()`, 4,0 ns en Windows y 4,7 ns en Linux. `gettimeofday()`, 17,5 ns; `clock_gettime(CLOCK_MONOTONIC)`, 17,8 ns (WSL).
- **Sin test automático:** las dos llamadas a `mark()` en Windows, donde ningún test ejecuta el hilo de envío. La de `sendQueueTransmit()` sí se ejecuta en Linux; la de `pcap_sendqueue_transmit()`, en ninguna plataforma.

### Desviaciones aceptadas
- `udelayWaits` solo corre en Linux: en Windows `udelay()` no cambia, y el test necesitaría Npcap.
- `common/CMakeLists.txt`, una línea con la cabecera nueva, no estaba en el alcance del brief.
- El inicio del envío es un miembro (`startTime_`), para que la marca mida desde él.
- **Añadido en la revisión:** drone responde lo mismo cuando no puede encender las estadísticas de stream (`MyService::modifyPort` no mira el resultado). La CLI relee la configuración del puerto y acaba con `no_stream_stats` (código 4), en vez de dar una lista vacía. Test `streamStatsThatDoNotStart`.
- La espera de las estadísticas de stream va puerto a puerto: con tráfico ajeno continuo, hasta 11 s por puerto.

## Riesgos y rollback
- **La espera entre paquetes en Linux usa otro reloj.** La precisión es la misma o mejor, pero es el camino de cada paquete con pausa. No se puede comprobar aquí con una tarjeta física.
- **Ráfagas más largas que 1 s, o streams a tasas distintas:** la mínima y la máxima se separan aunque drone cumpla. `ARCHITECTURE.md` lo dirá.
- **En Linux, `tx_bytes` es de la interfaz,** así que las tasas en bits incluyen el tráfico ajeno que salga por ella. `ARCHITECTURE.md` lo dirá.
- **Rollback:** `git revert` del commit. Los campos quedan reservados.

## Prueba en vivo
Una tasa conocida en el loopback de Npcap, comparada con la hora de una captura. Pide su propio permiso.

## Aprobaciones
- Revisión de Opus: hecha (`qt-cpp-review` con su linter, y `ecc:security-review`, en línea); un defecto, corregido: el fallo silencioso de `stream_stats`
- Aprobación del usuario: sí, 2026-12-23 («Sí, apruébala»), para implementarla, probarla y hacer el commit en local. No incluye push, dependencias nuevas, pruebas en vivo, PR ni merge.
- Cambio posterior de Opus, sin cambiar los campos ni los resultados: las ventanas las mide el hilo de envío (sección 2).
