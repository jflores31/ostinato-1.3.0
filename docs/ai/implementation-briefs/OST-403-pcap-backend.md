# Brief de implementación — OST-403: backend PCAP e intentos, envíos y fallos de TX

- **Plan:** `docs/superpowers/plans/2026-12-18-ostinato-next-fase3-motores-generacion-cli.md`, tarea OST-403, con los cambios de `docs/next/ADR-0005-traffic-backend.md` y los de la tabla «Diferencias con el plan». Si difieren, manda este brief; después, el ADR.
- **Riesgo (§34.7):** alto: cambia el camino de arranque y parada del TX de drone y añade dos campos al protocolo
- **Worktree:** `.claude/worktrees/next-fase3-a8861c`, rama `JeshuF/next-fase3-a8861c`, base `f4846a2`

## Objetivo
drone arranca y para el TX de cada puerto a través de un `PcapBackend`, y un cliente puede saber cuántos paquetes se intentaron enviar y cuántos fallaron.

## Comportamiento actual (evidencia)
Leído en `f4846a2`; lo ejecutado se dice.

- **Arranque:** `MyService::startTransmit` (`server/myservice.cpp:473-532`) construye la lista si el puerto está sucio y arranca el puerto **también cuando el build ha fallado** (`:514-516`).
- **Un fallo de memoria se olvida.** `updatePacketList()` vacía la lista y pone `isSendQueueDirty_ = false` también al fallar (`server/abstractport.cpp:513`, `:812`, `packetListAppendFailed()`). El primer Start da el error; el segundo responde `kRpcSuccess` y no envía nada. Lo mismo pasa con un Apply (`build`) que falla y un Start después.
- **MAC sin resolver no es fatal:** hoy el puerto transmite y la respuesta es `kRpcError` con el aviso (`:1327-1333`).
- **Segundo Start con el puerto transmitiendo:** si otro cliente ha ensuciado el puerto (`modifyStream` mira `isTransmitOn()` fuera del lock, `:432`), `startTransmit` reconstruye la lista que el hilo de TX está leyendo.
- **Intentos y fallos** ya se cuentan en `PcapTxThread` (`txPktsAttempted_`, `txFailures_`), por ejecución, y solo salen en el log.
- **Las dos ramas de envío cuadran.** `pcap_sendqueue_transmit()` envía la cola entera antes de que se mire `stop_`, y `sendQueueResult()` da `fallos = paquetes - enviados`. Parar no infla los intentos.
- **Copia a los contadores del puerto:** `PcapTxStats::run()` copia `StatsTuple` a `PortStats` una vez por segundo, así que al acabar un TX el puerto va hasta 1 s por detrás.
- **`tx_pkts` no es lo mismo en cada plataforma.** En Windows sale de `StatsTuple`. En Linux y BSD es el contador de la interfaz (`server/linuxport.cpp:908`, `server/bsdport.cpp:487`), que incluye el tráfico de otros programas, y `PcapTxStats` escribe en un `PortStats` propio que nadie lee.
- **Cerrar drone con un TX en marcha:** `~PcapPort` borra el transmisor sin pararlo, y `~PcapTxThread` cierra el handle sin esperar al hilo. Un `QThread` destruido en marcha aborta el proceso: comprobado con un programa mínimo en Linux (`out/ost403/restart.cpp`, salida 134). Con drone no se ha reproducido.
- **Volver a arrancar justo al acabar:** `PcapTxThread::run()` pone `kFinished` antes de terminar. Si `start()` llega entonces, `QThread::start()` no hace nada y `while (state_ == kNotStarted)` no acaba nunca, con el lock del puerto cogido. Con el mismo programa: 0 cuelgues en 20 000 arranques sin forzar, y se cuelga en el segundo si el hilo tarda 5 ms en terminar. Con `wait()` antes de arrancar no se cuelga.
- **Sin iniciar:** `udelayFn_` y `stats_` (`server/pcaptxthread.h:101`, `:110`).
- **Tests:** `BenchPort` no simula ningún TX. Ningún test compila `pcaptxthread.cpp`.

## Comportamiento deseado
1. **Un `PcapBackend` por puerto**, que crea y destruye `PortManager`. `MyService` arranca, para y pide el manifiesto a través de él.
2. **Un build que falla por memoria no arranca el puerto**, el trabajo acaba en `Failed` con la causa, y **el siguiente Start vuelve a dar el error** en lugar de decir que ha ido bien.
3. **Lo demás responde como hoy:** los textos de error, byte por byte; el aviso de MAC sin resolver, que sigue transmitiendo; un segundo Start en un puerto que transmite, que da éxito y no hace nada (y ya no reconstruye la lista en uso).
4. **`PortStats` lleva `tx_attempts` y `tx_failures`**, de drone en todas las plataformas. Cuando el puerto deja de transmitir ya son los finales, sin el segundo de retraso.
5. **La GUI** muestra la fila **"Send Failures"** y **la CLI** añade `tx_attempts` y `tx_failures` al informe de `run`.
6. **Cerrar drone durante un TX lo para** antes de destruir el puerto, y arrancar justo después de acabar no se puede colgar.

## Diferencias con el plan

| Plan | Este brief | Por qué |
|---|---|---|
| `getStats` a través del backend | sigue leyendo el puerto, con los dos campos nuevos | `BackendStats` no tiene velocidades, descartes ni errores de RX |
| Invariante `txAttempts == txPkts + txFailures` del puerto | se cumple en `StatsTuple` siempre, y en el puerto en Windows y en `BenchPort` | en Linux y BSD `tx_pkts` cuenta también el tráfico de otros programas, y cambiarlo rompería a los clientes 1.3.0 |
| Fila "Tx Failures" tras "Bytes Sent" | "Send Failures", la primera del grupo de errores, encima de "Receive Drops" | las filas de arriba van en parejas Sent/Received; la tabla dice "Send Frame Rate" y "Receive Drops", no "Tx" |
| Cero si drone no la envía | `--` en la GUI y `null` en la CLI | un drone 1.3.0 no dice que haya cero fallos. `--` es lo que ya usan las tablas de dispositivos |
| Test `validateRejectsFrameAboveMax` | `validateReportsFrameAboveMax`; `prepare()` no rechaza nada nuevo | ADR-0005, decisión 6 |
| `capabilitiesFromPort` con velocidad y MTU; máximo 16384 | sin velocidad ni MTU; máximo 16388 | ADR-0005, decisión 3 |
| — | `server/pcaptxstats.*`, `server/pcapport.cpp` y `client/portstatswindow.cpp` | hacen falta para el punto 4 y la fila |

## Alcance permitido
- **Crear:** `server/pcapbackend.{h,cpp}`, `tests/tst_pcapbackend.cpp`.
- **Modificar en drone:** `server/trafficbackend.h`, `abstractport.{h,cpp}`, `pcaptxthread.{h,cpp}`, `pcaptransmitter.{h,cpp}`, `pcaptxstats.{h,cpp}`, `statstuple.h`, `pcapport.cpp` (la llamada al constructor del transmisor), `portmanager.{h,cpp}`, `myservice.{h,cpp}`, `CMakeLists.txt`.
- **Protocolo:** `common/protocol.proto`, `tests/compatfixtures.h`.
- **Clientes:** `client/portstatsmodel.{h,cpp}`, `client/portstatswindow.cpp`, `cli/clicommands.cpp`.
- **Tests:** `tests/CMakeLists.txt`, `benchport.h`, `fakedrone.h`, `tst_myservice.cpp`, `tst_cli.cpp`, `tst_proxyfilters.cpp`.
- **Documentos:** `docs/next/ARCHITECTURE.md` y dos aclaraciones en `docs/next/ADR-0005-traffic-backend.md` (abajo).

## Fuera de alcance
- **`validate()` en `prepare()`:** copiaría todos los streams en cada arranque.
- **Un lock para `PortStats`** (`\todo` en `server/abstractport.h`) y convertir `StatsTuple` en atómicos. Las lecturas a mitad de un TX siguen siendo aproximadas, como en 1.3.0; las finales no.
- **`modifyStream`, `build` y los demás RPC** que miran `isTransmitOn()` fuera del lock.
- **Cambiar el origen de `tx_pkts`** en ninguna plataforma.
- **La consulta de capacidades de `PortGroup`** y lo que ya hizo OST-402.

## Interfaces y compatibilidad

### `server/trafficbackend.h`
`struct BackendResult { bool ok = true; QString error, warning; };` — `warning`: se ha hecho, pero hay algo que decir (una MAC sin resolver).

### `server/pcapbackend.h`
```cpp
// What went wrong in AbstractPort::updatePacketList(), with no "Port N: " nor
// line end; empty without an error
QString packetListErrorText(int errorFlags, quint64 memoryLimit);

// The libpcap/Npcap engine of one port. It does not own the port, which must
// outlive it
class PcapBackend final : public TrafficBackend {
public:
    explicit PcapBackend(AbstractPort *port);
    ~PcapBackend() override;   // cleanup()
    // ... los métodos de TrafficBackend
};
```
- **`capabilities()`:** el código que hoy está en `MyService::getCapabilities`.
- **`validate()`:** `validateStreams()` con los streams del puerto. Nadie la llama al arrancar.
- **`prepare()`:** con el trabajo en `Running` devuelve `ok = false`. Si no, empieza un `JobLifecycle` nuevo, pasa a `Validating` y `Preparing`, y llama a `updatePacketList()` si el puerto está sucio. Con `MemoryLimitError` u `OutOfMemoryError`: `Failed`, con el texto como causa. Con los errores de MAC: `ok`, con `warning`.
- **`start()`:** solo desde `Preparing` y con el puerto limpio; si no, `ok = false`.
- **`stop()`:** desde `Running` pasa por `Stopping`, llama a `stopTransmit()` y acaba en `Completed`. Si el puerto ya había acabado, solo lo anota. Sin trabajo en marcha devuelve `ok` y no cambia nada.
- **`state()`:** `Completed` si el trabajo está en `Running` y `isTransmitOn()` es falso, sin escribir nada (ADR, decisión 8).
- **`snapshot()`:** los contadores de `AbstractPort::stats()`, con `source` y `timestampSource` = `"software"`.
- **`cleanup()`:** `stop()`. La lista de paquetes se queda: un Start sin cambios la reutiliza, como hoy.

### drone
- **`AbstractPort::PortStats`** gana `txAttempts` y `txFailures` al final. `stats()` les resta `epochStats_`: son contadores propios de 64 bits y no dan la vuelta.
- **`AbstractPort::updatePacketList()`** deja el puerto sucio cuando falla por memoria. El arreglo va ahí, y no en el backend, porque `build` llama a la misma función.
- **`StatsTuple`** gana `attempts` y `failures`, con `= 0` en los cuatro campos (sobra el `memset`). `PcapTxThread` los suma donde suma `txPktsAttempted_` y `txFailures_`, que se quedan: son el reloj de los T-Tag.
- **`PcapTxStats`**:
  - `void setPortStats(AbstractPort::PortStats *)`: recibe los intentos y los fallos, en todas las plataformas. `useExternalStats()` sigue decidiendo solo sobre `txPkts` y `txBytes`.
  - `void sample()`: copia los contadores con un mutex. La llaman el bucle de 1 s y el hilo de TX al acabar, antes de `kFinished`. `useExternalStats()` coge el mismo mutex: hoy borra el objeto en el que el hilo puede estar escribiendo.
- **`PcapTransmitter(const char *device, AbstractPort::PortStats *portStats)`**: pasa `portStats` antes de arrancar `txStats_`. Es en el constructor y no en `PcapPort::init()` porque `LinuxPort::init()` no la llama. `txThread_` se declara el último, para destruirse antes que `txStats_` y `stats_`.
- **`PcapTxThread`**: `stop_` y `state_` pasan de `volatile` a `std::atomic`; `udelayFn_` y `stats_` se inician en su declaración; `start()` llama a `wait()` antes de `state_ = kNotStarted`; el destructor para el TX si sigue y espera al hilo antes de cerrar el handle.
- **`PortManager`**: `TrafficBackend *backend(int id)`. Los backends se destruyen antes que los puertos.
- **`MyService`**:
  - `startTransmit`: con el lock de escritura, si `state()` es `Running` no hace nada; si no, `prepare()` y `start()`. El texto es `"Port %1: " + error o warning + "\n"`, y en los dos casos la respuesta es `kRpcError`, como hoy.
  - `stopTransmit` y `stopTransmitOnAllPorts`: `stop()`.
  - `getCapabilities`: `capabilities()` con el lock de lectura; cada puerto sigue respondiéndose una sola vez.
  - `frameValueErrorNotes()` usa `packetListErrorText()`.

### Protobuf
En `PortStats`, con números libres:
```proto
    // Counted by drone since the last clearStats: the packets passed to the send
    // call, and those of them that it did not send. tx_pkts is the counter of the
    // interface on Linux and BSD, so there it can differ from their difference
    optional uint64 tx_attempts = 27;
    optional uint64 tx_failures = 28;
```
Los dos nombres completos van a `compatFieldsAfterFixtures()`. Ningún fixture se regenera.

### GUI y CLI
- **`e_STAT_TX_FAILURES`** antes de `e_STAT_RX_DROPS`, con `"Send Failures"` en el mismo sitio de `PortStatName`. La línea que separa el grupo (`RowBorderDelegate`, `client/portstatswindow.cpp:77`) pasa a esa fila. Sin `has_tx_failures()` muestra `--`.
- **CLI:** `tx_attempts` y `tx_failures`, como diferencia con la lectura inicial, o `null` si drone no los envía. `settlePortStats()` espera también a que estos dos dejen de cambiar.

### Aclaraciones en ADR-0005
- **Decisión 7:** `BackendResult` lleva un `warning` para lo que se ha hecho con un aviso.
- **Decisión 9:** en Linux y BSD, `txPkts` es el contador de la interfaz; los intentos y los fallos son siempre del motor.

### Compatibilidad
- **Cliente 1.3.0:** ignora los campos nuevos. La única diferencia que ve es que repetir un Start que falla por memoria vuelve a fallar.
- **drone 1.3.0:** `--` y `null`.
- **Sesiones y archivos de streams:** no cambian.

## Dependencias y licencia
- Ninguna nueva. Archivos nuevos con la cabecera GPL del repo (como `client/themedlogo.h`).

## Tests
Escríbelos primero y mira cómo fallan (con interfaces vacías si no compilan). Guarda esa salida en `out/ost403/red.log`. En Windows usa `-o <archivo>,txt`.

**`BenchPort`** gana: `failSendsFrom(quint64 n)` (falla desde el paquete `n`, contando desde 0), `keepTransmitting(bool)` (el TX sigue hasta `stopTransmit()` o `finishTransmit()`), un límite de memoria que hace fallar `appendToPacketList()`, y contadores de llamadas a `startTransmit()` y `stopTransmit()`. Los contadores se suman en `startTransmit()`, no por paquete en el build, que es lo que mide `tst_txbench`. Lo que `isTransmitOn()` lee es atómico.

| Test | Comprueba |
|---|---|
| **`tst_pcapbackend`** (nuevo, `BenchPort`, todas las plataformas) | |
| `prepareStartStopReachesCompleted` | cada estado por el que pasa; un segundo trabajo empieza de cero |
| `stopIsIdempotentAndCountersFinal` | parar sin arrancar, y parar dos veces: `ok`, `Completed`, un solo `stopTransmit()`, y el invariante |
| `sendFailuresAreCounted` | `failSendsFrom(50)` con 100 paquetes: 100 intentos, 50 enviados, 50 fallos; `resetStats()` los pone a cero |
| `memoryLimitFailsPrepare` | `Failed` con la causa; `startTransmit()` no se llama; un segundo `prepare()` vuelve a fallar; con más límite, funciona |
| `unresolvedMacIsAWarning` | `ok`, con `warning`, y transmite |
| `startNeedsPrepare` | sin `prepare()`, y con el puerto ensuciado después |
| `finishedPortIsReportedAsCompleted` | con el objeto `const`: `state()` da `Completed` cuando el puerto acaba solo |
| `stateFromTwoReaders` | dos hilos con el lock de lectura piden `state()` y `snapshot()` mientras el puerto acaba: solo ven `Running` y luego `Completed` |
| `destroyWhileRunningStops` | un `stopTransmit()`, y el puerto sigue vivo |
| `capabilitiesFromPort` | motor `pcap`, versión, 5 y 16388 bytes |
| `validateReportsFrameAboveMax` | `out_of_range` con 16389, y `prepare()` no lo rechaza |
| `samplerCopiesCounters` | `PcapTxStats::sample()` lleva los cuatro contadores a su sitio, con y sin `useExternalStats()` |
| **`tst_pcapbackend`**, solo en Linux (`PcapTxThread` de verdad con `pcap_open_dead()`: cada envío falla, sin red ni permisos) | |
| `realThreadCountsFailures` | 100 paquetes: 100 intentos, 100 fallos, 0 enviados, ya en `PortStats` cuando `isRunning()` es falso |
| `realThreadIsStoppedWhenDestroyed` | una lista en bucle, destruida en marcha: antes del cambio aborta |
| `realThreadStoppedInItsLastGapStartsAgain` | añadido en la revisión: un Stop durante la espera del último paquete no corta el siguiente envío |
| **`tst_myservice`** | un Start que falla por memoria: `kRpcError` con el texto exacto de 1.3.0, y otra vez en el segundo Start; un segundo Start en marcha: éxito y un solo `startTransmit()`; el texto de MAC sin resolver; `getStats` con los dos campos |
| **`tst_cli`** | el informe de `run` con los dos contadores, con 3 fallos; `null` con un `FakeDrone` que no los envía |
| **`tst_proxyfilters`** | `PortStatName` tiene `e_STAT_MAX` nombres, y el de `e_STAT_TX_FAILURES` es "Send Failures" |
| **`tst_compatfixtures`** | sin cambios en ningún fixture |

- **No tienen test automático:** la rama `pcap_sendqueue_transmit()` de Windows dentro del hilo (sí su cálculo, `sendQueueResult()`), porque necesita un adaptador que acepte colas y el loopback de Npcap no lo es; la espera de `start()`, que no falla sin forzarla; y la fila de la GUI, que se mira en la prueba en vivo.
- **Que no haya carrera en `state()`** se sostiene en que es `const`, no hay `mutable` y lo que lee es atómico. Ninguna de las cinco configuraciones lleva ThreadSanitizer: el test de dos hilos no lo demuestra.

## Criterios de aceptación
- [x] Los tests nuevos se vieron fallar antes de implementar y pasan después
- [x] 50 de 50 tests en las cinco configuraciones, sin avisos nuevos del compilador ni informes de ASan o UBSan (`linux-asan`, en la repetición entera: `tst_userscript` falló una vez por el reloj de WSL)
- [x] `tst_txbench -median 7` dentro del margen de `docs/next/TX_BASELINE_REPORT.md`
- [x] Ningún fixture de `tests/compat/` cambia; solo su `README.md`, en la revisión
- [x] El implementador no modificó ningún archivo fuera del alcance. La revisión añadió `tests/tst_compatfixtures.cpp` (un bucle que sobraba) y ese `README.md`
- [x] Comandos de test exactos y resultados reales en el informe

### Comandos
Las dos tandas a la vez, en segundo plano, y ctest sin `-j`:
```
CMAKE_BUILD_PARALLEL_LEVEL=6 powershell.exe -NoProfile -ExecutionPolicy Bypass -File out/ost400/verify-win.ps1 > out/ost403/windows.log 2>&1
MSYS_NO_PATHCONV=1 wsl.exe -e env CMAKE_BUILD_PARALLEL_LEVEL=6 bash <worktree en /mnt/d>/out/ost400/verify-linux.sh > out/ost403/linux.log 2>&1
```
Lee los resultados en el log. Si `tst_userscript` es el único que falla en WSL, repite `linux-release` entero: el reloj de WSL de este PC da saltos (OST-402).

### Prueba en vivo (Opus, con permiso del usuario justo antes)
Solo en el loopback de Npcap, con un drone aparte en `127.0.0.1`:
- [x] 1000 paquetes con la GUI por UI Automation: "Send Failures" es 0 y "Sent Frames" sube lo mismo que `tx_attempts` en la CLI
- [x] La GUI pide `getCapabilities` al conectar (lo que quedó pendiente de OST-402)
- [x] drone cerrado con Ctrl+C durante un TX: termina sin abortar

**Hecha el 2026-12-23** («Sí, haz la prueba en vivo»), en Windows, con msvc-release instalado en `out/ost403-live` (este commit más la lista de plataformas vacía de los drones sin manifiesto). drone solo tenía el puerto del loopback, comprobado con `ostinato-cli ports` antes de cada envío.

| Qué | Resultado |
|---|---|
| CLI, 1000 tramas de 60 bytes cada 5 ms | `tx_attempts` 1000, `tx_failures` 0, `tx_pkts` 1000, `tx_bytes` 60000, 5,034 s |
| GUI, los mismos 1000 streams con Start por UIA | "Sent Frames" de 1000 a 2000, "Sent Bytes" de 60 000 a 120 000, "Send Failures" 0 antes y después |
| Conexión de la GUI | su log tiene la petición `getCapabilities` del puerto 0 y la respuesta con el manifiesto `pcap` |
| Ctrl+C durante un TX de 15 s, tres veces | el TX se corta a los 1,1-1,5 s; drone termina en 0,2-1,0 s, escribe `done.` y no sale ningún aviso de `QThread`. La CLI da `connection_lost` |

El código de salida de drone con Ctrl+C es -1 (4294967295), el `exit(-1)` de `cleanup()` que ya tenía 1.3.0: no es un fallo.

## Riesgos y rollback
- **El TX no arranca o no para.** Lo cubren los tests del backend y de `MyService`, y la prueba en vivo.
- **Cambia una respuesta que un cliente 1.3.0 espera.** Lo cubren los textos exactos en `tst_myservice` y los fixtures.
- **Repetir un Start que falla por memoria repite el build,** que puede tardar lo que tarde en llegar al límite.
- **El destructor espera al hilo:** si un envío se queda bloqueado en el driver, drone tarda en cerrarse en lugar de abortar.
- **Rollback:** revertir el commit. Ningún archivo de usuario cambia de formato.

## Aprobaciones
- Revisión de Opus: hecha, PASS (`docs/ai/REVIEW_CHECKLIST.md`, `qt-cpp-review` y `ecc:security-review`). Añadió `stop_ = false` en `PcapTxThread::start()`: un Stop durante la espera del último paquete, cuando el hilo ya no lo mira, cortaba el siguiente envío en un paquete. Venía de 1.3.0.
- Aprobación del usuario: sí, 2026-12-23 («Sí, apruébalo»), para implementarlo en local. No incluye la prueba en vivo, push, PR ni merge. La prueba en vivo la aprobó aparte, el mismo día («Sí, haz la prueba en vivo»).
