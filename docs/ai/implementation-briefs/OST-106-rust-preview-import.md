# Brief de implementación — OST-106: importación Preview con el lector Rust, comparación con el importador actual y aviso D38

- **Plan:** `docs/superpowers/plans/2026-12-10-ostinato-next-fase2-rust-capture.md`, tarea OST-106 (backlog CAP-014 en parte; F-06; D38).
- **Riesgo (§34.7):** medio. Toca el camino de importación de la GUI, pero el importador actual sigue siendo el de por defecto y la ruta Rust solo se usa si el usuario la marca.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase2`, rama `worktree-next-fase2`, base `b1ceb2b`.

## Objetivo

Con la casilla "Read with the Rust importer (Preview)" marcada en el diálogo de importación PCAP, `PcapFileFormat::open()` importa PCAP, PCAPNG y gzip a través de `RustCaptureReader` (OST-105), sin `tshark` ni `gzip`. Crea los mismos streams que la ruta directa del importador actual, con sus mismas reglas.

Además:
- **Comparación opcional:** con "Compare with the current importer" marcada, la importación se repite con el importador actual y se informa de los streams que difieren.
- **Aviso D38:** tras abrir cualquier archivo de streams, se registra en Logs el aviso de tramas que drone corta.
- **Medida:** los 14 tests de `tst_pcapimport` pasan con los dos importadores (28 casos), y el corpus tiene referencias Rust con cada diferencia respecto del importador actual explicada.

## Comportamiento actual (evidencia del scout y de Opus)

**Clase y opciones.**
- `common/pcapfileformat.h:28-39`: `PcapImportOptionsDialog : public QDialog, public Ui::PcapFileImport`, sin `Q_OBJECT`, con `QVariantMap *options_`.
- `:42-96`: `PcapFileFormat`, con `kMaxImportSnapLen = 262144` (`:63`) y `setImportOptions()` (`:69`).
- Las opciones son claves literales `"ViaPdml"`, `"DoDiff"` y `"RecalculateCksums"`. El constructor (`pcapfileformat.cpp:77-81`) pone `ViaPdml` y `DoDiff` a `true`.
- `openOptionsDialog()` (`:780-783`) devuelve `new PcapImportOptionsDialog(&importOptions_)`, del singleton `pcapFileFormat` (`:43`).

**Diálogo.**
- Constructor en `pcapfileformat.cpp:45-62`: lee las opciones en `viaPdml`, `recalculateCksums` y `doDiff`.
- `accept()` en `:68-75`: escribe las tres y llama a `QDialog::accept()`.
- `common/pcapfileimport.ui`, una rejilla:
  - fila 0: `viaPdml`, "Intelligent Import (via PDML)";
  - filas 1-2: `indentSpacing` (16×16, rowspan 2), `recalculateCksums` y `doDiff`, desactivadas;
  - fila 3: `buttonBox` (Ok y Cancel).
- Conexiones del `.ui`: `viaPdml toggled` → `setEnabled`/`setChecked` de las dos de abajo (`ui:122-169`). No hay `toolTip`.

**`open()`, `pcapfileformat.cpp:92-605`.**
- gzip con un proceso externo: `:120-156`.
- Conversión con tshark si la magia no es PCAP: `:196-221`.
- Versión 2.4: `:236-238`. Ethernet: `:240-244`, que falla aunque no haya paquetes.
- Ruta PDML: `:252-304`. DoDiff: `:306-483`.
- **Ruta directa (`:486-545`):**
  - `emit status("Reading Packets...")` y `emit target(100)`; `pktCount = 1`.
  - Por cada paquete: un stream HexDump con `set_content(pktBuf.data(), inclLen)`, `pad_until_end=false`, `stream_id = pktCount`, `is_enabled`, `frame_len = inclLen + 4` y `num_packets = 1`.
  - Tasa: `xsec = tsSec·kXsecsInSec + tsUsec`; si `pktCount != 1 && delta > 0`, entonces `packets_per_sec = kXsecsInSec / delta`. Después, `prevStream->mutable_control()->CopyFrom(stream->control())`.
  - Progreso y cancelación: `emit progress(byteCount*100/byteTotal)` y `if (stop_) goto _user_cancel`.
  - `_user_cancel` devuelve `true` con los streams hechos (`:547-549`).
- **Textos de error (`:554-598`):**
  - `"%1 has non-ethernet encapsulation (%2) which is not supported - Sorry!"`, con el nombre del archivo sin ruta;
  - `"%1 is in PCAP version %2.%3 format which is not supported - Sorry!"`, con la ruta completa;
  - `"%1 is not a valid PCAP file"` y `"%1 is too short"`;
  - `"%1: packet %2: %3"`, sin ruta, con el paquete contado desde 1;
  - `"%1: packet %2: captured length %3 exceeds the snapshot length %4"`;
  - `"Unable to read magic from %1"` y `"Unable to open file: %1"`.

**Hilo y llamada desde la GUI.**
- `common/streamfileformat.h`: es un `QThread`, con las señales `status(QString)`, `target(int)` y `progress(int)`, el slot `cancel()` (`stop_ = true`) y `run()`, que llama a `open()`.
- `client/port.cpp:598-687` (`Port::openStreams`):
  1. muestra el diálogo de opciones (`:611-618`) y un `QProgressDialog` conectado a esas señales (`:620-631`);
  2. llama a `openAsync()` y espera (`:633-637`);
  3. sale con fallo si `!result()` (`:640-641`);
  4. crea los streams (`:664-674`) y llama a `setDirty(true)` (`:675`).
- `port.cpp` no llama hoy a `logWarn`. Esa función está en `client/log.h:52` y los ids en `client/port.h:50-51`.
- `client/streamswidget.cpp:443-457` decide el icono: con `ret == true` y error no vacío sale un Warning; con `false`, Critical. Corta el texto por `"\n\n\n\n"` en texto y detalle.

**Aviso de tramas cortadas.** `client/framecutwarning.h:60-61` define `frameCutWarning(const RepeatedPtrField<OstProto::Stream>&)`, que devuelve un texto vacío si drone no corta ninguna trama. Hoy solo se llama al abrir una sesión (`client/portgroup.cpp:1280`).

**Tests y corpus.**
- `tests/tst_pcapimport.cpp`: 14 tests. `importFile()` (`:110-116`) pone `{ViaPdml:false, DoDiff:false}`. Sus aserciones de error buscan las subcadenas "too short", "Truncated packet header", "Truncated packet data", "snapshot length", "maximum" y "105".
- `tests/tst_capturecorpus.cpp`:
  - `legacyMatchesReference`: compara `"tools <t>\n" + dumpImport(...)` con `tests/corpus/legacy/<archivo>.txt`;
  - salta la fila si falta la herramienta;
  - escribe las referencias con `OST_CORPUS_WRITE_REFERENCES=1`.
- `tests/corpusdump.h:43-73`: `errorKind()` por subcadenas, gana la primera. "gzip" equivale a `tool-missing`.
- **Rust (OST-105, `a212c69`):** `RustCaptureReader::open()` lee la cabecera y devuelve `false` con el error si es mala (`tests/tst_rustcapturereader.cpp:notACapture`). `Error::packetIndex` es el número de paquetes válidos antes del error. El primer lote trae la interfaz, también en una captura vacía (`tests/corpus/pcap-empty.pcap.expect`).
- **Protobuf:** `ostproto` enlaza `protobuf::libprotobuf` completo (`common/CMakeLists.txt:123-124`). Nada usa hoy `MessageDifferencer`.

**Diferencias previstas entre los dos importadores** (`.expect` frente a `tests/corpus/legacy/`; las 24 PCAP clásicas coinciden):

| Captura | Actual | Rust (previsto) | Motivo |
|---|---|---|---|
| `bad-crc.pcap.gz`, `trunc.pcap.gz` | ok, 3 streams | fallo `CorruptCompressed` | E5: `gzip -d -c` deja la salida parcial y el error no se mira |
| `pcapng-not-a-capture.pcapng` | fallo `too-short` | fallo `not-capture` | E1 |
| `pcapng-bad-block-length`, `pcapng-trunc-block`, `pcapng-unknown-interface` | ok, 1 stream | fallo | E2: tshark tolera el bloque roto |
| `pcapng-unknown-blocks.pcapng` | ok, 1 stream | ok, 2 streams | E2: tshark pierde un paquete; se confirma en la revisión |
| `pcapng-linktype-105-unused`, `pcapng-linktype-105-used` | fallo `too-short` | ok, 3 streams / fallo `link-type` | E4 |
| `pcapng-spb.pcapng` | ok, `pps=none` en el SPB | por confirmar | E3, si difiere |

## Comportamiento deseado

### 1. `common/capture/capturetiming.h` (nuevo, solo cabecera)

```cpp
// Packets per second from one packet to the next, as the current importer
// (pcapfileformat.cpp:519-530): none unless both packets have a timestamp and
// the delta is positive. The delta is taken in nanoseconds (64 bits, checked:
// an overflow gives none), so 1e9/Δns equals 1e6/Δµs of the current importer.
inline std::optional<double> packetRate(const OstCapture::PacketMeta &from,
                                        const OstCapture::PacketMeta &to);
// F-06: the rule of the current importer, captured length plus the 4-byte FCS
constexpr quint32 importedFrameLen(quint32 capturedLen) { return capturedLen + 4; }
```

- Δns = (to.seconds − from.seconds)·10⁹ + (to.nanos − from.nanos), con `qMulOverflow` y `qAddOverflow`.
- **Resultado:** `1e9 / double(Δns)`, en una sola división.
- **F-06 en un solo sitio:** `pcapfileformat.cpp:515` pasa a usar `importedFrameLen(pktHdr.inclLen)`. El comportamiento es el mismo.

### 2. `common/capture/captureimport.{h,cpp}` (nuevos): el importador Rust

```cpp
namespace OstCapture {
constexpr quint32 kImportBatchPackets = 1024;
constexpr quint32 kImportBatchBytes = 4 * 1024 * 1024;
// Reads fileName with RustCaptureReader into one HexDump stream per packet,
// with the rules of the direct path of PcapFileFormat::open(). False, with the
// reason in error, on failure. *stop is read after every packet: when set, the
// import ends and returns true with the streams built so far. progress(percent)
// is called once per batch that brought packets, after converting it.
bool importCapture(const QString &fileName, const OpenOptions &options,
                   OstProto::StreamConfigList &streams, QString &error,
                   const bool *stop, const std::function<void(int)> &progress);
}
```

**Streams.** Son los de `pcapfileformat.cpp:503-533`, campo a campo:
- el protocolo con `protocol_id` `kHexDumpFieldNumber`, `set_content(data + dataOffset, capturedLen)` y `pad_until_end=false`;
- `stream_id` desde 1, seguido a través de los lotes;
- `is_enabled`, `frame_len = importedFrameLen(capturedLen)` y `num_packets = 1`;
- `packets_per_sec = packetRate(anterior, actual)` si hay tasa;
- luego `prevStream->mutable_control()->CopyFrom(stream->control())`, con el paquete y el stream anteriores guardados entre lotes. El efecto es el del importador actual: el stream k (k < n) lleva la tasa de k a k+1, el último la de n−1 a n, y uno solo no lleva.

**Validación en la frontera.** Si `dataOffset + capturedLen` (en 64 bits) supera `data.size()`, la importación falla con `"%1: internal error in the capture data"`. El lector está fuzzeado, pero el adaptador no confía en él.

**Linktype.**
- **PCAP clásico** (`info().format == Format::Pcap`): la interfaz sintética llega en el primer lote. Si su `linkType != 1`, falla antes de convertir ningún paquete, también sin paquetes, con el texto del importador actual: `"%1 has non-ethernet encapsulation (%2) which is not supported - Sorry!"`, con `QFileInfo(fileName).fileName()` y el `linkType` crudo, bits de FCS incluidos.
- **PCAPNG:** se guardan las interfaces por (sección, id). Un paquete de una interfaz con `linkType != 1` hace fallar la importación con `"%1: packet %2 has link type %3, which is not supported (only Ethernet, 1)"` (nombre sin ruta, paquete `index + 1`). Una interfaz sin paquetes no hace fallar nada.
- El linktype de PCAP se comprueba antes que el estado del lote, como el importador actual, que lo hace antes de leer paquetes.

**Textos de error.**
- Si `RustCaptureReader::open()` devuelve `false`, según el código:

  | Código | Texto |
  |---|---|
  | `Io` | `"Unable to open file: %1"` (ruta completa) |
  | `NoMagic` | `"Unable to read magic from %1"` |
  | `TruncatedFileHeader` | `"%1 is too short"` |
  | `NotACapture` | `"%1 is not a valid PCAP or PCAPNG file"` |
  | `UnsupportedVersion` | `"%1 is in %2 version %3.%4 format which is not supported - Sorry!"`, con `%2` = `PCAP` o `PCAPNG` según `info().format`, y la versión de `info()` |
  | otro | `"%1: %2"` (ruta completa, `message`) |

- Un lote `Failed` da `"%1: packet %2: %3"`: nombre sin ruta, `packetIndex + 1` y `message`. Con eso coinciden, letra a letra, los errores de paquete del importador actual: "Truncated packet header", "Truncated packet data (X of Y bytes)", "Captured length X exceeds the maximum of N bytes" y "captured length X exceeds the snapshot length Y".

**Progreso.** `progress(int(fileOffset * 100 / fileSize))`, o 0 si `fileSize` es 0, con `fileSize` de `info()`. Cada llamada a `progress` va seguida de una consulta de `*stop`.

**Opciones y lotes.** `OpenOptions` por defecto (`maxPacketBytes = 262144` = `kMaxImportSnapLen`, 4 GiB descomprimidos); lotes de `kImportBatchPackets` y `kImportBatchBytes`.

### 3. `common/capture/streamlistdiff.{h,cpp}` (nuevos)

```cpp
struct StreamListDiff { int compared = 0; int differing = 0; QString details; };
// Stream by stream, by position, with MessageDifferencer (doubles compared
// exactly). compared is the larger of the two counts; a stream that only one
// list has counts as differing. details: one line per differing stream,
// "stream <n>: <differences>", for the first 50, then "... and N more".
StreamListDiff compareStreamLists(const OstProto::StreamConfigList &rust,
                                  const OstProto::StreamConfigList &legacy);
```

- Las diferencias salen de `MessageDifferencer::ReportDifferencesToString`, con los saltos de línea cambiados por `"; "`. `n` cuenta desde 1.
- La cabecera es `<google/protobuf/util/message_differencer.h>`, que va en `libprotobuf`, ya enlazado: no hay dependencia nueva.

### 4. `common/pcapfileformat.{h,cpp}`

**Opciones nuevas.** `"RustPreview"` y `"CompareWithLegacy"`, las dos `false` en el constructor (`:77-81`).

**Rama nueva al principio de `open()`.** Va antes de abrir el archivo, en un método privado `bool openWithRust(const QString &fileName, OstProto::StreamConfigList &streams, QString &error)`. Se toma si `RustPreview && !ViaPdml`. Con `ViaPdml`, la ruta es la de siempre aunque `RustPreview` esté marcada.
1. `emit status(tr("Reading packets (Rust Preview)..."))` y `emit target(100)`.
2. `importCapture(fileName, OpenOptions(), streams, error, &stop_, [this](int p) { emit progress(p); })`.
3. **Comparación.** Solo si la importación fue bien, sin cancelar (`!stop_`) y con `CompareWithLegacy`:
   - `emit status(tr("Comparing with the current importer..."))`;
   - un `PcapFileFormat` local con `setImportOptions({{"ViaPdml", false}, {"DoDiff", false}, {"RustPreview", false}})` y `open()` síncrono en el mismo hilo;
   - si el importador actual falla, `error.append(tr("<p>The current importer could not read this file: %1</p>").arg(legacyError))`;
   - si no falla y `differing > 0`, `error.append(tr("<p>The Rust importer (Preview) and the current importer differ in %1 of %2 streams.</p>").arg(differing).arg(compared) + "\n\n\n\n" + details)`;
   - el resultado sigue siendo `true`, así que la GUI lo enseña como Warning.
4. `fd_` y `save()` no se tocan.

**Diálogo (`PcapImportOptionsDialog`).**
- `common/pcapfileimport.ui`:
  - fila 3: `rustPreview` (`QCheckBox`, colspan 2), texto "Read with the Rust importer (Preview)", toolTip "Reads PCAP, PCAPNG and gzip files without tshark or gzip. The current importer stays the default.";
  - fila 4: un `indentSpacing2` como `indentSpacing` y `compareWithLegacy` (`QCheckBox`), texto "Compare with the current importer", toolTip "After the import, reads the file again with the current importer and reports the streams that differ.";
  - fila 5: `buttonBox`;
  - el orden de tabulación sigue la posición.
- **Estados.** Se fijan en el constructor con `connect` a lambdas, porque la clase no tiene `Q_OBJECT`, y una vez al final con las opciones leídas:
  - con `viaPdml` marcada, `rustPreview` y `compareWithLegacy` quedan desmarcadas y desactivadas;
  - con `viaPdml` desmarcada, `rustPreview` se activa sin marcarse;
  - `compareWithLegacy` solo está activa con `rustPreview` marcada y activa; al desmarcar `rustPreview`, se desmarca.
- El constructor lee `RustPreview` y `CompareWithLegacy` con `false` por defecto. `accept()` las escribe.
- Las conexiones del `.ui` que ya hay no cambian.

### 5. D38 (`client/port.cpp`)

En `Port::openStreams()`, tras `setDirty(true)`, sigue `const QString cut = frameCutWarning(streams.stream()); if (!cut.isEmpty()) logWarn(mPortGroupId, mPortId, cut);`, con los includes `framecutwarning.h` y `log.h`.

Vale para cualquier archivo de streams: `.ostm`, PCAP o PDML. Con cancelación o fallo no hay aviso.

### 6. Corpus (`tests/corpusdump.h`, `tests/corpus/`)

**`errorKind()`.** Se añaden tres entradas antes de `"gzip"`, porque el texto de Rust contiene "gzip":
- `"Corrupt gzip data"` → `corrupt-compressed`;
- `"Decompressed data exceeds"` → `decompressed-limit`;
- `"Out of memory"` → `out-of-memory`.

Los textos del importador actual no contienen ninguna, así que `tests/corpus/legacy/` no cambia.

**Referencias Rust.** `tests/corpus/rust/<archivo>.txt` = `dumpImport(ok, error, streams)` de la ruta Rust (`{ViaPdml:false, DoDiff:false, RustPreview:true}`), sin línea `tools`. Se escriben con `OST_CORPUS_WRITE_REFERENCES=1`, como las legacy.

**`tests/corpus/expected-differences.txt`.**
- Formato: una línea por captura, `<archivo> <E1..E6> <motivo en inglés>`, con comentarios `#`.
- Categorías del plan:
  - E1: magia desconocida (el actual prueba tshark);
  - E2: PCAPNG (el actual necesita tshark, que tolera o pierde bloques);
  - E3: SPB sin timestamp;
  - E4: PCAPNG con varios linktypes;
  - E5: gzip (el actual usa `gzip` externo sin mirar su resultado);
  - E6: texto de error con distinta categoría.
- Cualquier otra diferencia es un FAIL: se corrige el importador Rust o se explica antes de añadirla.

### 7. `docs/next/DEPENDENCIES.md`

En las filas de `cxx`, `flate2`, `miniz_oxide`, `adler2`, `simd-adler32`, `crc32fast` y `cfg-if`, "in `ostprotogui` (static); in `ostinato.exe` once the importer uses it (OST-106); never in `drone.exe`" pasa a "static, in `ostinato.exe` (Rust Preview import); never in `drone.exe`".

## Alcance permitido

- **Nuevos:**
  - `common/capture/capturetiming.h`, `common/capture/captureimport.{h,cpp}` y `common/capture/streamlistdiff.{h,cpp}`;
  - `tests/tst_captureimport.cpp` y `tests/tst_pcapimportoptions.cpp`;
  - `tests/corpus/rust/*.txt` (44) y `tests/corpus/expected-differences.txt`.
- **Modificados:**
  - `common/pcapfileformat.{h,cpp}`, `common/pcapfileimport.ui` y `common/CMakeLists.txt` (fuentes nuevas en `ostprotogui`);
  - `client/port.cpp`;
  - `tests/tst_pcapimport.cpp`, `tests/tst_capturecorpus.cpp`, `tests/corpusdump.h` y `tests/CMakeLists.txt`;
  - `docs/next/DEPENDENCIES.md`;
  - este brief: solo la línea de estado.

## Fuera de alcance

- `rust/`, `cmake/OstRust.cmake`, `common/capture/rustcapturereader.*` y `capturetypes.h`: el contrato v1 no cambia.
- **Rutas PDML y DoDiff, y el tratamiento de fallos de tshark:** hoy un fallo de tshark en PDML acaba en la ruta directa con un Warning (`pcapfileformat.cpp:260-283`). No cambia. Es Fase 2b.
- **Otros cambios que no se hacen:**
  - que Rust sea el importador por defecto;
  - filtros `*.pcapng` en el diálogo de abrir;
  - un límite al número de streams;
  - cancelar la comparación (el `PcapFileFormat` local no recibe `cancel()`).
- **Lo que hace OST-107:**
  - `docs/next/sbom/ostinato.spdx.json` (ver la desviación 5);
  - README, CLAUDE.md y el resto de `docs/next/`.
- No se toca `out/ostinato-windows` ni nada fuera del worktree.

## Interfaces y compatibilidad

- **C++/Qt:**
  - `PcapFileFormat` gana dos opciones con valor por defecto `false`; sin ellas, el comportamiento es idéntico al de hoy;
  - `PcapImportOptionsDialog` gana dos casillas;
  - `Port::openStreams()` solo añade un `logWarn`.
- **Protobuf:** sin cambios en los `.proto`. Los streams Rust tienen los mismos campos que los actuales.
- **Sesiones y PCAP:** `save()` y el formato de sesión no cambian.
- **Windows y Linux:** `ostinato.exe` contiene desde ahora el código Rust (staticlib `ost_ffi`). `drone.exe` sigue sin él, porque no enlaza `ostprotogui`.
- **Compatibilidad hacia atrás:** las opciones nuevas solo existen en memoria (el diálogo no persiste en `QSettings`).

## Dependencias y licencia

- **Nada nuevo:** `MessageDifferencer` está en `libprotobuf` 3.21.12, ya enlazado (BSD-3-Clause, ya en el SBOM). Las crates Rust son las de OST-105.
- **Sin descargas.**

## Tests

Test primero: el rojo real de cada test nuevo va en el informe.

### `tests/tst_captureimport.cpp` (nuevo, `QTEST_GUILESS_MAIN`)

Fixtures en `QTemporaryDir`, con un escritor PCAP mínimo propio (como `tst_pcapimport.cpp:77-108`), más el corpus (`OST_CORPUS_DIR`).

**`rateFollowsLegacyRule_data`** — `QCOMPARE(packetRate(a, b), expected)` por fila:

| Fila | De | A | Tasa |
|---|---|---|---|
| `usec` | 1 s | 1,001 s | 1000.0 |
| `nsec` | 0 | 500 µs | 2000.0 |
| `equal` | t | t | `std::nullopt` |
| `decreasing` | 10 s | 5 s | `std::nullopt` |
| `missing` | sin timestamp | 1 s | `std::nullopt` |
| `cross-interface` | (1 s, 999 999 999 ns) | (2 s, 0 ns) | 1e9 |
| `overflow` | (INT64_MIN/10⁹ s, 0) | (INT64_MAX/10⁹ s, 0) | `std::nullopt` |

**Resto de tests:**
- **`frameLenAddsFcs`:** `importedFrameLen(0) == 4`, `(60) == 64` y `(262144) == 262148`.
- **Tasas por stream:**
  - `lastStreamKeepsPreviousRate`: los tiempos 0, 1 ms y 3 ms dan las tasas `[1000, 500, 500]`;
  - `singlePacketHasNoRate`: `!control().has_packets_per_sec()`.
- **`cancelStopsBetweenBatches`:** un PCAP de 5000 paquetes; el progreso pone `stop = true` en su primera llamada. Resultado: `true`, 1024 streams e ids de 1 a 1024.
- **Linktype:**
  - `nonEthernetLinkTypeFails`: `pcapng-linktype-105-used.pcapng` da `false`, y el error es `"pcapng-linktype-105-used.pcapng: packet 2 has link type 105, which is not supported (only Ethernet, 1)"`;
  - `nonEthernetInterfaceWithoutPacketsIsFine`: `pcapng-linktype-105-unused.pcapng` da `true` y 3 streams;
  - `pcapNonEthernetFailsWithoutPackets`: un PCAP clásico con linktype 105 y sin paquetes da `false`, y el error contiene `"non-ethernet encapsulation (105)"`.
- **`progressOncePerBatch`:** un PCAP de 3000 paquetes de 60 bytes da 3 llamadas a `progress`, con valores que no decrecen y el último 100.
- **`errorTextsFollowLegacy_data`** (capturas del corpus y una ruta inexistente):

  | Entrada | El error empieza por o contiene |
  |---|---|
  | ruta inexistente | `"Unable to open file: "` |
  | `pcap-1-byte.pcap` | `"Unable to read magic from "` |
  | `pcap-2-bytes.pcap` | `"is too short"` |
  | `pcapng-not-a-capture.pcapng` | `"is not a valid PCAP or PCAPNG file"` |
  | `pcap-version-2-3.pcap` | `"is in PCAP version 2.3 format"` |
  | `pcap-trunc-packet-data.pcap` | igual a `"pcap-trunc-packet-data.pcap: packet 2: Truncated packet data (…)"`, con los números que da el archivo |
  | `pcap-incl-above-snaplen.pcap` | `": packet 2: captured length "` y `"exceeds the snapshot length"` |

- **Comparación de listas:**
  - `diffFindsChangedContent`: con un byte cambiado en el stream 3, `differing == 1` y `details.contains("stream 3")`; con listas iguales, `differing == 0`;
  - `diffCountsMissingStreams`: con 3 streams frente a 2, `compared == 3` y `differing == 1`.
- **Comparación desde `PcapFileFormat`:**
  - `compareWithLegacyIsQuietWhenEqual`: `pcap-le-usec.pcap` con `RustPreview` y `CompareWithLegacy` da `true`, 3 streams y `error` vacío;
  - `compareWithLegacyReportsLegacyFailure`: `pcapng-le-single.pcapng` con las dos opciones y sin rutas de herramientas (`OstProtoLib`, vacías por defecto) da `true`, 3 streams, y un `error` que contiene `"The current importer could not read this file"`.
- **`pdmlWinsOverRust`:** `pcap-le-usec.pcap` con `{ViaPdml:true, RustPreview:true}` y sin tshark no entra en la rama Rust: el `error` contiene el texto de tshark de la ruta PDML (`"Unable to start tshark"` o lo que dé esa ruta), y no "Rust".

### `tests/tst_pcapimportoptions.cpp` (nuevo)

`QTEST_MAIN` con `qputenv("QT_QPA_PLATFORM", "offscreen")` si no está, como `tests/tst_statuscolor.cpp:137-138`, y un `PcapImportOptionsDialog` sobre un `QVariantMap` local.
- `rustPreviewOffByDefault`: `{ViaPdml:true}` deja `rustPreview` desmarcada y desactivada, y `compareWithLegacy` desactivada.
- `uncheckingPdmlEnablesRust`: con `viaPdml` desmarcada, `rustPreview` queda activa y desmarcada, y `compareWithLegacy` desactivada.
- `pdmlDisablesRust`: con `rustPreview` y `compareWithLegacy` marcadas, marcar `viaPdml` las deja desmarcadas y desactivadas.
- `uncheckingRustDisablesCompare`: al desmarcar `rustPreview`, `compareWithLegacy` queda desmarcada y desactivada.
- `acceptStoresOptions`: `viaPdml` desmarcada, y `rustPreview` y `compareWithLegacy` marcadas. Tras `accept()`, el mapa tiene `RustPreview == true`, `CompareWithLegacy == true` y `ViaPdml == false`.

### `tests/tst_pcapimport.cpp`

- `initTestCase_data()` con `QTest::addColumn<bool>("rustPreview")` y las filas `legacy` (false) y `rust` (true).
- `importFile()` pone `{ViaPdml:false, DoDiff:false, RustPreview: QFETCH_GLOBAL}`.
- **Las aserciones de los 14 tests no cambian:** son 28 casos. Si uno falla con `rust`, se corrige el importador, no el test.

### `tests/tst_capturecorpus.cpp`

- **`rustMatchesReference_data/rustMatchesReference`:**
  - una fila por captura;
  - compara con `tests/corpus/rust/<archivo>.txt`;
  - sin `QSKIP` (no necesita herramientas);
  - escribe con `OST_CORPUS_WRITE_REFERENCES=1`.
- **`referencesAgree_data/referencesAgree`:** una fila por captura. Compara la referencia legacy sin su primera línea (`tools`) con la Rust:
  - si son iguales, la captura no debe estar en `expected-differences.txt` (una entrada que ya no difiere es un error);
  - si difieren, debe estar, con una categoría E1..E6;
  - además, toda línea de `expected-differences.txt` nombra una captura existente.

### Cuenta

`ctest`: 40 tests (38 + `tst_captureimport` + `tst_pcapimportoptions`).

## Comandos

### Windows (PowerShell, en el worktree)

```powershell
& 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\Tools\Launch-VsDevShell.ps1' -Arch amd64 -HostArch amd64 -SkipAutomaticLocation
$env:PATH = "C:\Qt\6.12.1\msvc2022_64\bin;$env:USERPROFILE\.cargo\bin;$env:PATH"
cmake --preset msvc-release; cmake --build --preset msvc-release; ctest --preset msvc-release
cmake --preset msvc-debug;   cmake --build --preset msvc-debug;   ctest --preset msvc-debug
```

- **Referencias Rust:** `$env:OST_CORPUS_WRITE_REFERENCES = "1"; ctest --preset msvc-release -R tst_capturecorpus; Remove-Item Env:\OST_CORPUS_WRITE_REFERENCES`. Después, `git status --short tests/corpus/legacy` debe salir vacío, y `ctest -R tst_capturecorpus` sin la variable, verde.
- **Casos de `tst_pcapimport`:** se ejecuta a mano (`out/build/msvc-release/tst_pcapimport.exe`), con la línea `Totals` en el informe.
- **Debug:** el log no tiene `LNK2038` ni `LNK4098`.

### WSL

`linux-release`, `linux-clang-release` y `linux-asan`: configure, build y `ctest`, 40 de 40 cada una.

Las filas legacy de PCAPNG y gzip pueden saltarse si faltan tshark o gzip en WSL. Las Rust no se saltan.

### Comprobaciones del binario (Python, desde Windows)

- `ostinato.exe`, del build y del instalado: contiene la cadena `internal error in the capture library`, la prueba de que enlaza Rust.
- `drone.exe`: no contiene ni esa cadena ni `ost_ffi`.
- Instalación: `cmake --install out/build/msvc-release --prefix out/release-dist/ost106-check`.

## Criterios de aceptación

- [ ] **Pruebas de la ruta Rust:**
  - [ ] `tst_pcapimport`: 28 casos en PASS, con las aserciones sin cambiar;
  - [ ] `tst_captureimport` y `tst_pcapimportoptions` en PASS;
  - [ ] `tst_capturecorpus` con `rustMatchesReference` y `referencesAgree` en PASS.
- [ ] **Corpus:**
  - [ ] cada diferencia de `expected-differences.txt` es de E1 a E6 y tiene su motivo;
  - [ ] `tests/corpus/legacy/` no cambia.
- [ ] **Importador actual intacto:** con las opciones por defecto, sus resultados no cambian (filas `legacy` y `legacyMatchesReference`).
- [ ] **ctest 40 de 40** en `msvc-release`, `msvc-debug`, `linux-release`, `linux-clang-release` y `linux-asan`, sin `LNK2038` ni `LNK4098`.
- [ ] **Binarios:** `ostinato.exe` contiene el código Rust y `drone.exe` no.
- [ ] **Alcance y entrega:**
  - [ ] ningún archivo fuera del alcance;
  - [ ] `git diff --check` limpio;
  - [ ] el informe trae los comandos exactos y sus resultados reales.

## Riesgos y rollback

**Riesgos:**
- **Tasas que difieren en el último bit:** mismo cociente racional y una sola división IEEE. Lo cubren los 28 casos y `referencesAgree`.
- **Enlace:** `ostinato.exe` enlaza ahora el staticlib de Rust por primera vez, con riesgo de símbolos o CRT en Debug. Lo cubren los builds Debug y Release y las tres configuraciones de Linux, ASan incluido.
- **Un `PcapFileFormat` local dentro del hilo de trabajo,** para la comparación. Es un `QThread` que nunca se arranca: solo se llama a su `open()`.
- **`stop_` es un `bool` que escribe el hilo de la GUI y lee el de trabajo.** Es el patrón que ya existe; se anota para la Fase 2b.

**Rollback:** `git revert` del commit. Las opciones nuevas solo existen en memoria, así que no queda estado guardado.

## Rust y FFI

- No cambian las crates, el `Cargo.lock`, el bridge ni `unsafe`. Lo que cruza el bridge son lotes de 1024 paquetes y 4 MiB como mucho.
- `cargo test` del workspace sigue verde. No hay comandos cargo nuevos.

## Desviaciones del plan (las aprueba el usuario con este brief)

1. **`CaptureImportService` (una clase sin estado) pasa a ser la función `OstCapture::importCapture()`**, en `common/capture/captureimport.{h,cpp}`, con las mismas constantes de lote. OST-107 usa esta función.
2. **Sin la opción oculta `MaxDecompressedBytes`:** ningún test la necesita, porque `importCapture()` recibe `OpenOptions` directamente.
3. **Textos de error más precisos que el plan:**
   - "open" solo para `Io` al abrir;
   - `UnsupportedVersion` nombra PCAP o PCAPNG;
   - los códigos sin texto del importador actual dan `"%1: %2"` al abrir o `"%1: packet %2: %3"` en un lote;
   - `corpusdump.h` gana tres categorías Rust.
4. **Referencias Rust sin línea `tools`,** y `referencesAgree` también falla con una entrada que ya no difiere. Tests añadidos respecto del plan: `diffCountsMissingStreams`, `errorTextsFollowLegacy`, `compareWithLegacyReportsLegacyFailure`, `pdmlWinsOverRust`, `uncheckingRustDisablesCompare` y la fila `overflow`.
5. **`docs/next/sbom/ostinato.spdx.json` se regenera en OST-107:** el SBOM de referencia cita un commit, y debe ser uno cuyo `ostinato.exe` ya enlace Rust.
6. **`pcapfileformat.cpp:515` usa `importedFrameLen()`:** F-06 queda en un solo sitio, sin cambiar el resultado.

## Aprobaciones

- **Revisión de Opus:** aprobada, tras una ronda de correcciones:
  - el detalle de la comparación corta cada stream a 300 caracteres (test `diffLinesAreBounded`; antes, 524356 caracteres por un solo stream);
  - el toolTip de `rustPreview` termina con " Available when Intelligent Import is off.".

  Aceptadas, de la implementación:
  - los tests que compilan `client/port.cpp` enlazan `logsmodel.cpp` y un `appLogs` nulo generado en el build (`OST_PORT_LOG_SOURCES`);
  - el error del importador actual se escapa (`toHtmlEscaped`) dentro del aviso HTML;
  - el slot extra `expectedDifferencesNameCaptures`.

  `pcapng-spb.pcapng` no difiere: no está en `expected-differences.txt`. La revisión incluyó:
  - `qt-development-skills:qt-ui-design` y `qt-cpp-review` del diálogo y del código Qt;
  - `ecc:security-review` del importador;
  - una prueba en la app real sin tráfico:
    1. abrir el diálogo de importación y ver las casillas y sus estados;
    2. importar `pcapng-le-single.pcapng.gz` en Preview a un puerto del loopback de Npcap: 3 streams;
    3. importar `pcap-max-packet.pcap`: el aviso D38 en Logs;
    4. sin pulsar Apply ni Start.
- **Aprobación del usuario:** aprobada ("Sí, apruebo"), con sus desviaciones 1 a 6. La prueba en la app real se confirma antes de hacerla, porque usa entrada sintética de la GUI.
