# Brief de implementación — OST-111: `PacketSource`, la ruta PDML con el lector Rust, `runTshark()` y `stop_` atómico

- **Plan:** `docs/superpowers/plans/2026-12-10-ostinato-next-fase2b-rust-preferred.md`, tarea OST-111, con las mejoras M1 (`runTshark()`) y M5 (`SessionFileFormat::stop_`).
- **Riesgo (§34.7):** medio. Toca la ruta PDML, que es la de por defecto, pero el lector Rust solo se usa con "Read with the Rust importer (Preview)" marcada. La ruta PDML antigua tiene que dar exactamente lo mismo que hoy.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase2b`, rama `worktree-next-fase2b`, base `3a3931a`.

## Objetivo

1. **`PdmlReader` lee los bytes de un `PacketSource`** y no de `PcapFileFormat`. Hay dos fuentes:
   - `RustPacketSource`, sobre `RustCaptureReader`;
   - `LegacyPacketSource`, sobre `readPacket()`, privada de `pcapfileformat.cpp`.
2. **Con Preview y PDML marcadas** (`RustPreview` y `ViaPdml`), la importación:
   - lee los bytes con Rust y lanza tshark sobre el archivo original, sin el proceso gzip ni la conversión;
   - si el PDML y la captura no coinciden, falla con "packet N" (F-04).
3. **tshark se puede cancelar (M1).** Corre a través de `runTshark()`, que se para al cancelar e informa del código de salida y de stderr.
4. **`stop_` es `std::atomic_bool`** en `StreamFileFormat` y en `SessionFileFormat` (M5).

**Medida:**
- `tst_pdmlimport` pasa sin tshark;
- con tshark, la ruta PDML Rust y la antigua dan el mismo `dumpImport()` en cada PCAP clásico del corpus;
- ctest 41 de 41 en las cinco configuraciones.

## Comportamiento actual (evidencia del scout y de Opus)

**`PdmlReader`.**
- `common/pdmlreader.h:38-39`: `bool read(QIODevice *device, PcapFileFormat *pcap = NULL, bool *stop = NULL);`. Hay una declaración adelantada de `PcapFileFormat` en `:29`.
- Miembros: `stop_` (`:64`), `pcap_` (`:66`), `pktBuf_` (`:67`).
- Constructor (`pdmlreader.cpp:46-87`): `PdmlReader(OstProto::StreamConfigList *streams, const QVariantMap &options)`. Solo lee `RecalculateCksums` (`:53`), que por defecto es false.
- `read()` (`:93-119`) guarda `pcap_` y `stop_` (`:96-97`).
- **`pcap_` hace dos cosas:**
  - da los bytes: `if (pcap_) pcap_->readPacket(pktHdr, pktBuf_);` (`:236-237`), sin mirar el resultado (F-04). `pktHdr` es `PcapFileFormat::PcapPacketHeader`, un tipo privado (`pcapfileformat.h:82-87`), accesible por el `friend class PdmlReader` (`pcapfileformat.h:44`);
  - es la puerta de tres ramas: los bytes finales que el PDML no cubre (`:262-276`), `:326` y `:333`.
- `pktBuf_` también se usa en `:349` y `:521`.
- **Cancelación:** `if (stop_ && *stop_) raiseError("USER-CANCEL");` al final de cada paquete (`:282-283`).
- **Progreso:** `emit progress(int(characterOffset()*100/device()->size()));` (`:279`).
- **Otro llamador:** `PdmlFileFormat::open()` crea `new PdmlReader(&streams)` y llama a `read(&file, NULL, &stop_)` (`pdmlfileformat.cpp:43`, `:52`).

**`PcapFileFormat::open()` (`pcapfileformat.cpp:159-677`).**
- Entrada Preview: `:162-164` (`RustPreview && !ViaPdml` → `openWithRust()`, `:122-157`).
- gzip: `:191-227`. Conversión con tshark: `:267-293` (`convertToStandardPcap()`, `:684-710`).
- **Ruta PDML (`:323-555`):**
  - crea `QProcess tshark` (`:325`), `QTemporaryFile pdmlFile` y `PdmlReader reader(&streams, importOptions_)` (`:327`);
  - lanza `tshark.start(OstProtoLib::tsharkPath(), {-r<file>, -otcp.desegment_tcp_streams:FALSE, -Tpdml})` con la salida estándar a `pdmlFile` (`:339-344`);
  - espera con `waitForStarted(-1)` (`:345`) y `waitForFinished(-1)` (`:351`). Si alguno falla, añade un error y hace `goto _non_pdml` (`:348`, `:354`): sigue por la ruta directa;
  - lee con `reader.read(&pdmlFile, this, &stop_)` (`:363`); `if (stop_) goto _user_cancel` (`:365-366`); los errores, con "Error processing PDML (%1, %2): %3" (`:368-375`);
  - DoDiff, de `:377` a `:554`.
- `_non_pdml` en `:557`, ruta directa en `:562-614`, `_user_cancel` en `:619-621` (devuelve true con los streams hechos), `_exit` en `:672-676`.
- **El código de salida de tshark no se mira, y Cancel no hace nada mientras tshark corre.**
- **Diálogo (`:48-84`):** la lambda `updateRustStates` (`:69-78`) desmarca y desactiva `rustPreview` si `viaPdml` está marcada. `accept()` está en `:90-99`. Opciones por defecto (`:101-107`): `ViaPdml=true`, `DoDiff=true`, `RustPreview=false`, `CompareWithLegacy=false`.

**`stop_`.**
- `common/streamfileformat.h:75` y `common/sessionfileformat.h:73`, `protected bool stop_`.
- Se escribe desde el hilo de la GUI en `cancel()` (`streamfileformat.cpp:131`, `sessionfileformat.cpp:108`) y se lee en el hilo de trabajo.
- Se toma su dirección en `pcapfileformat.cpp:129` (`importCapture`, `const bool *`), en `:363` y en `pdmlfileformat.cpp:52`.
- `OstCapture::importCapture(..., const bool *stop, ...)` está en `common/capture/captureimport.h:38-40`. Su helper en los tests, en `tests/tst_captureimport.cpp:120-122` y `:143-150`.

**`importCapture()` (`common/capture/captureimport.cpp`).**
- `openErrorText()` en `:42-65`, estática del archivo.
- Comprobación de enlace en PCAP clásico (`:103-114`), con el texto "%1 has non-ethernet encapsulation (%2) which is not supported - Sorry!".
- Comprobación por paquete en PCAPNG (`:117-128`), con el texto "%1: packet %2 has link type %3, which is not supported (only Ethernet, 1)".
- Error interno, `:131-136`. Bucle de lotes, `:94-192`.

**Tests y build.**
- `tests/CMakeLists.txt:4-12`: `ost_add_test()`. `tst_captureimport` (`:325-331`): `SOURCES linkstubs.cpp`, los mismos `INCLUDES` y `LIBS ostprotogui ostproto ostversion Qt6::Widgets`, y `target_compile_definitions(... OST_CORPUS_DIR=...)`.
- `captureimporttool` (`:343-350`) es un `add_executable` sin `add_test`.
- `tests/corpusdump.h`:
  - `findTool(envVar, name, windowsDir)`, en `:35-45`;
  - `dumpImport(bool ok, const QString &error, const OstProto::StreamConfigList &streams)`, en `:98`.
- `tests/tst_capturecorpus.cpp`:
  - `initTestCase()` (`:140-151`) busca tshark con `findTool("OST_TEST_TSHARK", "tshark", "C:/Program Files/Wireshark")` y llama a `OstProtoLib::setExternalApplicationPaths(tshark_, gzip_, QString(), QString())`;
  - `legacyMatchesReference` hace `QSKIP("tshark not found")` cuando falta;
  - `checkReference(dir, name, actual)` escribe la referencia con `OST_CORPUS_WRITE_REFERENCES=1`.
- `tests/tst_pcapimportoptions.cpp` tiene cinco tests: `rustPreviewOffByDefault`, `uncheckingPdmlEnablesRust`, `pdmlDisablesRust`, `uncheckingRustDisablesCompare` y `acceptStoresOptions`.
- `common/CMakeLists.txt:258-265` lista las fuentes de `capture/` en `ostprotogui`.
- **No hay ningún test de `PdmlReader`.**

**tshark de este PC:** `C:\Program Files\Wireshark\tshark.exe`, `TShark (Wireshark) 5.0.0`.
- Sin `TZ`, el PDML lleva la zona horaria local en `frame.time`, con el texto "Hora est. Pacífico, Sudamérica" (comprobado). Con `TZ=UTC` lleva "UTC" y `+0000`, y `capture_file` es el nombre relativo.
- En PowerShell, el argumento `-otcp.desegment_tcp_streams:FALSE` va entre comillas simples: sin ellas, PowerShell lo parte.

## Comportamiento deseado

### `PacketSource` (nuevo, `common/capture/packetsource.h` y `.cpp`)

```cpp
class PacketSource {
public:
    virtual ~PacketSource() = default;
    // The captured bytes of the next packet, in file order. False at the end
    // of the capture (error() empty) or on an error (error() says why)
    virtual bool next(QByteArray &data) = 0;
    virtual QString error() const = 0;
};

class RustPacketSource final : public PacketSource {
public:
    // The open errors of importCapture(): same texts, same PCAP link type check
    bool open(const QString &fileName, const OstCapture::OpenOptions &options, QString &error);
    bool next(QByteArray &data) override;
    QString error() const override;
};
```

- **`RustPacketSource`** lee por lotes (`kImportBatchPackets`, `kImportBatchBytes`).
- **Los textos de error son los mismos que da `importCapture()` para el mismo archivo:**
  - al abrir, `openErrorText()` y la comprobación de enlace PCAP;
  - por paquete, el enlace PCAPNG, el error interno y el lote `Failed` (`"%1: packet %2: %3"`).
- **Sin duplicar código:**
  - `openErrorText()` se declara en `captureimport.h`, con la misma firma;
  - la comprobación de enlace PCAP, la de PCAPNG por paquete y el texto de un lote `Failed` pasan a funciones de `captureimport.h/.cpp` que usan `importCapture()` y `RustPacketSource`.
  
  `importCapture()` no cambia de comportamiento.

### `PdmlReader`

- **Nueva firma:** `bool read(QIODevice *device, PacketSource *source = nullptr, const std::atomic_bool *stop = nullptr);`. Fuera el `friend class PdmlReader`, el `#include "pcapfileformat.h"` de `pdmlreader.cpp` y `PcapPacketHeader`.
- **`source_` hace lo que hacía `pcap_`**, también como puerta de `:262`, `:326` y `:333`. Con `source == nullptr` (el caso de `PdmlFileFormat`), el comportamiento es el de hoy con `pcap == NULL`.
- **Por cada `<packet>`,** `source_->next(pktBuf_)`. Si devuelve false, `raiseError()` con:
  - `error()` de la fuente, si no está vacío;
  - si no, "packet %1 of the PDML is not in the capture", con el paquete del PDML contado desde 1.
  
  El error se ve en `errorString()`. `PcapFileFormat` lo envuelve como hoy en "Error processing PDML (...)".
- **No se comprueba** que la captura tenga más paquetes que el PDML.

### `LegacyPacketSource` (privada, `pcapfileformat.cpp`)

- **`next()`** llama a `readPacket(hdr, data)`, ignora el resultado como hoy y devuelve true. Así la ruta antigua da exactamente lo mismo que hoy.
- **`error()`** devuelve vacío.
- **`pcapfileformat.h`** cambia `friend class PdmlReader;` por una declaración adelantada y `friend class LegacyPacketSource;`.

### `runTshark()` (M1, privado de `PcapFileFormat`)

```cpp
// Runs tshark with args and its stdout in outputFile. Checks stop_ every
// 100 ms and kills tshark when it is set. False when tshark cannot start,
// is cancelled or exits with a code other than 0; then error has the
// exit code and the first 20 lines of its stderr
bool runTshark(const QStringList &args, const QString &outputFile, QString &error);
```

- **Textos:**
  - si no arranca: "Unable to start tshark. Check path in preferences.", el de hoy (`:347`);
  - si sale con error: "tshark exited with code %1: %2", con las 20 primeras líneas de stderr;
  - si se cancela: false con `error` vacío. Quien llama mira `stop_`.
- **Corrección de la revisión de Opus (sustituye a "false si sale con un código distinto de 0").** tshark 5.0.0 sale con código 14 en `pcap-trunc-packet-data.pcap` y en `pcap-trunc-packet-header.pcap`, después de escribir el PDML de los paquetes que pudo leer. Hoy la ruta PDML lee ese PDML. Por eso:
  - `runTshark()` devuelve false solo si tshark no arranca, si se cancela, o si termina con error (código distinto de 0 o caída) **sin haber escrito nada** en `outputFile`;
  - si termina con error pero escribió algo, devuelve true, y `error` lleva el aviso "tshark exited with code %1: %2";
  - quien llama añade ese aviso a `error` y lee el PDML, como hoy.
- **Al cancelar:** `kill()` y `waitForFinished(5000)`.
- **Quién lo usa:** las dos rutas PDML, para generar el PDML. La conversión pasa a usarlo en OST-112. DoDiff no cambia (encadena tshark y awk; lo sustituye OST-113). `PdmlFileFormat::save()` tampoco (fuera de alcance).

### `PcapFileFormat::open()`

- **Ruta PDML antigua:** con `RustPreview` false, igual que hoy, pero:
  - tshark va por `runTshark()`. Si falla, `goto _non_pdml` como hoy, y el aviso lleva el texto de `runTshark()`;
  - si se cancela mientras tshark corre, va a `_user_cancel`;
  - lee con `reader.read(&pdmlFile, &legacySource, &stop_)`.
- **Ruta PDML Rust nueva**, con `RustPreview && ViaPdml`, en un método privado `openPdmlWithRust()`:
  1. Abre `RustPacketSource` sobre el archivo original. Si falla, devuelve false con el error, sin lanzar tshark.
  2. `runTshark()` sobre ese mismo archivo, con los argumentos de hoy (tshark lee gzip y PCAPNG por sí mismo). Si falla, añade su texto a `error` y sigue por `openWithRust()` (la ruta directa Rust), como la ruta antigua sigue por `_non_pdml`. Si se cancela, devuelve true sin streams.
  3. `PdmlReader::read(&pdmlFile, &source, &stop_)`, con la cancelación y los errores como la ruta antigua.
  4. Si `DoDiff`, llama a `diffWithOriginal()`.
- **DoDiff** (`:377-554`) pasa sin cambios de comportamiento a `bool diffWithOriginal(const QString &fileName, const OstProto::StreamConfigList &streams, QString &error)`. La ruta antigua le pasa el mismo archivo que hoy; la Rust, el original.
- **En Preview, un formato que Rust no lee da el error de Rust.** El respaldo con conversión llega en OST-112.

### Diálogo

- `viaPdml` ya no desmarca ni desactiva `rustPreview`.
- `compareWithLegacy` solo está activa con `rustPreview` marcada y `viaPdml` desmarcada; si no, queda desmarcada.
- El tooltip de `rustPreview` debe decir que, con Intelligent Import, tshark sigue haciendo la disección y Rust solo lee los bytes. Ajústalo leyendo el texto actual del `.ui`.

### `stop_` (M5)

- `std::atomic_bool stop_` en `StreamFileFormat` y en `SessionFileFormat`.
- `importCapture()` pasa a recibir `const std::atomic_bool *stop`, y `PdmlReader::read()`, `const std::atomic_bool *`.
- Los helpers de `tst_captureimport` usan `std::atomic_bool`.

### `faketshark` (M1, `tests/faketshark.cpp`)

- C++ sin Qt, con la cabecera GPL.
- Con `FAKE_TSHARK_MODE=sleep`, duerme 60 s y sale con 0.
- Con `fail`, escribe "boom" en stderr y sale con 2.
- Con cualquier otro valor, sale con 3.
- Se compila con `add_executable(faketshark faketshark.cpp)` en `tests/CMakeLists.txt`, sin `add_test`. `tst_pdmlimport` depende de él (`add_dependencies`) y recibe su ruta con `FAKE_TSHARK="$<TARGET_FILE:faketshark>"`.

## Alcance permitido

- Crear:
  - `common/capture/packetsource.h` y `.cpp`;
  - `tests/tst_pdmlimport.cpp` y `tests/faketshark.cpp`;
  - en `tests/corpus/pdml/`: `pcap-le-usec.pcap.pdml`, `pcapng-le-single.pcapng.pdml`, `pcap-le-usec.pcap.txt` y `README.md`.
- Modificar:
  - `common/pdmlreader.h/.cpp`, `common/pcapfileformat.h/.cpp` y `common/pcapfileimport.ui` (solo el tooltip);
  - `common/capture/captureimport.h/.cpp`;
  - `common/streamfileformat.h/.cpp`, `common/sessionfileformat.h/.cpp` y `common/pdmlfileformat.cpp`;
  - `common/CMakeLists.txt` y `tests/CMakeLists.txt`;
  - `tests/tst_captureimport.cpp`, `tests/tst_pcapimportoptions.cpp` y `tests/tst_capturecorpus.cpp`.

## Fuera de alcance

- Cambiar las opciones por defecto o retirar `RustPreview`: OST-112.
- La conversión con tshark y el gzip de la ruta antigua: OST-112 y OST-115.
- El interior de DoDiff, awk y diff: OST-113.
- `PdmlFileFormat::save()`.
- La política FCS.
- El bridge y Rust: `rust/` no se toca.
- Cambiar lo que hace la ruta PDML antigua, salvo el texto del aviso cuando tshark falla y la cancelación mientras tshark corre.

## Interfaces y compatibilidad

- **C++/Qt/API:** las firmas de arriba. `PdmlReader` ya no depende de `PcapFileFormat`. `importCapture()` cambia el tipo de `stop`.
- **Protobuf:** sin cambios.
- **Sesiones y PCAP:** sin cambios de formato.
- **Windows:** `faketshark.exe` en el árbol de build; `QProcess::kill()` termina el proceso.
- **Linux:** igual. `faketshark` sin extensión.
- **Compatibilidad hacia atrás:** las opciones guardadas no cambian. La ruta PDML antigua da lo mismo que hoy.

## Dependencias y licencia

- Dependencia nueva o cambiada: ninguna.
- Aprobación: no hace falta.

## Tests

Escribe primero los tests y comprueba que fallan por la razón esperada.

**Paso 1: fixtures, antes de tocar el código de producción.**
- Genera los PDML desde `tests/corpus`, con `TZ=UTC` y rutas relativas. La redirección de `cmd` escribe los bytes tal cual; la de PowerShell 5.1 los pasaría a UTF-16. Desde PowerShell (Opus la probó: el archivo empieza por `<?xml` y las horas salen en UTC):
  ```powershell
  Push-Location tests/corpus
  cmd /c 'set TZ=UTC&& "C:\Program Files\Wireshark\tshark.exe" -r pcap-le-usec.pcap -otcp.desegment_tcp_streams:FALSE -Tpdml > pdml\pcap-le-usec.pcap.pdml'
  cmd /c 'set TZ=UTC&& "C:\Program Files\Wireshark\tshark.exe" -r pcapng-le-single.pcapng -otcp.desegment_tcp_streams:FALSE -Tpdml > pdml\pcapng-le-single.pcapng.pdml'
  Pop-Location
  ```
- `README.md` dice con qué tshark (5.0.0), qué orden y `TZ=UTC`.
- Comprueba con `git grep -n -i "Hora\|Pac.fico\|Users\|/home/" tests/corpus/pdml` que no hay ninguna ruta personal ni la zona horaria local. La línea 3 de cada PDML es un comentario de tshark que nombra `C:\Program Files\Wireshark`, su carpeta de instalación, y no es una ruta personal: se queda.
- **Referencia de la ruta PDML antigua.** Escribe en `tst_pdmlimport` solo el test `legacyPdmlMatchesReference`, compila y ejecútalo con tshark y `OST_CORPUS_WRITE_REFERENCES=1` **antes** de cambiar el código de producción. El test:
  - importa `pcap-le-usec.pcap` con `PcapFileFormat`, `{ViaPdml:true, DoDiff:false}`;
  - compara `dumpImport()` con `pdml/pcap-le-usec.pcap.txt`;
  - hace `QSKIP` sin tshark (`findTool` como en `tst_capturecorpus`).
  
  El brief necesita ver ese archivo en el informe.

**`tst_pdmlimport`** (nuevo; salvo `legacyPdmlMatchesReference`, ninguno necesita tshark):
- **`legacyPdmlMatchesReference`:** el de arriba.
- **`pdmlRustSourceMatchesLegacy`:** `PdmlReader reader(&streams)`, el PDML versionado de `pcap-le-usec.pcap` y `RustPacketSource` sobre la captura. `read()` es true, hay 3 streams y `dumpImport(true, QString(), streams)` es igual a `pdml/pcap-le-usec.pcap.txt`.
- **`pdmlGzipMatchesPlain`:** el PDML de `pcapng-le-single.pcapng` con la fuente sobre `.pcapng` y sobre `.pcapng.gz` (con `setExternalApplicationPaths(QString(), "no-such-gzip", ...)`) da el mismo `dumpImport()`, con `result ok`.
- **`pdmlMorePacketsThanCaptureFails`:** en `QTemporaryDir`, una copia de `pcap-le-usec.pcap` con sus 186 primeros bytes (cabecera de 24 bytes, 16+60 y 16+70). `read()` es false y `errorString().contains("packet 3")`.
- **`sourceErrorFailsPdmlImport`:** una copia cortada a 220 bytes, con la cabecera del tercer paquete completa y 18 de sus 1514 bytes. `errorString()` contiene "Truncated packet data".
- **`sourceErrorsMatchImportCapture`**, por filas: `pcap-trunc-packet-data.pcap`, `pcapng-linktype-105-used.pcapng`, `pcap-linktype-105.pcap` y `pcapng-not-a-capture.pcapng`. El primer error de `RustPacketSource` (al abrir o en `next()`) es igual al `error` de `importCapture()` para el mismo archivo.
- **`cancelStopsTshark`**, por filas `legacy` y `rust`:
  - tshark es `FAKE_TSHARK`, con `qputenv("FAKE_TSHARK_MODE", "sleep")`, y las opciones son `{ViaPdml:true, DoDiff:false, RustPreview:<fila>}`;
  - `openAsync()` de `pcap-le-usec.pcap`, `QTest::qWait(300)` y `cancel()`;
  - `QTRY_VERIFY_WITH_TIMEOUT(fmt.isFinished(), 3000)`, `result()` es true y no hay streams.
- **`tsharkFailureIsReported`**, por filas `legacy` y `rust`: con `FAKE_TSHARK_MODE=fail`, `open()` es true con los 3 streams de la ruta directa, y `error` contiene "boom" y "2".

**`tst_pcapimportoptions`:**
- `rustPreviewOffByDefault`: con `{ViaPdml:true}`, `rustPreview` está desmarcada y **activa**.
- `pdmlDisablesRust` pasa a `pdmlKeepsRustPreviewEnabled`: al marcar `viaPdml` con `rustPreview` marcada, `rustPreview` sigue marcada y activa, y `compareWithLegacy` queda desmarcada y desactivada.
- `uncheckingPdmlEnablesRust` y `uncheckingRustDisablesCompare` siguen.
- `acceptStoresOptions` añade el caso `ViaPdml` y `RustPreview` marcadas a la vez.

**`tst_capturecorpus`:** `pdmlRustMatchesLegacy`, con una fila por captura que cumpla dos condiciones: `toolsOf(name) == "none"` y una referencia `legacy/<name>.txt` con `result ok`.
- Sin tshark, `QSKIP("tshark not found")`.
- Con tshark, `dumpImport()` de `{ViaPdml:true, DoDiff:false}` debe ser igual con `RustPreview` false y con true.

**`tst_captureimport`:** los helpers pasan a `std::atomic_bool`. Ningún resultado cambia.

**Builds y ctest:**
- Windows `msvc-release` y `msvc-debug`, y WSL `linux-release`, `linux-clang-release` y `linux-asan`: `100% tests passed, 0 tests failed out of 41`. En WSL no hay tshark: las filas con tshark hacen `QSKIP`, y el informe lo dice.
- Con el tshark de Windows: `tst_pdmlimport` y `tst_capturecorpus` sin saltos de tshark. Copia en el informe las líneas `PASS` o `SKIP` de `legacyPdmlMatchesReference` y de `pdmlRustMatchesLegacy`.

## Criterios de aceptación

- [ ] `PdmlReader` no incluye ni nombra `PcapFileFormat`, y `pcapfileformat.h` no tiene `friend class PdmlReader`.
- [ ] `LegacyPacketSource` hace que la ruta PDML antigua dé el `dumpImport()` de la referencia, generada antes del cambio.
- [ ] Con Preview y PDML, la importación no lanza gzip ni la conversión; los errores de PDML y captura dicen "packet N".
- [ ] Cancel para tshark en menos de 3 s, en las dos rutas. Un tshark que sale con error se ve en el aviso, con su código y su stderr.
- [ ] `stop_` es `std::atomic_bool` en `StreamFileFormat` y en `SessionFileFormat`.
- [ ] Los PDML versionados no tienen rutas absolutas ni la zona horaria local.
- [ ] Ningún texto de error de `importCapture()` cambia; `tst_captureimport`, `tst_pcapimport` y `tst_capturecorpus` siguen en verde.
- [ ] No se modificó ningún archivo fuera del alcance.
- [ ] Comandos de test exactos y resultados reales en el informe. Sin commit: lo hace Opus tras la revisión.

## Riesgos y rollback

- **El bloque DoDiff, al pasar a un método,** cambia de comportamiento por las etiquetas `goto` (`_diff_fail`, `_exit`). Muévelo con las mismas salidas y mira que `error` acaba igual.
- **`pktBuf_` puede quedar con datos del paquete anterior** cuando la fuente antigua falla. Es lo de hoy y se mantiene en `LegacyPacketSource`; con `RustPacketSource` hay un error.
- **`kill()` deja el archivo temporal a medias.** `QTemporaryFile` lo borra al salir de su ámbito.
- **Rollback:** el worktree está limpio en `3a3931a`. Sin commit, basta con descartar los cambios de los archivos del alcance.

## Aprobaciones

- Revisión de Opus: pendiente.
- Aprobación del usuario: aprobada con el plan, el 2026-12-10 («Sí, apruebo todo»). Riesgo medio, sin dependencias ni descargas.
