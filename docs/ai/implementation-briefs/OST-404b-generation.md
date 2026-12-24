# Brief de implementación — OST-404b: semilla, lista de longitudes y modificadores en lista y con repetición (GEN-005, GEN-006, GEN-007)

- **Plan:** `docs/superpowers/plans/2026-12-18-ostinato-next-fase3-motores-generacion-cli.md`, «Tarea OST-404b». Este brief manda donde concreta o corrige el plan (ver «Cambios respecto al plan»).
- **Riesgo (§34.7):** alto — cambia el generador de tramas que usan drone, la GUI y la CLI, y el protobuf del stream, que también se guarda en sesiones y archivos de streams.
- **Worktree:** `.claude/worktrees/next-fase3-a8861c`, rama `JeshuF/next-fase3-a8861c`, base `936c502`.

## Objetivo
Un stream puede llevar una semilla que hace repetible todo lo aleatorio de sus tramas, una lista de longitudes con pesos, y modificadores de campo que recorren una lista de valores o mantienen cada valor N tramas. Un drone que no lo entiende no recibe nunca un stream así.

## Comportamiento actual (evidencia)
- **Longitud aleatoria:** mezcla SplitMix64 de la dirección del objeto y el índice (`common/streambase.cpp:249-267`). No se repite entre ejecuciones ni entre copias.
- **Campos, direcciones y payload aleatorios:** generador global, sin índice (`common/abstractprotocol.cpp:1184-1186`; `common/payload.cpp:151-161`; `common/ip4.cpp:436,489`; `common/ip6.cpp:341,404`; `common/arp.cpp:348,456`; `common/iputils.h:64,115`, que usan `igmp.cpp:125` y `mld.cpp:183`).
- **Sumas de control:** se calculan volviendo a pedir los campos (`common/abstractprotocol.cpp:884`). Con un valor aleatorio la segunda petición da otro, así que hoy la suma sale mal (el código lo dice: `payload.cpp:152`, «cksum is incorrect for random pattern»). Con semilla y el mismo índice, el valor es el mismo y la suma sale bien.
- **Modificadores:** `x = (frameIndex % count) * step` (`common/abstractprotocol.cpp:1159`). Con `count` 0 es una división por cero, que tumba a drone (leído en el código, no ejecutado).
- **Drone construye un anillo de tramas:** al menos 256 en Windows y 16 en Linux y BSD, redondeado a un múltiplo del recuento de variaciones, y lo repite (`server/abstractport.cpp:336-341`).
- **Tablas indexadas por el enum:** `kLengthModes` y `kModifiers` (`common/enginecapabilities.cpp:262-265`). Un valor nuevo leería fuera de ellas.
- **Editor de la GUI:** los combos tienen 5 modos de longitud y 3 de modificador. Al aceptar escribe el índice del combo (`client/streamconfigdialog.cpp:1112`, `client/variablefieldswidget.cpp:342`): perdería una lista o una repetición sin avisar.
- **Apply no valida nada** (`client/portgroup.cpp:759`); `Port::capabilities()` no lo usa nadie. En la CLI, `run --scenario` valida y `run --streams` no.
- **Exportador a Python:** escribe un campo repetido con `.add()`, que no vale para una lista de números.

## Comportamiento deseado

### Protobuf (`common/protocol.proto`), todo `optional` o `repeated`
| Mensaje | Campo |
|---|---|
| `StreamCore` | `random_seed = 18` (uint64); `random_algorithm = 19` (uint32, por defecto 1 = SplitMix64 v1); `length_list = 20` (repeated `LengthEntry`); `FrameLengthMode.e_fl_list = 5` |
| `LengthEntry` (nuevo) | `required uint32 length = 1; optional uint32 weight = 2 [default = 1];` |
| `VariableField` | `list_values = 8` (repeated uint32); `repeat = 9` (uint32, por defecto 1); `Mode.kList = 3` |

### Aleatorio por semilla
- **Sin `random_seed`, todo es como hoy**, byte por byte en lo que no es aleatorio y con las mismas fuentes en lo que sí lo es (la dirección del objeto y el generador global).
- **Con `random_seed`**, cada valor aleatorio es `streamRandom(seed, salt, index)`, con `index` = el índice de la trama. Vale en Windows y en Linux por igual: nada depende del orden de bytes del equipo ni de punteros.
- **`salt`**, para que dos campos no salgan iguales:
  - 0: la longitud de la trama;
  - campos de un protocolo: `(orden + 1) << 16 | qué`. `qué` es el índice del campo (`ip4_srcAddr`, …), más `0x4000` para la segunda palabra de 64 bits de una dirección IPv6, o `0x8000 + n` para el modificador n del protocolo.
  - `orden` de un protocolo: cuántos tiene delante (`prev`). Dentro de un combo, `64 + 2 * parent->orden + los que tiene delante`.
- **Payload:** palabras de 64 bits escritas en little endian, con `index = (quint64(trama) << 16) | palabra`.
- Con semilla, las sumas de control de IP, TCP, UDP, ICMP e IGMP salen bien.

### Lista de longitudes (`e_fl_list`)
- Round-robin ponderado suave (el de nginx; a igual peso acumulado gana la primera entrada). Con (64 ×7, 570 ×4, 1518 ×1) la secuencia es 64, 570, 64, 64, 570, 64, 1518, 64, 570, 64, 570, 64.
- El periodo es la suma de los pesos y es también `frameSizeVariableCount()`.
- La secuencia se calcula una vez, en `protoDataCopyFrom()`; `frameLen(i)` solo lee `[i % periodo]`.
- **Límites:** de 1 a 256 entradas, pesos de 1 o más, suma de pesos de 4096 como mucho. `lengthListProblem(core)` da el texto del problema, o vacío. Una lista mala no se calcula: `frameLen()` da 64, como con un modo desconocido.
- `frameLenAvg()` y `averageFrameLen()` (`common/scenario.cpp`) dan la media ponderada; `largestFrameLen()`, la mayor.

### Modificadores
- `i = trama / repeat`. Con `kIncrement` y `kDecrement`, el paso es `(i % count) * step`. Con `kList`, el valor es `list_values[i % tamaño]`, bajo la máscara; `value`, `count` y `step` no cuentan. Con `kRandom`, el aleatorio es el de índice `i`.
- `count`, `repeat` y una lista vacía no dividen nunca por cero: 0 cuenta como 1, y con la lista vacía el campo no se toca.
- **`kRandom` con `repeat` mayor que 1 y sin semilla:** el valor sale de la dirección del objeto, como hoy la longitud aleatoria. El generador global no podría repetirlo.
- El periodo de cada campo, para el recuento de variaciones, es `count * repeat`, o el tamaño de la lista por `repeat`, sin desbordar.
- **Desbordamiento:** al pasar de `count` vuelve al principio, y el valor se recorta con la máscara. Es lo de hoy; queda escrito en `SCENARIO_FORMAT.md`.

### Capacidades
- `pcapCapabilities()` añade `"list"` a `lengthModes` y a `fieldModifiers`, y `"seed"` y `"repeat"` a `features`. `legacyCapabilities()` no cambia.
- `validateStreams()`:
  - `unsupported_feature` para la lista de longitudes, `kList`, `repeat` mayor que 1, `random_seed` y un `random_algorithm` distinto de 1, cada uno con su campo (`stream[i].core.random_seed`, …);
  - `invalid_value` para una lista de longitudes que no cumple los límites y para `kList` sin valores;
  - `out_of_range` para cada longitud de la lista que el motor no puede enviar.
- `refusedStreams(caps, streams)`: lo mismo sin los `out_of_range`. Es lo que impide enviar. Las longitudes fuera de rango siguen como hoy, con su aviso de recorte.

### Quién lo comprueba antes de enviar
| Sitio | Qué hace |
|---|---|
| GUI, Apply | si `refusedStreams()` da algo, no manda **ninguna** petición (tampoco la de los grupos de dispositivos), lo escribe en el registro, enseña un `QMessageBox` con las 10 primeras razones y el nombre de cada stream, y emite `applyFinished()` |
| CLI, `run --streams` | pide las capacidades y sale con 2, `error.code` `invalid_streams` y la lista `issues`, antes de tocar el puerto |
| CLI, `run --scenario` y `validate` | como en OST-404a: 2, `invalid_scenario` e `issues`. `validate` sin `--online` ve también la lista de longitudes mala y el `kList` sin valores |
| drone, `PcapBackend::prepare()` | si `refusedStreams()` da algo en un stream activado, falla con ese texto y no construye nada: así un cliente que no valida tampoco hace que salga otra cosa |

### Escenario
- Clave opcional `seed` en la raíz: un entero de 0 a 2^63-1, o un texto decimal hasta 2^64-1 (`invalid_value seed` si no).
- Un stream sin `random_seed` propia recibe `streamSeed(streamSeed(seed, p), stream_id)`, con `p` la posición del puerto en el documento y el `stream_id` del documento. Así dos puertos con el mismo `stream_id` no mandan lo mismo.

### GUI
- `streamUsesEditorUnknownFeatures(stream)`: verdadero con `e_fl_list`, `kList` o `repeat` mayor que 1. En ese caso, Edit Stream y la activación de la fila enseñan un aviso en lugar del diálogo, que nombra el stream y dice que se cambia en el escenario o el archivo del que salió.
- Un stream que solo lleva semilla se edita como siempre: el diálogo no toca `random_seed`.

### Exportar a Python
`PythonFileFormat::save()` falla con un texto claro si `refusedStreams(legacyCapabilities(), streams)` da algo, sin crear ni vaciar el archivo: python-ostinato 1.3.0 no tiene esos campos.

## Alcance permitido
- Nuevos: `common/streamrandom.h`, `tests/tst_generation.cpp`.
- `common/`: `protocol.proto`, `streambase.{h,cpp}`, `abstractprotocol.{h,cpp}`, `payload.cpp`, `ip4.cpp`, `ip6.cpp`, `arp.cpp`, `igmp.cpp`, `mld.cpp`, `iputils.h`, `enginecapabilities.{h,cpp}`, `scenario.{h,cpp}`, `pythonfileformat.cpp`, `CMakeLists.txt`.
- `server/pcapbackend.cpp`; `client/streamswidget.cpp`, `client/portgroup.cpp` y, si hace falta para probar sin ventana, un `.h` nuevo en `client/` con las funciones puras; `cli/clicommands.cpp`.
- `tests/`: `CMakeLists.txt`, `compatfixtures.h`, `tst_enginecapabilities.cpp`, `tst_scenario.cpp`, `tst_cli.cpp`, `tst_pcapbackend.cpp`, `tst_streamdialog.cpp`, y `tests/data/scenarios/` (un ejemplo con semilla y listas).
- `docs/next/SCENARIO_FORMAT.md`, la decisión 3 de `docs/next/ADR-0005-traffic-backend.md` (los nombres nuevos), `README.md` y `CLAUDE.md` (una frase cada uno), y el informe en este brief.

## Fuera de alcance
- Editar en la GUI la semilla, las listas o la repetición.
- Las otras 18 divisiones por un `count` de 0 de `arp`, `ip4`, `ip6` y `mac` (ya están en 1.3.0): anotarlas como seguimiento.
- Que el anillo de tramas mida lo mismo en todas las plataformas.
- Las sumas de control de lo aleatorio sin semilla.
- Números de secuencia (OST-405) y cualquier cambio en `tests/compat/` (los fixtures no se regeneran).

## Interfaces y compatibilidad
```cpp
// common/streamrandom.h: the same value for the same (seed, salt, index) on every platform
constexpr quint32 kStreamRandomAlgorithm = 1;   // SplitMix64 v1
constexpr quint64 kGolden = 0x9E3779B97F4A7C15ull;
quint64 splitMix64(quint64 z);                  // the finalizer of streambase.cpp:258-260, moved here
quint64 streamRandom(quint64 seed, quint32 salt, quint64 index);
    // splitMix64(splitMix64(seed + (salt + 1) * kGolden) + (index + 1) * kGolden)
quint64 streamSeed(quint64 seed, quint32 id);   // splitMix64(seed + (id + 1) * kGolden)

// common/abstractprotocol.h, protected
quint64 frameRandom(quint32 what, quint64 index) const; // with a seed: streamRandom; without: the global generator

// common/enginecapabilities.h
QString lengthListProblem(const OstProto::StreamCore &);  // empty: it can be used
QList<ValidationIssue> refusedStreams(const EngineCapabilities &, const OstProto::StreamConfigList &);

bool streamUsesEditorUnknownFeatures(const OstProto::Stream &);
```
- **Protobuf:** solo campos opcionales nuevos. Un stream sin ellos se serializa igual que hoy, byte por byte (`tst_compatfixtures` sin regenerar).
- **Sesiones y `.ostm`:** un archivo con funciones nuevas abierto en Ostinato 1.3.0 las pierde sin aviso (proto2 guarda lo desconocido, pero el modo sale fijo). Queda documentado.
- **drone 1.3.0 o sin capacidades:** se rechaza antes de tocar el puerto.
- **Windows y Linux:** los mismos valores para el mismo índice. El anillo tiene otra longitud, así que a partir de la trama 16 la secuencia del cable puede diferir entre plataformas. Dos ejecuciones con el mismo motor sí dan la misma. Queda documentado.

## Dependencias y licencia
Ninguna nueva. Sin descargas.

## Tests (primero, y vistos fallar)
- **`tst_generation`** (nuevo):
  - `streamRandomVectors`: `splitMix64(k * kGolden)` para k = 1, 2, 3 da `0xE220A8397B1DCDAF`, `0x6E789E6AA1B965F4`, `0x06C45D188009454F`; `streamRandom(0,0,0)` = `0xA706DD2F4D197E6F`, `(1,0,0)` = `0x5E41AB087439611E`, `(0,1,0)` = `0x46B73E79F0C37C00`, `(0,0,1)` = `0xB382A305F4414F5E`, `(0x0123456789ABCDEF, 0x203, 1000)` = `0x26480722D0E86FCD`; `streamSeed(42, 7)` = `0xCCF635EE9E9E2FA4`; `streamSeed(streamSeed(42, 0), 1)` = `0xF4ABD143FEB24055`, y con el puerto 1, `0x4F0482A72B57EE7D`;
  - `sameSeedSameFrames`: dos `StreamBase` distintos del mismo stream dan los mismos bytes en 1000 tramas, con longitud, direcciones IPv4, modificador y payload aleatorios;
  - `seededFramesGolden`: el SHA-256 de esas 1000 tramas es una constante, la misma en Windows y en Linux;
  - `differentSeedDifferentFrames` y `fieldsAreIndependent` (origen y destino IPv4, y dos capas IPv4 iguales, no salen iguales);
  - `noSeedKeepsTodaysBehaviour`: sin semilla, la longitud aleatoria sale de la fórmula de hoy con la dirección del objeto, y dos llamadas seguidas dan payloads distintos;
  - `seededChecksumsAreRight`: IPv4 con host aleatorio + UDP + payload aleatorio, con las dos sumas recalculadas sobre los bytes de la trama. También con ARP, IPv6, IGMP y MLD para comprobar que se repiten;
  - `lengthListWeights`: la secuencia de arriba en 12 tramas, la media ponderada, la mayor y `frameSizeVariableCount()` = 12;
  - `lengthListLimits_data`: vacía, peso 0, 257 entradas y suma 4097 dan problema; 256 entradas y suma 4096, no;
  - `listModifierCycles`, `repeatHoldsValue` (3 tramas por valor, en los cuatro modos), `repeatAndCountWrap` y `zeroCountDoesNotDivide` (`count` 0, `repeat` 0, lista vacía);
  - `variableCount_data`: `count * repeat`, lista por `repeat`, y saturado.
- **`tst_enginecapabilities`:** `legacyAgentRejectsNewFeatures` (cada función con su campo), `unknownAlgorithmIsRefused`, `refusedStreamsLeavesLengthsOut`, y el manifiesto PCAP con los nombres nuevos.
- **`tst_pcapbackend`:** `prepareRefusesABadLengthList` y `prepareRefusesAnUnknownAlgorithm`: error y ninguna trama construida.
- **`tst_scenario`:** la fila `seed` deja de ser `unknown_key`; `seed` con mal tipo, negativo, decimal o de más de 64 bits; ida y vuelta con 2^64-1; la semilla de cada stream; la propia del stream manda; media ponderada en `rateUnits`.
- **`tst_cli`:** `runValidatesBeforeTouchingPort`: contra un `FakeDrone` sin el bit de capacidades, `--streams` y `--scenario` con lista de longitudes salen con 2, nombran la función y `drone.changes` queda vacío.
- **`tst_streamdialog`:** `editorUnknownFeatures_data` y los textos de Apply (hasta 10, con el nombre del stream).
- **Exportar a Python:** falla con texto y el archivo anterior sigue igual.
- **Regresión:** `tst_compatfixtures`, `tst_streamrandom`, `tst_framelen`, `tst_streamcount`, `tst_packetlistcount` y `tst_myservice` pasan sin cambios. En `compatfixtures.h` solo se amplía `compatFieldsAfterFixtures()` y se añade `compatEnumValuesAfterFixtures()` (`OstProto.StreamCore.e_fl_list`, `OstProto.VariableField.kList`).
- **Rendimiento:** `tst_txbench`, antes y después, en msvc-release: la construcción de la lista de paquetes no empeora más del 5 % en los casos sin funciones nuevas.
- **Windows y Linux:** ctest completo en las cinco configuraciones.

## Orden de trabajo
Un solo commit, en dos entregas del implementador, cada una revisada:
1. `protocol.proto`, `streamrandom.h`, generación, capacidades, `prepare()` y los fixtures, con sus tests.
2. Escenario, CLI, GUI, exportador y documentación, con sus tests.

## Criterios de aceptación
- [x] Los tests nuevos se vieron fallar antes de implementar y pasan después (con las excepciones del informe)
- [x] `seededFramesGolden` da la misma constante en Windows y en Linux
- [x] Un stream sin campos nuevos se serializa y se construye igual que antes
- [x] Ningún cliente nuestro ni drone envían un stream con una función que no entienden
- [x] `tst_txbench` dentro del margen, con los números en el informe
- [x] No se modificó ningún archivo fuera del alcance
- [x] Comandos de test exactos y resultados reales en el informe

## Informe
### Comandos y resultados
- **Rojo:** `powershell.exe -NoProfile -ExecutionPolicy Bypass -File out/ost404b/dev.ps1 <tests>` (compila en msvc-release y ejecuta).
  - Entrega 1, sin implementar: `tst_generation` cae con una división por cero en `zeroCountDoesNotDivide`, `tst_enginecapabilities` cae al leer fuera de `kLengthModes`, y `tst_pcapbackend` da 3 fallos. Las caídas taparon varios tests; Opus los vio fallar después, con el código estropeado a propósito (6 y 7 fallos).
  - Entrega 2: `tst_scenario` 20 fallos, `tst_cli` 2, `tst_streamdialog` 6.
  - Con la semilla del escenario sin aplicar, a propósito, `tst_cli` da 2 fallos: `runScenarioSeedsStreams` y `runValidatesBeforeTouchingPort`.
- **Verde:** ctest 52/52 en msvc-release, msvc-debug, linux-release, linux-clang-release y linux-asan, con 0 informes de ASan y UBSan.
- **`seededFramesGolden`:** `891a5ad6…1192a` en las cinco.
- **Sin ver fallar:** las filas de `editorUnknownFeatures` que dan falso, la parte del exportador que sí escribe y las filas de TCP e ICMP de `seededChecksumsAreRight`, añadidas en la revisión.

### Rendimiento (`tst_txbench updatePacketList`, mediana de tres ejecuciones alternas, ms)
| Caso | Antes | Después |
|---|---|---|
| secuencial, 1 stream de 1000 paquetes, longitud fija | 0,21 | 0,21 |
| secuencial, 1 stream de 1000 paquetes, longitud aleatoria | 210 | 207 |
| secuencial, 10 000 streams de 10 paquetes | 2175 | 2147 |
| intercalado, 1000 streams a 10 pps | 303 | 289 |

La comprobación de `prepare()` cuesta unos 40 ms por arranque con 10 000 streams.

### Desviaciones aceptadas
- `pcapCapabilities()` está en `common/enginecapabilities`: `PcapBackend::capabilities()` parte de ella y añade lo del equipo.
- `refusedStreams()` no filtra la salida de `validateStreams()`: 100 longitudes fuera de rango llenaban el tope y ocultaban un stream con semilla.
- `prepare()` comprueba en cada arranque, también con la lista ya construida: la RPC `build` no pasa por el backend.
- `compatfixtures.h` tiene además `compatRepeatedFieldsAfterFixtures()`: el test de los campos opcionales no admite repetidos.
- El test del exportador a Python está en `tst_streamdialog`, que ya enlaza `ostprotogui`.

### Límites conocidos
- No se abrió la GUI: el aviso de Apply y el del editor no tienen test automático, solo sus textos y la función que decide.
- `run --streams` se niega ahora ante cualquier función que el puerto no anuncie, no solo las nuevas. Antes drone se la saltaba.
- La RPC `build` responde sin error con un stream rechazado: quien se niega es el arranque.
- Un `Math.random` de un script de usuario no sigue la semilla.
- El exportador a Python no detecta un `length_list` o un `list_values` que sobren en un modo que no los usa, ni un `repeat` escrito a 1: solo se puede llegar a eso escribiendo el archivo a mano, y el script falla al ejecutarlo.
- **Seguimiento:** 18 divisiones por un `count` de 0 en `arp`, `ip4`, `ip6` y `mac`, ya en 1.3.0.

## Riesgos y rollback
- **Cambiar sin querer las tramas de hoy:** lo vigilan `noSeedKeepsTodaysBehaviour` y los tests de regresión, sin tocar.
- **Apply bloqueado por error en la GUI:** solo cuentan funciones que el puerto no anuncia; las longitudes no bloquean.
- **El aviso y el `QMessageBox` de Apply dentro de `PortGroup`** no tienen test automático (la clase usa la ventana principal): se prueban las funciones puras y se dice en el informe.
- **Rollback:** revertir el commit. Los números de campo 18-20 y 8-9 quedan quemados si ya se guardó algún archivo con ellos.

## Cambios respecto al plan
- **`run --streams` sale con 2 (`invalid_streams`), no con 4:** es un documento que el puerto no puede enviar, como `invalid_scenario` en OST-404a. El 4 queda para lo que rechaza drone.
- **Otras sales:** las del plan (`0x100 + n`, `0x200 + id de protocolo`) daban el mismo valor al origen y al destino IPv4, y a dos capas iguales.
- **La semilla de cada stream depende también del puerto,** no solo del `stream_id`.
- **drone también se niega** (`prepare()`), no solo los clientes.
- **El exportador a Python se niega** en vez de escribir un script que falla.
- **Un stream con solo semilla se puede editar:** el diálogo no la pierde.
- **`count` 0 en un modificador** deja de tumbar a drone.

## Aprobaciones
- Revisión de Opus: hecha (`qt-cpp-review` con su linter y `ecc:security-review`, en línea). Sin fallos que bloqueen. Cambiado en la revisión:
  - el aviso de Apply dice qué puede hacer el usuario;
  - el error del exportador nombra el stream por su posición, como la GUI;
  - `seededChecksumsAreRight` cubre también TCP e ICMP.
- Aprobación del usuario: aprobada el 2026-12-23 («Sí, apruébalo»), para implementarlo y hacer el commit en local. No cubre push, dependencias nuevas ni pruebas en vivo.
