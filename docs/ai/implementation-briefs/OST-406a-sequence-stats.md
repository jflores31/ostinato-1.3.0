# Brief de implementación — OST-406a: pérdida, duplicados, desorden y huecos (ANA-002, ANA-003)

- **Plan:** `docs/superpowers/plans/2026-12-18-ostinato-next-fase3-motores-generacion-cli.md`, tarea OST-406a
- **Riesgo (§34.7):** alto — cambia el hilo de recepción de drone, que lee paquetes de la red, y cómo se calcula "Pkt Loss" con secuencia
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase3-a8861c`, rama `JeshuF/next-fase3-a8861c`, base `c465b52` (OST-405 y el arreglo de Payload)

## Objetivo
Para los streams con `sequence_numbers`, drone cuenta en el puerto que recibe los paquetes únicos, duplicados, desordenados y tardíos, y los huecos. La GUI y la CLI los muestran, y la pérdida deja de engañarse con los duplicados.

## Comportamiento actual (evidencia)
- `server/pcaprxstats.cpp:119-148`: el hilo de recepción suma `rx_pkts` y `rx_bytes` por GUID **sin tomar `streamStatsLock_`**, mientras `updateRxStreamStats()` lee y borra el mismo `QHash` con él: es una carrera.
- `server/pcaprxstats.cpp:125-137`: en Windows no hay dirección en pcap. drone ve también lo que él mismo envía, y para la latencia lo descarta comparando el puerto TX de la firma con el suyo.
- `server/pcaptransmitter.cpp:71-77`: para `rx_pkts` lo compensa restando los enviados.
- `client/streamstatsmodel.cpp`: "Pkt Loss" es `tx_pkts − rx_pkts`. Un duplicado tapa una pérdida.
- `server/myservice.cpp:483`: cada Start borra las estadísticas de los puertos que arrancan, no las de los que solo reciben.
- `server/abstractport.cpp:856-868`: el borrado no recoge antes lo que los hilos aún no han entregado, que aparece después del borrado.

## Comportamiento deseado

### 1. `server/seqtracker.h` (nuevo, sin pcap)
```cpp
constexpr int kSeqWindow = 4096;      // packets
constexpr int kMaxSeqTrackers = 16384; // of a port
struct SeqCounts {
    quint64 unique = 0, duplicates = 0, reordered = 0, maxReorderDepth = 0,
            late = 0, stale = 0;
    std::array<quint64, 5> gaps{};    // of 1, 2-3, 4-7, 8-15 and 16 or more
};
class SequenceTracker {               // one TX port and GUID
public:
    void add(quint32 seq, quint8 job);
    SeqCounts counts() const;
};
class RxSequences {                   // all those of a RX port
public:
    void add(uint guid, quint8 txPort, quint32 seq, quint8 job);
    std::optional<SeqCounts> counts(uint guid) const; // sum of its TX ports
    void clear();
    void clear(uint guid);
};
```
- **Un contador por puerto TX y GUID.** El mismo GUID en dos puertos que envían son dos secuencias; con una sola, todo parecería duplicado.
- **Comparación** con aritmética serial de 24 bits (RFC 1982): la vuelta a 0 no es desorden.
- **Desordenado:** llega después de otro mayor, dentro de la ventana. Profundidad: la distancia al mayor visto.
- **Tardío:** más viejo que la ventana. No se sabe si es nuevo, así que no cuenta como único: es pérdida.
- **Otra ejecución:** los contadores y la ventana empiezan de cero. Un paquete de la ejecución inmediatamente anterior es `stale` y no toca nada más. Se compara por igualdad y no por orden, porque la ejecución tiene 8 bits y empieza en un número al azar.
- **Principio:** una ejecución empieza en 0, así que perder los primeros cuenta como hueco. Si el primero que se ve es 4096 o mayor, la recepción empezó tarde y se cuenta desde él.
- **Huecos:** `counts()` da los que ya salieron de la ventana más los que hay dentro. Un hueco que se llena deja de contar. Se recorre por palabras de 64 bits, porque el hilo de recepción espera mientras tanto.
- **Tope:** por encima de `kMaxSeqTrackers`, un par nuevo se cuenta como hoy, sin secuencia, y drone lo avisa una vez en el log. Las firmas llegan de la red y cualquiera puede inventarlas.

### 2. Recepción (`server/pcaprxstats.{h,cpp}`)
- Los contadores de hoy y los nuevos se actualizan con `streamStatsLock_` tomado, que cierra la carrera.
- Donde pcap no da la dirección, no se cuentan los paquetes cuyo puerto TX es el propio, como ya hace la latencia.
- `SignProtocol::packetSequence()` devuelve además el puerto TX.

### 3. drone (`server/abstractport.{h,cpp}`, `server/pcapport.{h,cpp}`)
- `AbstractPort` tiene dos métodos virtuales, para leer y para borrar los contadores de un GUID; `PcapPort` los da desde `PcapRxStats`.
- `resetStreamStats()` y `resetStreamStatsAll()` recogen antes lo pendiente de los hilos y borran también las secuencias.

### 4. Protobuf (`StreamStats`, números reservados por el plan)
`rx_unique = 15`, `rx_duplicates = 16`, `rx_reordered = 17`, `rx_max_reorder_depth = 18`, `rx_late = 19`, `rx_stale = 20` (uint64) y `rx_gap_histogram = 21` (repeated uint64). Solo van en los GUID con secuencia.

### 5. Pérdida
`Σ tx_pkts − Σ rx_unique`; en un puerto sin secuencia, `rx_pkts`, como hoy. Se escribe en `docs/next/ARCHITECTURE.md`, con sus límites.

### 6. GUI (`client/streamstatsmodel.{h,cpp}`)
- Tres columnas junto a "Pkt Loss": "Total\nDuplicates", "Total\nReordered" y "Total\nLate". Solo aparecen si algún stream trae secuencia; sin ella la tabla es la de hoy.
- Un stream sin secuencia muestra `--` en ellas, como "Send Failures" con un drone 1.3.0.

### 7. CLI (`cli/clicommands.cpp`)
En cada elemento de `stream_stats`, `sequence`: un objeto con todos los contadores, o `null`.

### 8. Documentos
`docs/next/ARCHITECTURE.md`, `docs/next/SCENARIO_FORMAT.md` y una frase en `README.md` y `CLAUDE.md`.

## Alcance permitido
`server/seqtracker.h`, `server/pcaprxstats.{h,cpp}`, `server/abstractport.{h,cpp}`, `server/pcapport.{h,cpp}`, `common/sign.{h,cpp}`, `common/protocol.proto`, `client/streamstatsmodel.{h,cpp}`, `cli/clicommands.cpp`, `tests/tst_seqtracker.cpp`, `tests/tst_streamstatsmodel.cpp`, `tests/tst_sign.cpp`, `tests/tst_cli.cpp`, `tests/tst_myservice.cpp`, `tests/fakedrone.h`, `tests/benchport.h`, `tests/compatfixtures.h`, `tests/CMakeLists.txt` y los cuatro documentos.

## Fuera de alcance
- **Latencia y percentiles:** OST-406b.
- **Que un Start borre también los puertos que solo reciben:** `rx_pkts` sigue acumulando entre envíos, como hoy.
- **Dos drones con el mismo número de puerto en Windows:** el que recibe toma los paquetes del otro por suyos, igual que hoy con la latencia. Sin secuencia, la pérdida se calcula como hoy.
- `git`: el implementer no hace commits.

## Interfaces y compatibilidad
- **Drone 1.3.0 o cliente 1.3.0:** no conocen los campos y siguen como hoy.
- **Sesiones, streams y PCAP:** sin cambios. Los fixtures no se regeneran.

## Dependencias y licencia
Ninguna.

## Tests
Primero los tests, vistos en rojo. El modelo de referencia es `out/ost404b/seq406.py`, comprobado con un recuento directo en 400 series al azar.

| Test | Qué comprueba |
|---|---|
| **`tst_seqtracker`** (nuevo) | |
| `inOrderAllUnique`, `duplicatesCounted` | 10 000 en orden; los mismos dos veces |
| `reorderDepth` | 0, 1, 3, 2, 4: un desordenado de profundidad 1 y ningún hueco |
| `gapHistogram` (por datos) | 0, 2, 5, 10, 30: `{1, 1, 1, 0, 1}`; primeros perdidos; un hueco que se llena; uno que cruza el borde de la ventana; uno mayor que ella |
| `seqWrapIsNotReorder` | de 0xFFFFFE a 1 |
| `previousJobIsStale`, `newJobStartsAgain` | la anterior no toca nada; la nueva empieza de cero, también con un número menor |
| `lateBeyondWindow`, `lateStart` | 0, 5000, 1: un tardío; empezar en 5000 no es un hueco |
| `randomSeries` | series al azar con pérdidas, duplicados y desorden contra un recuento directo |
| `txPortsAreApart` | el mismo GUID desde dos puertos: ningún duplicado, y la suma de los dos |
| `trackersAreBounded` | 100 000 GUID: `kMaxSeqTrackers` contadores, en menos de 12 MiB |
| **`tst_sign`** | el puerto TX de `packetSequence()` |
| **`tst_myservice`** | `getStreamStats` con y sin secuencia; borrar deja a cero también lo pendiente |
| **`tst_streamstatsmodel`** (nuevo) | sin secuencia, las columnas y los valores de hoy; con ella, las tres columnas, `--` en los demás y la pérdida con duplicados |
| **`tst_cli`** | `sequence` con valores y a `null` |

## Criterios de aceptación
- [x] Los tests nuevos se vieron fallar antes de implementar y pasan después (con las excepciones del informe)
- [x] Sin secuencia, las estadísticas, la tabla de la GUI y el informe de la CLI (salvo `sequence: null`) son los de hoy
- [x] El hilo de recepción no toca ningún contador sin el candado
- [x] El coste por paquete recibido, antes y después, en el informe
- [x] ctest entero en las cinco configuraciones, sin avisos nuevos y con 0 informes de ASan y UBSan
- [x] No se modificó ningún archivo fuera del alcance
- [x] Comandos de test exactos y resultados reales en el informe

### Prueba en vivo (Opus, con permiso del usuario justo antes)
El plan pedía enviar y recibir por el mismo adaptador. En Windows no sirve: drone descarta lo que lleva su propio puerto TX. En su lugar, solo en el loopback de Npcap y con un drone aparte en `127.0.0.1`, se reenvía una captura hecha a mano con la firma de otro puerto TX, que drone manda sin tocar (OST-405):
- [x] 10 000 paquetes en orden: `rx_unique` 10 000 y lo demás a 0
- [x] La misma captura con pérdidas, duplicados y desorden conocidos: los contadores dan justo esos números

**Hecha el 2026-12-23** con permiso del usuario («Si , lanzalo»), sobre el commit `07624b5`, instalado en una copia aparte cuyo único puerto era el del loopback, comprobado antes de cada envío. En lugar de una captura se usó una trama en Hex Dump con los números en una lista: es lo mismo en la red. `dumpcap` recogió todos los paquetes tal como se enviaron, sin fallos.

| Envío | Resultado |
|---|---|
| 10 000 en orden | `unique` 10 000 y lo demás a 0 |
| 2466 con fallos conocidos | `unique` 2413, `duplicates` 47, `reordered` 120, `max_reorder_depth` 58, `late` 1, `stale` 2 y huecos `{2065, 57, 3, 1, 2}`: lo mismo que el modelo en Python |
| 2 × 1000 numerados por el propio drone | `sequence` a `null`: drone no cuenta lo que lleva su puerto TX |

- **El puerto tiene que llevar estadísticas por stream** («Stream Statistics» en la configuración del puerto de la GUI, apagado por defecto). Sin eso, `stream_stats` sale vacío. La CLI no lo puede activar: la prueba lo hizo por RPC. `SCENARIO_FORMAT.md` y `README.md` ya lo dicen.
- **`rx_pkts` es 0 en estos envíos:** sin dirección en pcap, drone resta lo que él mismo envió, como en 1.3.0.

## Informe
- **Rojo:** `powershell.exe -NoProfile -ExecutionPolicy Bypass -File out/ost406a/dev.ps1 <tests>` (compila en msvc-release y ejecuta), con los cuerpos vacíos: 18 fallos en `tst_seqtracker`, 2 en `tst_sign`, 4 en `tst_myservice`, 1 en `tst_streamstatsmodel` y 2 en `tst_cli`.
- **Verde:** ctest 55/55 en msvc-release, msvc-debug, linux-release, linux-clang-release y linux-asan, con 0 informes de ASan y UBSan.
- **Contra el modelo en Python:** 3000 series al azar (7 millones de paquetes, con tardíos, cambios de ejecución, saltos y la vuelta de los 24 bits) dan lo mismo.
- **Sin ver fallar:** `withoutSequenceTheTableIsAsBefore` y `clearRemovesSequenceColumns`, que fijan lo de hoy, y las medidas de coste.
- **Sin test automático:** el candado y el descarte del puerto TX propio en `PcapRxStats`. Necesitan una captura real: la prueba en vivo los ejecuta.

### Coste por paquete recibido
msvc-release, `-median 5`, con el candado libre:

| Recuento | 1 GUID | 1000 GUID |
|---|---|---|
| antes | 28 ns | 33 ns |
| sin secuencia | 33 ns | 41 ns |
| con secuencia | 61 ns | 72 ns |

Aparte, `packetSequence()` añade 15 ns, lleve o no secuencia. En total, unos 20 ns más sin secuencia y unos 50 con ella.

### Desviaciones aceptadas
- El último parámetro de `packetSequence()` es opcional: `tst_txpacket` y `tst_pcapbackend` también la llaman y no están en el alcance.
- **Memoria en el tope:** 632 bytes por contador, 10,9 MiB con sus enlaces según `sizeof`, que es lo que comprueba el test. Medidos en Windows son 12,15 MiB, por las cabeceras del montón: `ARCHITECTURE.md` dice «about 12 MiB».

### Diseño de la tabla
Dibujada con los seis temas y sin ninguno: las columnas nuevas siguen a «Pkt Loss» y se leen bien. En los temas material se cortan por los lados los títulos de toda la cabecera, también los de antes («TX PKTS», «DURATION»): el tema los pasa a mayúsculas y Qt mide el ancho sin contarlo. Es anterior a esta tarea y no se tocó.

## Riesgos y rollback
- **El hilo de recepción se retrasa y pcap pierde paquetes,** que parecerían pérdida de red: por eso se mide el coste, y el candado se toma por paquete y se suelta entre GUID al leer.
- **Alguien falsifica firmas** y ensucia los contadores: la firma no lleva autenticación. El tope protege la memoria, no los números.
- **drone reiniciado:** una de cada 128 veces, su primera ejecución coincide con una de las dos últimas que vio el receptor, y ese envío se cuenta mal hasta borrar las estadísticas.
- **Rollback:** revertir el commit. Ningún archivo de usuario cambia de formato.

## Aprobaciones
- Revisión de Opus: hecha (`qt-cpp-review` con su linter, `qt-ui-design` y `ecc:security-review`, en línea), sin defectos en el código. La prueba en vivo se hizo después, el mismo día.
- Aprobación del usuario: sí, 2026-12-23 («Sí, apruébalo»), para implementarlo y hacer el commit en local. No incluye la prueba en vivo, push, PR ni merge.
