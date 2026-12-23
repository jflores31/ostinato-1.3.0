# Brief de implementación — OST-406b: percentiles de latencia, IPDV y medición por ejecución (ANA-006, ANA-007; F-11, F-12)

- **Plan:** `docs/superpowers/plans/2026-12-18-ostinato-next-fase3-motores-generacion-cli.md`, tarea OST-406b. La parte de tasa (ANA-004, GEN-008, F-08) pasa a OST-406c
- **Riesgo (§34.7):** alto — cambia cómo mide drone la latencia con lo que recibe de la red, y cómo y cada cuánto marca un paquete al enviar
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase3-a8861c`, rama `JeshuF/next-fase3-a8861c`, base `ad9d219`

## Objetivo
drone da, por puerto que recibe y GUID, el mínimo, máximo, media, desviación, percentiles e IPDV (RFC 3393) de la latencia, sin perder ni mezclar mediciones. La GUI y la CLI los muestran.

## Comportamiento actual (evidencia)
- `server/streamtiming.cpp:83-85`, `:135-142`: solo hay la media de la latencia y la media del valor absoluto de la diferencia entre muestras seguidas, llamada «jitter».
- `server/streamtiming.cpp:120-157`: una llegada cuyo envío aún no está anotado **se borra**. Los dos se capturan en hilos distintos, con hasta 100 ms de espera cada uno, así que se pierden mediciones buenas.
- `server/streamtiming.h:96-101`: la clave no lleva el puerto TX (hay un `TODO`). Dos puertos que envían con el mismo GUID (0 si no se cambia) se pisan, y la latencia sale mal.
- `server/streamtiming.cpp:34`, `server/pcaptxthread.cpp:634`: los registros se emparejan cada 3 s, y el id de la marca tiene 8 bits que **comparten todos los streams del puerto**. Si un id se repite antes de emparejar, el envío nuevo pisa al anterior y la latencia sale mal. Hoy pasa con unos 430 streams del mismo GUID; con una marca por segundo pasaría con 128 streams (simulado en `out/ost406b/pairing406.py`).
- `server/myservice.cpp:470-486`: un Start borra los resultados de los puertos que transmiten, y nada pendiente. En un puerto que solo recibe se mezclan las muestras de todos los envíos.
- `server/streamtiming.cpp:132`: cada `PortTiming` se crea con `new` y no se libera nunca.
- `server/streamtiming.cpp:169-192`: la limpieza compara la hora del equipo con la de los paquetes. Si la hora cambia, borra de más o de menos.
- `server/abstractport.h:196`: drone marca un paquete por stream **cada 5 s**. Para un p99 (100 muestras) harían falta más de 8 minutos, y para un p99.9, 83.
- `client/streamstatsmodel.cpp:336-353`: la media entre puertos cuenta igual a uno con 1 muestra que a uno con 1000, y el que tiene una sola baja la media de la jitter con un 0.

## Comportamiento deseado

### 1. `server/latencystats.h` (nuevo, sin pcap)
```cpp
struct LatencySummary {
    quint64 samples = 0;
    qint64 minNs = 0, maxNs = 0;
    double meanNs = 0, stddevNs = 0;                // stddev with n - 1
    std::optional<quint64> p50Ns, p95Ns, p99Ns, p999Ns;
    // Of two samples in a row, the second minus the first (RFC 3393)
    qint64 ipdvMinNs = 0, ipdvMaxNs = 0;
    double ipdvMeanAbsNs = 0;                       // the jitter of 1.3.0
    std::optional<quint64> ipdvP99AbsNs;
};
class LatencyStats {
public:
    void add(qint64 delayNs);
    void add(const LatencyStats &other);            // of another TX port
    LatencySummary summary() const;
};
```
- **Histograma:** un `QList` ordenado de `{quint16 cubo, quint32 cuenta}`, 8 bytes por cubo usado, y otro para |IPDV|. Por debajo de 128 ns, un cubo por ns; por encima, 64 por potencia de dos. Con `e = max(bits(v) − 7, 0)`, el cubo es `e·64 + (v >> e)`, y su valor, el del centro, sin salir de [mín., máx.]. El error es del 0,8 % como mucho.
- **Por qué no un `QMap`,** como decía el plan: con 16 384 streams, latencias entre 1 y 10 ms y 10 000 muestras de cada uno, pediría 1,2 GB; la lista, unos 94 MB (calculado en `out/ost406b/latency406.py`).
- **Percentil:** el valor de la muestra número `ceil(p·n)`. **Solo se da con 1/(1−p) muestras o más**: 2, 20, 100 y 1000. Con menos sería el máximo con otro nombre. En |IPDV| cuenta el número de pares.
- **Valores negativos** (relojes con ruido): cuentan como 0 en los percentiles; el mínimo, la media y la IPDV conservan el signo.
- **Sin desbordar:** el retardo se recorta a ±(2^62 − 1). Media y desviación, con el método de Welford.
- Modelo de referencia: `out/ost406b/latency406.py`.

### 2. `server/streamtiming.{h,cpp}`
- **Clave con el puerto TX:** `packetTtagId()` da el puerto TX en el segundo byte en todas las plataformas, no solo en Windows, y la clave son esos 16 bits y el GUID.
- **Se empareja al anotar** el segundo de los dos registros, con un solo candado en lugar de tres. Si llega antes el de recepción, espera a su envío hasta 2 s. Un envío guardado hace más de 30 s no se usa. De un paquete repetido cuenta la primera copia.
- **Un `LatencyStats` por puerto que recibe, puerto TX y GUID.** `stats(puerto, guid)` los suma, sin comparar en la IPDV paquetes de puertos TX distintos.
- **Por ejecución:** método nuevo `newJob(puertoTx)`, que borra lo pendiente que ese puerto envió y sus muestras **en todos los puertos de drone**. `MyService::startTransmit()` lo llama junto a `resetStreamStatsAll()`. Así la latencia es la del último envío también en el puerto que solo recibe, como los contadores de secuencia de OST-406a.
- `clear(puerto)` y `clear(puerto, guid)` borran las muestras y las llegadas pendientes de ese puerto, como hoy.
- **Un solo temporizador, de 3 s,** y solo para caducar: llegadas de más de 2 s y envíos de más de 30 s. Usa un reloj monótono que anota cuándo se guardó cada registro; el constructor lo recibe, para los tests. La latencia sigue saliendo de la hora de los paquetes que da pcap.
- **Memoria:** `timing_` guarda los objetos por valor, sin `new`; los registros, la hora en ns. Topes: 524 288 envíos pendientes (30 s de 16 384 streams), 131 072 llegadas pendientes y `kMaxTimedStreams = 16384` por puerto que recibe. Al pasarlos, lo nuevo no se mide y drone lo avisa una vez en el log.
- Se borra la variante de `recordTxTime()` con lista, que nadie usa.

### 3. Las marcas al enviar (`server/txpacket.h`, `server/pcaptxthread.{h,cpp}`)
- `kTtagTimeInterval_` pasa de 5 a 1 s: p95 a los 20 s, p99 a los 100 s y p99.9 a los 17 minutos.
- **Cada GUID tiene su propio id,** y dos marcas suyas van separadas 125 ms o más: ningún id se repite en 32 s, que es más de lo que drone guarda un envío.
```cpp
class TtagIds {
public:
    // The id of the mark of a packet of 'guid'; none if its last one is too recent
    std::optional<quint8> next(uint guid, qint64 nowMs);
};
```
- **Los ids siguen de un envío a otro:** ni un Start ni una lista nueva los vacían. Si volvieran a 0, un paquete del envío anterior que aún está en camino se emparejaría con el mismo id del nuevo.
- Un paquete al que le toca marca y no la recibe, porque es pronto o porque no lleva una firma válida, se envía sin tocar. Solo se nota si más de 8 streams comparten GUID: entre todos dan unas 8 muestras por segundo.
- El formato de la firma no cambia.

### 4. Protobuf (`StreamStats`, números reservados por el plan)
`latency_samples = 22` (uint64), `latency_min = 23` y `latency_max = 24` (sint64), `latency_p50 = 25`, `latency_p95 = 26`, `latency_p99 = 27` y `latency_p999 = 28` (uint64), `latency_stddev = 29` (double), `ipdv_min = 30` y `ipdv_max = 31` (sint64), `ipdv_p99_abs = 32` (uint64), todos en ns, y `timestamp_source = 33` (`"software-pcap"`).
- Solo van con alguna muestra; los percentiles, con las suficientes; la IPDV, con dos.
- `latency` y `jitter` siguen igual: la media (0 si sale negativa) y la media de |IPDV|.

### 5. GUI (`client/streamstatsmodel.{h,cpp}`)
- Dos columnas tras "Avg Jitter": "p99\nLatency" y "Max\nIPDV" (el mayor |IPDV|). Solo aparecen si algún stream trae `latency_samples`. Con varios puertos, el peor de ellos. `--` donde no hay dato.
- El título de "p99\nLatency" lleva un tooltip que dice que necesita 100 muestras, una por segundo.
- "Avg Latency" y "Avg Jitter" pesan cada puerto por sus muestras y por sus pares. Con un drone 1.3.0, el cálculo es el de hoy.

### 6. CLI (`cli/clicommands.cpp`)
En cada elemento de `stream_stats`, `latency_stats`: `null` sin muestras, o
```json
{"samples": 120, "min_ns": 0, "max_ns": 0, "stddev_ns": 0, "p50_ns": 0, "p95_ns": 0, "p99_ns": 0, "p999_ns": null,
 "ipdv": {"min_ns": 0, "max_ns": 0, "p99_abs_ns": 0}, "timestamp_source": "software-pcap"}
```
`ipdv` es `null` con una sola muestra. La media sigue en `latency` y la media de |IPDV| en `jitter`.

### 7. Documentos
- `docs/next/ARCHITECTURE.md`: definiciones, unidades, signo, qué pares se comparan, de dónde sale la hora y los límites.
- `docs/next/SCENARIO_FORMAT.md`: `latency_stats`.
- `docs/next/FINDINGS-1.3.0.md`: F-11 y F-12 a `fixed`, con el recuento.

## Alcance permitido
`server/latencystats.h`, `server/streamtiming.{h,cpp}`, `server/txpacket.h`, `server/pcaptxthread.{h,cpp}`, `server/myservice.cpp`, `server/abstractport.{h,cpp}`, `server/pcaprxstats.cpp`, `server/pcaptxttagstats.cpp`, `common/sign.{h,cpp}`, `common/protocol.proto`, `client/streamstatsmodel.{h,cpp}`, `cli/clicommands.cpp`, `tests/tst_latencystats.cpp`, `tests/tst_streamtiming.cpp`, `tests/tst_timestamp.cpp`, `tests/tst_sign.cpp`, `tests/tst_txpacket.cpp`, `tests/tst_myservice.cpp`, `tests/tst_streamstatsmodel.cpp`, `tests/tst_cli.cpp`, `tests/fakedrone.h`, `tests/compatfixtures.h`, `tests/CMakeLists.txt` y los tres documentos.

## Fuera de alcance
- **La tasa y la opción "Stream Statistics" desde la CLI:** OST-406c.
- **Latencia entre dos drones:** necesita relojes sincronizados (ANA-005). Sin los dos sellos en el mismo drone no hay muestra, como hoy.
- **Un paquete que llega a dos puertos del mismo drone** da una sola muestra, como hoy.
- **`rx_pkts` y `rx_bytes` en un puerto que solo recibe:** siguen acumulando entre envíos, como hoy. `ARCHITECTURE.md` lo dice junto a la latencia, que no acumula.
- `git`: el implementer no hace commits.

## Interfaces y compatibilidad
- **Drone o cliente 1.3.0:** no conocen los campos y siguen como hoy. Un receptor 1.3.0 entiende las marcas igual, solo que recibe más.
- **`jitter`** compara ahora paquetes separados 1 s, no 5: la definición es la misma, pero los valores pueden cambiar algo.
- **Puerto que solo recibe:** su latencia y su jitter pasan a ser las del último envío. En 1.3.0 acumulan hasta borrar las estadísticas.
- **Sesiones, streams y PCAP:** sin cambios. Los fixtures no se regeneran.

## Dependencias y licencia
Ninguna.

## Tests
Primero los tests, vistos en rojo.

| Test | Qué comprueba |
|---|---|
| **`tst_latencystats`** (nuevo) | |
| `knownDatasetQuantiles` | 1 a 10 000 µs: percentiles a menos del 0,8 %, media 5000,5 µs y desviación 2886,896 µs |
| `fewSamplesNoPercentile` (por datos) | 1, 2, 19, 20, 99, 100, 999 y 1000 muestras: qué percentiles hay |
| `emptyAndSingle` | sin muestras, todo a 0 y sin NaN; con una, sin IPDV |
| `ipdvSigned` | 10, 15, 12: mínimo −3, máximo +5 y media de |IPDV| 4 |
| `negativeAndHugeDelays` | −3 µs; ±2^62 ns seguidos sin desbordar |
| `randomAgainstSort` | series al azar contra ordenar las muestras |
| `mergeIsTheSum` | sumar dos series da lo mismo que contarlas juntas, sin IPDV entre ellas |
| **`tst_streamtiming`** (nuevo) | |
| `rxBeforeTxIsPaired`, `rxWithoutTxIsDropped` | la llegada espera a su envío; a los 2 s se descarta |
| `manyStreamsManyMarks` (por datos) | 128 y 256 streams con GUID propio, y 100 y 1000 con el mismo, una marca por segundo, ids de `TtagIds`, 2 % de pérdida y 2 % de duplicados, sin leer estadísticas entre medias: ninguna latencia falsa |
| `txPortsAreApart` | el mismo GUID e id desde dos puertos: dos latencias correctas |
| `duplicateKeepsTheFirst` | un paquete repetido da una sola muestra, la primera |
| `quickRestartsDoNotMix` | 20 envíos seguidos de 1 s, 50 GUID y 0,5 s de latencia: ninguna latencia falsa |
| `newJobClearsEveryReceiver` | borra las muestras de ese puerto TX en los demás puertos, y no las de otro |
| `clearPort`, `clearOneGuid` | borran lo de ese puerto o GUID, y nada más |
| `ipdvNotAcrossTxPorts` | dos puertos TX con el mismo GUID y retardos distintos: IPDV 0 |
| `expiryUsesInjectedClock` | un envío caduca a los 30 s del reloj inyectado, también al emparejar, sea cual sea la hora de los paquetes |
| `pendingIsBounded` | más marcas distintas que el tope en cada lado: no lo pasa, y la memoria medida va al informe |
| `startStopStress` | 1000 ciclos de empezar, medir, borrar y parar, con dos hilos anotando |
| **`tst_txpacket`** | `TtagIds`: ids por GUID, 125 ms entre marcas y ninguno repetido en 30 s |
| **`tst_sign`** | el puerto TX de `packetTtagId()` en todas las plataformas |
| **`tst_myservice`** | `getStreamStats` con 0, 1 y 100 muestras: qué campos van; un Start los borra también en el puerto que solo recibe |
| **`tst_streamstatsmodel`** | sin `latency_samples`, la tabla y los valores de hoy; con ellos, las dos columnas, `--`, el peor puerto y la media pesada |
| **`tst_cli`** | `latency_stats` con valores, con percentiles a `null` y entero a `null` |

`streamTimingLatencyAbove2s` (`tests/tst_timestamp.cpp:211`) sigue pasando sin tocarlo, salvo el nombre de los campos.

## Criterios de aceptación
- [x] Los tests nuevos se vieron fallar antes de implementar y pasan después (con las excepciones del informe)
- [x] Con un drone 1.3.0, la tabla de la GUI y el informe de la CLI (salvo `latency_stats: null`) son los de hoy
- [x] `latency` y `jitter` dan lo mismo que antes para las mismas muestras
- [x] La memoria medida de los registros pendientes en su tope y de 16 384 `LatencyStats` con 1000 y 10 000 muestras entre 1 y 10 ms, en el informe y en `ARCHITECTURE.md`
- [x] ctest entero en las cinco configuraciones, sin avisos nuevos y con 0 informes de ASan y UBSan
- [x] No se modificó ningún archivo fuera del alcance
- [x] Comandos de test exactos y resultados reales en el informe

### Prueba en vivo
En el loopback de Npcap no se puede: drone solo mide lo que llega de **otro** puerto suyo, y ahí hay uno solo. Haría falta un drone de Linux en WSL con dos tarjetas virtuales unidas entre sí, sin salir del equipo. No forma parte de esta tarea: se pedirá permiso aparte.
- [ ] Un envío entre dos puertos virtuales: muestras, percentiles e IPDV coherentes con una captura de los dos lados

## Informe
- **Rojo:** `powershell.exe -NoProfile -ExecutionPolicy Bypass -File out/ost406b/dev.ps1 <tests>` (compila en msvc-release y ejecuta), con los cuerpos vacíos: 15 fallos en `tst_latencystats`, 16 en `tst_streamtiming`, 2 en `tst_txpacket`, 4 en `tst_myservice`, 1 en `tst_timestamp`, 3 en `tst_streamstatsmodel` y 4 en `tst_cli`.
- **Verde:** ctest 57/57 en msvc-release, msvc-debug, linux-release, linux-clang-release y linux-asan, con 0 informes de ASan y UBSan.
- **Sin ver fallar:** `txPortByte` de `tst_sign`, porque en Windows el puerto TX ya estaba, y `oldDroneLatencyIsAsBefore`, que fija lo de hoy.
- **Sin test automático:** poner la marca dentro de `PcapTxThread::sendQueueTransmit()` y los dos hilos de captura. Necesitan una captura real.

### Memoria medida (Windows, bytes privados)
- Registros pendientes en los dos topes: 36 MiB.
- 16 384 `LatencyStats` con latencias entre 1 y 10 ms: 167 MiB con 1000 muestras de cada uno y **296 MiB con 10 000**, por puerto que recibe. El cálculo del brief, 94 MB, contaba solo los cubos usados. La causa probable de la diferencia, sin aislar, es la capacidad sobrante de `QList` y las cabeceras del montón. Se acepta: es el caso extremo, y sigue por debajo de los 1,2 GB calculados para `QMap`.

### Desviaciones aceptadas
- `LatencySummary` lleva también `pairs`: con una muestra de cada uno de dos puertos TX no hay ningún par, y la IPDV no se envía.
- La media sale de la suma, no de la media incremental de Welford: da lo mismo que las divisiones de 1.3.0.
- «Avg Jitter» muestra `-` sin pares, no `0 ns`.
- El fragmento bajo `#if 0` de `sendQueueTransmit()` usa la variable local `ttagId`: el miembro ya no existe.

### Diseño de la tabla
Dibujada con los seis temas y sin ninguno, sin abrir la aplicación: las dos columnas siguen a «Avg Jitter» y se leen bien. Los títulos cortados de los temas material son anteriores (OST-406a).

## Riesgos y rollback
- **Más marcas al enviar:** cinco veces más paquetes con la marca, uno por segundo y stream. Cada uno cuesta una búsqueda en una tabla por GUID en el hilo de envío. Un puerto con T-Tag ya va paquete a paquete en Windows.
- **Firmas falsas:** la firma no lleva autenticación. Los topes protegen la memoria, no los números.
- **Rollback:** revertir el commit. Ningún archivo de usuario cambia de formato.

## Aprobaciones
- Revisión de Opus: hecha (`qt-cpp-review` con su linter, y `ecc:security-review`, en línea), sin defectos en el código; retoques de comentarios y de `qMin`/`qMax`
- Aprobación del usuario: sí, 2026-12-23 («Sí, apruébala»), para implementarlo y hacer el commit en local. No incluye pruebas en vivo, push, PR ni merge.
