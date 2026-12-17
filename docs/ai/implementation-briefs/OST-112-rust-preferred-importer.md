# Brief de implementación — OST-112: el lector Rust pasa a ser el importador por defecto; el anterior queda de respaldo

- **Plan:** `docs/superpowers/plans/2026-12-10-ostinato-next-fase2b-rust-preferred.md`, tarea OST-112 (etapa C; F-02; condiciones 1, 2, 4, 6 y 7).
- **Riesgo (§34.7):** alto. Cambia el importador por defecto de la GUI; las decisiones de este brief necesitan la aprobación del usuario.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase2b`, rama `worktree-next-fase2b`, con OST-111 hecho (`e2d0a15`).

## Objetivo

1. **Por defecto lee el lector Rust:**
   - con "Intelligent Import (via PDML)" marcada (la opción por defecto), tshark disecciona y Rust da los bytes (`openPdmlWithRust()`);
   - sin ella, se usa la ruta directa Rust (`openWithRust()`).
2. **El importador anterior** (el de 1.3.0, con gzip y tshark) queda tras la casilla "Use the previous importer" (`UseLegacyImporter`). Se retira en OST-115.
3. **Formatos que Rust no lee:** se convierten con tshark a un PCAP temporal, a través de `runTshark()`, que se puede cancelar y mira el código de salida.
4. **FCS:** en la ruta directa Rust, el FCS que declara la captura no se importa dos veces.
5. **Nombre de archivo:** si tiene un sustituto UTF-16 suelto, se rechaza con un error claro.
6. **Diálogo de abrir:** ofrece `*.pcapng` y los `.gz`.

**Medida:**
- `tst_pcapimport` pasa con las dos filas (`legacy` con `UseLegacyImporter`, `rust` con las opciones por defecto), con sus 28 casos sin cambiar las aserciones;
- ctest da 41 de 41 en las cinco configuraciones;
- `git grep -n RustPreview` sale vacío fuera de `docs/ai/` y `.claude/orchestrator-log.md`.

## Comportamiento actual (evidencia del scout y de Opus)

**Opciones.**
- El constructor está en `common/pcapfileformat.cpp:122-125`: `ViaPdml=true`, `DoDiff=true`, `RustPreview=false` y `CompareWithLegacy=false`.
- `setImportOptions()` (`:132-135`) sustituye el mapa entero: una clave que falta vale false.
- El despacho está en `:479-482` (`RustPreview`, y con él `ViaPdml`, decide entre `openPdmlWithRust` y `openWithRust`); si no, la ruta antigua sigue en `:484`.

**`openWithRust()` (`:141-176`).**
- Con `CompareWithLegacy` crea un importador con `{ViaPdml:false, DoDiff:false, RustPreview:false}` (`:159-160`).
- Si falla, el texto es "The current importer could not read this file: %1" (`:164-165`).
- Si los streams difieren: "The Rust importer (Preview) and the current importer differ in %1 of %2 streams." (`:171-174`).
- El estado que muestra es "Reading packets (Rust Preview)..." (`:144`).

**Diálogo (`:70-103`, `common/pcapfileimport.ui:60-98`).**
- `rustPreview` está en la fila 3, sin sangría.
- `compareWithLegacy` está en la fila 4, columna 1, con la sangría `indentSpacing2` en la columna 0.
- La lambda `updateRustStates` activa la comparación solo con `rustPreview && !viaPdml`.

**Conversión.**
- `convertToStandardPcap()` (`:819-845`) lanza `tshark -r<in> -Fnsecpcap -w<out>` con `waitForFinished(-1)`. No mira el código de salida ni `stop_`.
- Su único llamador es la ruta antigua (`:596`). Si falla, el texto es "Unable to convert %1 to standard PCAP format" (`:604-605`), que sobrescribe el de tshark.
- Opus comprobó con tshark 5.0.0 en Windows que `-w -` da exactamente los mismos bytes por la salida estándar que `-w <archivo>`: 1716 bytes y el mismo SHA-256, con `pcapng-le-single.pcapng`.

**FCS.**
- La ruta directa Rust hace `set_content(..., p.capturedLen)` y `frame_len = importedFrameLen(p.capturedLen)` (`common/capture/captureimport.cpp:166-173`). `importedFrameLen()` es `capturedLen + 4` (`common/capture/capturetiming.h:57-61`).
- `Interface::fcsLen` (`common/capture/capturetypes.h:114`) llega del bridge (`rustcapturereader.cpp:100`), pero `PacketChecker` solo guarda el tipo de enlace (`captureimport.cpp:86-89`).
- `pcapng-fcslen.pcapng` tiene `fcs=4` y paquetes de 64 y 74 bytes. Las dos referencias, la de `legacy/` y la de `rust/`, dan `frame_len=68` y `78`: el FCS se cuenta dos veces.
- tshark 5.0.0 lee ese `if_fcslen=4` como 4 bytes (`eth.fcs` presente y `data.len` = 46 = 64 − 14 − 4), comprobado por Opus.

**Nombre de archivo.**
- `RustCaptureReader::open()` hace `fileName.toUtf8()` (`rustcapturereader.cpp:172`) sin comprobar los sustitutos, así que Qt los cambia en silencio.

**Filtros de abrir y guardar.**
- `StreamFileFormat::supportedFileTypes()` (`common/streamfileformat.cpp:48-63`) usa `"PCAP (*.pcap)"` tanto para abrir como para guardar.
- El filtro elegido no decide el formato: `PcapFileFormat::isMyFileFormat()` devuelve true siempre (`pcapfileformat.cpp:992-996`), y `client/streamswidget.cpp:402-443` solo pasa el nombre del archivo.

**Quién usa `RustPreview`.**
- `tests/captureimporttool.cpp:65`.
- `tests/tst_pdmlimport.cpp:328,358,388,424`.
- `tests/tst_pcapimport.cpp:75-77,124-125`.
- `tests/tst_capturecorpus.cpp:244,274,289-290`.
- `tests/tst_captureimport.cpp:418,432,452`.
- `tests/tst_pcapimportoptions.cpp`.
- Los usos con `{ViaPdml:false, DoDiff:false}` que hoy significan "el importador actual" (por ejemplo `tst_captureimport.cpp:335` y `tst_capturecorpus.cpp:215`) pasarían en silencio a Rust.

**Diferencias esperadas.**
- `tests/tst_capturecorpus.cpp:103-104` solo acepta las categorías `E[1-6]`.
- La cabecera de `tests/corpus/expected-differences.txt:8-13` las define.

**Puertas (paso 1 del plan, hechas por Opus):**
- **Condición 6, rendimiento:** `captureimporttool bench` con un PCAP de 1 GB en el ext4 de WSL (`linux-release`, commit `1496eaf`), en dos rondas:
  - ronda a (`out/bench-linux-ost112.txt`), 3 + 3 ejecuciones seguidas: la tendencia de Rust fue de 997 a 3663 ms, con otra carga en la máquina;
  - ronda b (`out/bench-linux-ost112-b.txt`), 5 pares alternados con la memoria libre de la VM constante (unos 18 GB): mediana del importador anterior 2152 ms, de Rust 996 ms (0,46); Rust gana en los 5 pares; memoria máxima de 1 401 MiB frente a 1 390 MiB.
- **Capturas reales del usuario:** ninguna por ahora.
- **Condición 4, fuzzing diario en `main`:** sin ejecuciones todavía. Opus la completa antes del commit.

## Comportamiento deseado

### Opciones y despacho

- **Opciones:**
  - `RustPreview` desaparece en todo el código y los tests;
  - entra `UseLegacyImporter`, false por defecto en el constructor;
  - el constructor queda con `ViaPdml=true`, `DoDiff=true`, `UseLegacyImporter=false` y `CompareWithLegacy=false`.
- **`open()`:**
  - con `UseLegacyImporter`, la ruta antigua sin cambios, salvo la conversión de abajo;
  - sin ella, primero la conversión si hace falta; después, `openPdmlWithRust()` con `ViaPdml`, u `openWithRust()` sin ella.
- **`CompareWithLegacy`:** solo vale en la ruta directa Rust. El importador de la comparación usa `{ViaPdml:false, DoDiff:false, UseLegacyImporter:true}`, para que no vuelva a leer con Rust.
- **Textos que cambian:**
  - "Reading packets (Rust Preview)..." pasa a "Reading packets...";
  - "The current importer could not read this file: %1" pasa a "The previous importer could not read this file: %1";
  - "The Rust importer (Preview) and the current importer differ in %1 of %2 streams." pasa a "The Rust importer and the previous importer differ in %1 of %2 streams.".
- **`pcapfileformat.h:65-66`:** documenta las claves nuevas.

### Formatos que Rust no lee

- **Antes de las rutas Rust**, abre un `RustCaptureReader` sobre el archivo. Si el error es `ErrorCode::NotACapture`, convierte con `convertToStandardPcap()` a un `QTemporaryFile` y usa ese PCAP como fuente de bytes:
  - **directa:** `importCapture()` lee el temporal;
  - **PDML:** `RustPacketSource` lee el temporal y tshark sigue disecando el original.
  
  Para eso, `openWithRust()` y `openPdmlWithRust()` reciben las dos rutas (la original y la de los bytes) o un parámetro equivalente: tú eliges la forma.
- **`convertToStandardPcap(fileName, outputFileName, error)`** pasa a ser `runTshark({"-r" + fileName, "-Fnsecpcap", "-w", "-"}, outputFileName, error)`. Así hereda las reglas de OST-111: se cancela, falla si tshark no arranca o si termina mal sin salida, y avisa si termina mal con salida. La ruta antigua la llama igual que hoy y conserva su texto "Unable to convert %1 to standard PCAP format". Un aviso de `runTshark()` con salida se queda en `error`.
- **Si la conversión falla:**
  - con `stop_`, la importación es una cancelación: true, sin streams;
  - si no, el error es "%1 is not a valid PCAP or PCAPNG file, and tshark could not convert it: %2". %1 es el nombre como en el texto `NotACapture` de `openErrorText()`, y %2 es el texto de `runTshark()` (por ejemplo "Unable to start tshark. Check path in preferences."). La subcadena "is not a valid PCAP" mantiene la categoría `not-capture` de `dumpImport()`, así que las referencias de `tests/corpus/rust/` no cambian.
- **Un aviso de la conversión** (tshark termina mal pero escribe el PCAP) se añade a `error` y la importación sigue.

### FCS (ruta directa Rust)

```cpp
// capturetiming.h. A capture may declare that its frames end with the FCS
// (PCAPNG if_fcslen). The stream content leaves it out, and frame_len adds
// it back once: importedFrameLen(importedContentLen(...)). Only the Ethernet
// FCS, 4 bytes, is honoured, and only when the whole frame was captured.
constexpr quint32 importedContentLen(quint32 capturedLen, quint32 originalLen, int fcsLen)
// capturedLen - 4 if fcsLen == 4 && capturedLen == originalLen && capturedLen >= 4,
// else capturedLen
```

- `importedFrameLen()` no cambia.
- **En `importCapture()`:**
  - el contenido es `importedContentLen(p.capturedLen, p.originalLen, fcsLen)` bytes;
  - `frame_len = importedFrameLen(contenido)`;
  - `fcsLen` es el de la interfaz del paquete. `PacketChecker` lo guarda en `addInterfaces()` y lo da con un método const por paquete; si la interfaz no se conoce, vale −1.
- **Solo se honra el valor 4.** Un `fcsLen` distinto de 4 se ignora: Ethernet solo tiene FCS de 4 bytes, y así un escritor que lo declare en bits (32) no recorta nada.
- **Las tasas no cambian.**
- **`RustPacketSource` (ruta PDML) no cambia:** da todos los bytes capturados, como la ruta antigua. La ruta PDML suma hoy el FCS dos veces en los dos importadores (`frame.len + 4`, `common/pdmlprotocols.cpp:163-169`), y eso queda fuera de esta tarea.
- **La ruta antigua no cambia**, y la diferencia queda como E7.

### Nombre de archivo

- `RustCaptureReader::open()` comprueba `QStringView(fileName).isValidUtf16()` antes de convertir. Si falla, devuelve false con `ErrorCode::Io` y el mensaje "The file name has a character that cannot be converted to UTF-8".
- El texto que ve el usuario, el de `importCapture()` y el de `RustPacketSource`, contiene ese mensaje. Si `openErrorText()` no muestra el mensaje para `Io`, ajústalo solo para este caso, sin cambiar los demás textos.

### Diálogo

- `rustPreview` pasa a `useLegacyImporter`:
  - texto: "Use the previous importer";
  - tooltip: "The importer of Ostinato 1.3.0. It needs gzip for .gz files and tshark for PCAPNG and other formats. It will be removed in a later release.".
- `compareWithLegacy`:
  - texto: "Compare with the previous importer";
  - tooltip: "After the import, reads the file again with the previous importer and reports the streams that differ. Only without Intelligent Import and without the previous importer.";
  - activa solo con `!viaPdml && !useLegacyImporter`; si no, desmarcada;
  - **sin sangría** (fila 4, columna 0, `colspan=2`; fuera `indentSpacing2`), porque ya no depende de la casilla de encima.
- `accept()` guarda `UseLegacyImporter` y `CompareWithLegacy`, y no escribe `RustPreview`.

### Filtro de abrir

- `supportedFileTypes(kOpenFile)` ofrece `"PCAP (*.pcap *.pcapng *.pcap.gz *.pcapng.gz)"`.
- `kSaveFile` mantiene `"PCAP (*.pcap)"`, porque guardar solo escribe PCAP hasta OST-114.

### `captureimporttool`

- `{"RustPreview", rust}` pasa a `{"UseLegacyImporter", !rust}`.
- Los textos de su salida no cambian.

## Alcance permitido

- **Modificar:**
  - `common/pcapfileformat.{h,cpp}`, `common/pcapfileimport.ui` y `common/streamfileformat.cpp`;
  - `common/capture/captureimport.{h,cpp}`, `common/capture/capturetiming.h` y `common/capture/rustcapturereader.cpp`;
  - en `tests/`: `tst_pcapimport.cpp`, `tst_pcapimportoptions.cpp`, `tst_capturecorpus.cpp`, `tst_captureimport.cpp`, `tst_rustcapturereader.cpp`, `tst_pdmlimport.cpp` y `captureimporttool.cpp`;
  - `tests/corpus/rust/pcapng-fcslen.pcapng.txt` (regenerada con `OST_CORPUS_WRITE_REFERENCES=1`, solo esa), `tests/corpus/expected-differences.txt` (E7), `tests/corpus/README.md` y `tests/corpus/pdml/README.md`;
  - en `docs/next/`: `IMPORT_COMPATIBILITY_REPORT.md`, `CAPTURE_FORMAT_SUPPORT.md`, `FINDINGS-1.3.0.md` (F-01, F-02, F-04 y F-06), `SECURITY_MODEL.md` y `ARCHITECTURE.md`;
  - `README.md` y `CLAUDE.md` (el párrafo "Rust capture reader (Preview)").
- **En los documentos:**
  - pon al día las citas `ruta:línea` que el scout encontró desfasadas (por ejemplo `pcapfileformat.cpp:162-164`, `:586-587`, `:808-809` y `captureimport.cpp:151-152`);
  - en `IMPORT_COMPATIBILITY_REPORT.md`, añade una sección "Phase 2b gates" con los datos brutos de las dos rondas, copiados tal cual de `out/bench-linux-ost112.txt` y `out/bench-linux-ost112-b.txt`, sus medianas y la anomalía de la ronda a;
  - di que no hubo capturas reales;
  - deja la línea "Daily fuzzing on main:" con el texto `TODO(Opus)`, que completa Opus.

## Fuera de alcance

- El FCS de la ruta PDML (en los dos importadores), que es un seguimiento.
- Retirar la ruta antigua, `readPacket()` o gzip: OST-115.
- DoDiff: OST-113. Exportar: OST-114.
- `tests/corpusdump.h`.
- Recordar las opciones entre sesiones.
- `rust/`: el bridge no cambia.

## Interfaces y compatibilidad

- **Opciones:** `RustPreview` deja de existir; se ignora si alguien la pasa. Las opciones no se guardan entre sesiones, así que no hay migración.
- **API C++:** `importedContentLen()` es nueva. `PacketChecker` gana el FCS por paquete. `convertToStandardPcap()` mantiene su firma.
- **Protobuf, sesiones y bridge:** sin cambios.
- **Windows y Linux:** las mismas reglas; `-w -` está comprobado en Windows con tshark 5.0.0.
- **Hacia atrás:** "Use the previous importer" da lo mismo que 1.3.0. Las únicas diferencias son el aviso de tshark cuando termina mal con salida y que la conversión se puede cancelar.

## Dependencias y licencia

Ninguna nueva.

## Tests

Primero los tests y ver que fallan por la razón esperada. Después el código.

**`tst_pcapimport`.**
- La fila `legacy` pone `{ViaPdml:false, DoDiff:false, UseLegacyImporter:true}`, y la fila `rust`, `{ViaPdml:false, DoDiff:false}`.
- Los 28 casos no cambian sus aserciones.

**`tst_pcapimportoptions`.**
- `previousImporterOffByDefault`: con `{ViaPdml:true}`, `useLegacyImporter` está desmarcada y activa, y `compareWithLegacy` desmarcada y desactivada.
- `compareNeedsDirectRust`:
  - con `viaPdml` y `useLegacyImporter` desmarcadas, `compareWithLegacy` está activa;
  - al marcar `viaPdml`, o al marcar `useLegacyImporter` con `viaPdml` desmarcada, queda desmarcada y desactivada.
- `acceptStoresOptions`: guarda `UseLegacyImporter`, `CompareWithLegacy` y `ViaPdml`, y `options.contains("RustPreview")` es false.
- `openFiltersOfferPcapng`:
  - el filtro PCAP de `kOpenFile` contiene `*.pcapng`, `*.pcap.gz` y `*.pcapng.gz`;
  - `kSaveFile` contiene `"PCAP (*.pcap)"`.
- Los tests viejos de `rustPreview` se adaptan o se borran.

**`tst_captureimport`.**
- `frameLenFollowsDeclaredFcs`, que sustituye a `frameLenAddsFcs`. Filas (caplen, origlen, fcs) → (contenido, frame_len):

  | caplen, origlen, fcs | contenido | frame_len |
  |---|---|---|
  | (60, 60, −1) | 60 | 64 |
  | (60, 60, 0) | 60 | 64 |
  | (64, 64, 4) | 60 | 64 |
  | (60, 64, 4) | 60 | 64 |
  | (3, 3, 4) | 3 | 7 |
  | (64, 64, 32) | 64 | 68 |
  | (262144, 262144, −1) | 262144 | 262148 |

- `declaredFcsIsNotImportedTwice`: con `pcapng-fcslen.pcapng`, por la ruta directa Rust, cada stream tiene `caplen − 4` bytes de contenido, iguales a los primeros bytes de su paquete, y `frame_len == caplen`.
- `unknownFormatWithoutTsharkSaysWhy`:
  - con `setExternalApplicationPaths("no-such-tshark", ...)` y `pcapng-not-a-capture.pcapng`, con las opciones por defecto, primero sin PDML y después con PDML;
  - `open()` es false, y el error contiene "not a valid PCAP or PCAPNG" y "Unable to start tshark".
- `unknownFormatConvertedByTshark`, con `QSKIP` sin tshark (`findTool` como en `tst_pdmlimport`):
  - en un `QTemporaryDir`, `tshark -r pcap-le-usec.pcap -F snoop -w <tmp>/x.snoop`;
  - se importa con `{ViaPdml:false, DoDiff:false}`: 3 streams, y su `TextFormat` es igual al de `pcap-le-usec.pcap` importado igual.
- `unpairedSurrogatePathIsReported`: `importCapture()` con un nombre que contiene `QChar(0xD800)` da false, y el error contiene "cannot be converted to UTF-8".
- **Opciones de los tests existentes:**
  - los usos que hoy significan "importador actual" ponen `UseLegacyImporter:true` (por ejemplo `errorTextsFollowLegacy`);
  - `compareWithLegacy*` y `pdmlWithRustFallsBackWithoutTshark` dejan `RustPreview`.

**`tst_rustcapturereader`.**
- `unpairedSurrogatePathFails`: `open()` es false, `code == Io` y `message` es "The file name has a character that cannot be converted to UTF-8".

**`tst_capturecorpus`.**
- `legacyMatchesReference` añade `UseLegacyImporter:true`.
- `rustMatchesReference` usa `{ViaPdml:false, DoDiff:false}`.
- `pdmlRustMatchesLegacy` usa `UseLegacyImporter: i == 0`.
- La expresión regular acepta `E[1-7]`.
- `expected-differences.txt` define E7 en la cabecera y gana la línea `pcapng-fcslen.pcapng E7 the declared FCS is not imported twice (Rust direct path)`.
- La referencia `rust/pcapng-fcslen.pcapng.txt` se regenera; en el informe va el diff de esa referencia.

**`tst_pdmlimport`.**
- Las filas `legacy` y `legacyPdmlMatchesReference` ponen `UseLegacyImporter:true`.
- Las filas `rust` usan las opciones por defecto.
- Las referencias de `pdml/` no cambian.

**Builds:** las cinco configuraciones con 41 de 41. Con el tshark de Windows, las líneas PASS o SKIP de `tst_captureimport` (las funciones nuevas), de `tst_pdmlimport` y de `tst_capturecorpus` (`legacyMatchesReference`, `rustMatchesReference`, `pdmlRustMatchesLegacy` y `referencesAgree`).

## Criterios de aceptación

- [ ] Con las opciones por defecto, ninguna importación lanza gzip, y tshark solo se lanza para disecar con PDML o para convertir un formato que Rust no lee.
- [ ] "Use the previous importer" da los mismos streams que antes: la fila `legacy` de `tst_pcapimport` y `legacyMatchesReference` no cambian.
- [ ] `pcapng-fcslen.pcapng` por la ruta directa Rust: `frame_len == caplen` y un contenido de `caplen − 4`; E7 documentada.
- [ ] Un sustituto suelto en el nombre da el error claro, sin abrir ningún archivo.
- [ ] El filtro de abrir ofrece `*.pcapng` y los `.gz`; el de guardar no cambia.
- [ ] `git grep -n RustPreview` sale vacío fuera de `docs/ai/` y `.claude/orchestrator-log.md`.
- [ ] Los documentos describen el nuevo comportamiento por defecto, con las citas `ruta:línea` al día.
- [ ] Comandos y salidas reales en el informe. Sin commit.

## Riesgos y rollback

- **Comportamiento visible:** con Intelligent Import y sin tshark (el caso típico en Windows), la importación avisa "Unable to start tshark" y sigue por la ruta directa Rust, igual que hoy con el importador anterior.
- **La conversión con `-w -`:** está comprobada con tshark 5.0.0. En otras versiones, si tshark no escribe por la salida estándar, la conversión falla con el texto de tshark y no se importa nada a medias.
- **Rollback:** sin commit, basta con descartar los cambios de los archivos del alcance; la base es el commit del log de OST-111.

## Aprobaciones

- Revisión de Opus: pendiente.
- Aprobación del usuario: «Sí, apruebo» (2026-12-11). Riesgo alto: cambia el importador por defecto. La prueba en la app real (paso 6 del plan) se pedirá aparte.
