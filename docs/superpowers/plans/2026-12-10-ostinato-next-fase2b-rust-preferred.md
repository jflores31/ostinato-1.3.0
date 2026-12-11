# Fase 2b de Ostinato Next: el lector Rust como importador preferido — plan de implementación

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking. En este repo el ciclo es el de `CLAUDE.md` ("AI workflow"): scout Haiku → brief → aprobación → implementer Sonnet con TDD → revisión de Opus → commit y log.

**Goal:** que la importación PCAP lea con el lector Rust por defecto, tanto en la ruta directa como en la PDML, sin gzip ni conversión con tshark para PCAP, PCAPNG y gzip. Además, que DoDiff use un comparador interno, que la exportación escriba PCAP y PCAPNG con un escritor Rust y que, tras una release, se retire el importador antiguo.

**Architecture:**
- **`PacketSource`** (C++, en `common/capture/`) es la interfaz que da los bytes de cada paquete en orden. La implementan `RustPacketSource`, sobre `RustCaptureReader`, y `LegacyPacketSource`, sobre `readPacket`. Esta segunda solo vive hasta OST-115.
- **Quién la usa:** `PdmlReader` y el comparador que sustituye a DoDiff.
- **`PcapFileFormat::open()`** lee con Rust por defecto. La opción "Use the previous importer" deja intacta la ruta de 1.3.0 como respaldo durante una release.
- **Exportación:** la hace un `CaptureWriter` de `ost-capture` a través del bridge, en su versión 2.

**Tech Stack:** el de la Fase 2: Rust 1.100.1, cxx 1.0.206, flate2 1.1.11, Corrosion 0.6.1, Qt 6.12.1, protobuf 3.21.12, Qt Test con CTest, y `cargo test`. **Sin dependencias nuevas.**

**Spec:**
- **Plan maestro** de la sesión de orquestación (`revisa-todo-el-c-digo-structured-milner.md`, en la carpeta de planes de Claude Code, fuera del repo):
  - la tabla "Fase 2b" (`:287-293`);
  - el roadmap (`:358`);
  - la aceptación de la fila 2b (`:405`): "Una release sin regresiones; un comparador interno sustituye a DoDiff".
- **Plan maestro v1.8** (`D:\Proyectos\ostinato-next-orchestrator-kit\Plan_Maestro_Ostinato_Next_2026_v1.8.docx`):
  - §12.1, etapas C ("Rust Preferred": Legacy como fallback y diagnóstico) y D ("Retirada selectiva": solo lo reemplazado y aprobado);
  - §12.2, la política FCS explícita y testeada;
  - §12.3: gzip con flate2; TShark solo de respaldo para casos no cubiertos; PDML como disección opcional; un comparador propio en lugar de awk y diff;
  - backlog CAP-010 ("Round-trip de archivos de prueba; documentar metadata no preservable").
- **El informe de compatibilidad** (`docs/next/IMPORT_COMPATIBILITY_REPORT.md:269-281`): las condiciones 1 a 7 de "Recommendation for Phase 2b".

## Contexto

La Fase 2 está en `main` desde el 2026-12-10 (`75fac6c`, PR #2). El lector Rust solo se usa con `RustPreview` marcada y `ViaPdml` desmarcada (`common/pcapfileformat.cpp:162-164`). La ruta por defecto es otra:
- **PDML por defecto:** `ViaPdml=true` y `DoDiff=true` (`:103-104`).
- **Descompresión:** un `QProcess` de gzip sin timeout (`:191-231`).
- **Otros formatos:** si la magia no es PCAP, `convertToStandardPcap()` los convierte con tshark sin mirar su código de salida (`:265-293`, `:684-710`).
- **PDML:** tshark genera el PDML (`:323-375`), y `PdmlReader` toma los bytes de cada paquete con `readPacket()` sin mirar si falla (`common/pdmlreader.cpp:236-237`, F-04). De esos bytes solo usa los que el PDML no cubre (`:261-276`). Que `pcap_` no sea nulo también activa esas ramas (`:262`, `:326`, `:333`).
- **DoDiff:** pasa el original por `tshark -P -x | awk`, guarda los streams como PCAP, pasa ese PCAP por lo mismo y compara con `diff -u` (`:377-552`).
- **Exportación:**
  - `save()` escribe un PCAP en nanosegundos, snaplen `kMaxSnapLen` (`:759-850`);
  - no comprueba los errores de escritura;
  - **escribe con el `QDataStream` miembro `fd_`, que `open()` pasa a little endian al leer un PCAP little endian (`:258-261`).** Así, el orden de bytes del archivo guardado depende de la última importación del objeto global `pcapFileFormat`;
  - no hay escritor PCAPNG.
- **Diálogo de abrir:** solo ofrece `*.pcap` (`common/streamfileformat.cpp:48-63`).
- **Cancelación:** `stop_` es un `bool` que el hilo de la GUI escribe y el de trabajo lee (`common/streamfileformat.h:75`).

**Decisiones del usuario (2026-12-10):**
1. **"Intelligent Import (via PDML)" sigue activada por defecto.** Rust lee los bytes y tshark solo disecciona.
2. **`convertToStandardPcap` queda de respaldo** para los formatos que Rust no lee, y solo si tshark está instalado. El PCAP resultante lo lee Rust.
3. **El escritor PCAPNG es Rust** y va por el bridge v2. Propuesta de este plan, a confirmar: el mismo escritor hace también el PCAP, para que haya un solo escritor. El PCAP sale idéntico byte a byte al que escribe hoy un `PcapFileFormat` recién creado (big endian).
4. **Se respeta el FCS declarado.** En la ruta directa, si la interfaz declara `fcs_len` > 0, esos bytes se quitan del final del contenido y `frame_len` = contenido + 4. Sin FCS declarado (−1 o 0) se sigue sumando 4. La ruta PDML no cambia.

**Consecuencia de la condición 3 del informe:** "Compare with the current importer" y el importador antiguo se mantienen al menos una release después del cambio de valor por defecto. Por eso la retirada (OST-115) va después de la release 1.3.0-custom.2, en un segundo PR. El plan maestro tenía cuatro tareas (OST-111 a 114); la 114 se parte en escritor (OST-114) y retirada (OST-115).

## Mejoras recomendadas (fuera del plan maestro)

Ni el plan maestro ni el informe las piden. Las añado porque el código de hoy las necesita, y cada una va en una tarea con su test.

| # | Mejora | Por qué (evidencia) | Tarea |
|---|---|---|---|
| M1 | Un solo `runTshark()` que se puede cancelar, mira el código de salida y guarda stderr | tshark corre con `waitForFinished(-1)` (`pcapfileformat.cpp:351`, `:691`, DoDiff): Cancel no hace nada hasta que tshark acaba, la barra queda en modo ocupado (`target(0)`, `:337`), y un tshark que sale con error pasa por bueno sin que se vea su mensaje | OST-111 (PDML) y OST-112 (conversión) |
| M2 | Exportar sin cortar las tramas largas | `save()` escribe con snaplen 65535 (`kMaxSnapLen`, `:43`) en un búfer de ese tamaño (`:792`, `:814-815`), pero la importación admite 262144 bytes: una trama de más de 65535 se corta sin aviso | OST-114 |
| M3 | Un target de fuzzing para el escritor | lo que escribe el escritor lo lee después el lector; una ida y vuelta con datos arbitrarios encuentra casos que los tests escritos a mano no prueban | OST-114 |
| M4 | Búfer de bloque que crece con los bytes que llegan | un bloque PCAPNG que declara 15 MiB en un archivo de 64 bytes reserva y llena de ceros 15 MiB antes de ver que faltan datos (`FUZZING_REPORT.md:91`, `reader.rs:250-256`, `:516`). El informe lo deja como opcional para la 2b | OST-114 |
| M5 | `SessionFileFormat::stop_` también atómico | tiene la misma carrera de datos que `StreamFileFormat::stop_` (`sessionfileformat.h:74`, `.cpp:108`), y arreglarla son dos líneas | OST-111 |
| M6 | La CI corre una sola vez por commit de un PR | `windows.yml`, `linux.yml` y `rust.yml` se lanzan con `push` en cualquier rama y con `pull_request`, así que cada commit de un PR corre dos veces. `concurrency` no lo evita porque los dos `github.ref` son distintos | Paso 0 |
| M7 | tshark en la CI de Linux | las filas que necesitan tshark (`pdmlRustMatchesLegacy`, `unknownFormatConvertedByTshark` y el DoDiff interno) solo correrían en este PC | Paso 0, con tu aprobación |

**Descartadas:**
- **Leer el PDML de tshark sin archivo temporal.** `PdmlReader` calcula el progreso con `device()->size()` (`pdmlreader.cpp:279`) y habría que reescribir su bucle de lectura, y M1 ya resuelve la cancelación.
- **Guardar las opciones de importación entre sesiones.** Nadie lo ha pedido.

## Global Constraints

- **Toolchain y crates** como en la Fase 2:
  - Rust 1.100.1 en `rust-toolchain.toml`;
  - crates fijados con `=`, `Cargo.lock` versionado y cargo con `--locked`;
  - `CARGO_TARGET_DIR` por plataforma (`out/cargo/windows`, `out/cargo/linux`);
  - **ni crates ni herramientas nuevas.**
- **Bridge:**
  - versión **2** en los dos lados: `CAPTURE_FFI_VERSION = 2` en `rust/crates/ost-ffi/src/lib.rs:30` y una sola constante C++ `OstCapture::kCaptureFfiVersion = 2` (`capturetypes.h`) que usan el lector y el escritor;
  - la API del lector no cambia;
  - `Err` solo significa pánico capturado, y el objeto queda envenenado; los errores de datos y de E/S viajan como valores (`CaptureError`);
  - una llamada por lote; sin callbacks; ni Qt, ni Protobuf, ni punteros crudos.
- **`ost-capture`:** `#![forbid(unsafe_code)]` y los lints del workspace (`unwrap_used`, `expect_used`, `indexing_slicing`, `arithmetic_side_effects`, `panic`).
- **Reglas del importador que se conservan:**
  - un stream HexDump por paquete, con `pad_until_end=false`;
  - `stream_id` desde 1, `num_packets=1` e `is_enabled=true`;
  - la regla de tasa (`capturetiming.h`);
  - el máximo de 262144 bytes (`kMaxImportSnapLen`, `pcapfileformat.h:63`);
  - solo Ethernet;
  - los textos de error de `common/capture/captureimport.cpp:42-65`.
- **El importador antiguo queda intacto** tras "Use the previous importer" hasta OST-115, con el comportamiento de 1.3.0 tal cual. La única excepción es el diff, que desde OST-113 es interno en las dos rutas.
- **Tras OST-113, en la ruta por defecto** solo queda tshark, y solo para la disección PDML, la exportación a PDML (`common/pdmlfileformat.cpp:84-120`) y los formatos que Rust no lee. No queda gzip, ni awk, ni diff.
- **Tests sin tshark:**
  - los de PDML usan PDML versionados en `tests/corpus/pdml/`, generados con el tshark instalado, rutas relativas y `TZ=UTC`;
  - lo que necesita tshark de verdad hace `QSKIP` si no está (`findTool()`, `tests/corpusdump.h:35-45`).
- **Repositorio:**
  - un worktree nuevo desde `origin/main` (`75fac6c`); los cambios locales del About no se commitean nunca;
  - un commit por tarea; sin push, PR, tag ni release sin aprobación;
  - acciones de GitHub fijadas por SHA;
  - cabecera GPL en los archivos nuevos;
  - pruebas offline;
  - un test que nunca se ejecutó no cuenta.

## Review Focus

Entradas que la especificación implica y que ningún test cubría; cada una lleva su test en la tarea dueña:
1. **PDML y captura no coinciden en el número de paquetes** (tshark tolera un archivo que Rust rechaza, o la captura acaba antes). La importación falla con "packet N", en lugar de crear streams sin sus bytes finales (F-04). Tests `pdmlMorePacketsThanCaptureFails` y `sourceErrorFailsPdmlImport` (OST-111).
2. **Guardar streams justo después de importar un PCAP little endian:** el archivo sale con el mismo orden de bytes de siempre, no con el de la última importación. Test `pcapByteOrderDoesNotDependOnLastImport` (OST-114).
3. **Un formato que no es PCAP ni PCAPNG sin tshark instalado:** el error dice que el formato no lo lee el importador y que la conversión necesita tshark. Test `unknownFormatWithoutTsharkSaysWhy` (OST-112).
4. **Cancelar mientras tshark genera el PDML de una captura grande:** la importación se para en un par de segundos y tshark no sigue corriendo. Hoy Cancel no hace nada hasta que tshark acaba (M1). Test `cancelStopsTshark` (OST-111).
5. **Exportar a una ruta que no se puede escribir, o una lista vacía.** Hoy los errores de escritura se ignoran. Debe salir false con el motivo, o un archivo válido sin paquetes. Tests `exportToUnwritablePathFails` y `exportEmptyStreamListIsValid` (OST-114).

## Patrones a imitar

| Categoría | Fuente | Patrón |
|---|---|---|
| Errores | `common/pcapfileformat.h:50-51`, `common/capture/captureimport.cpp:42-65` | `bool f(..., QString &error)`; textos del importador actual |
| Avisos con detalle | `common/capture/streamlistdiff.h`, `pcapfileformat.cpp:548-551` | texto, `"\n\n\n\n"` y detalle; las 50 primeras líneas, cada una de 300 caracteres como mucho |
| Adaptador del bridge | `common/capture/rustcapturereader.{h,cpp}` | pimpl con `rust::Box`, `catch` de `rust::Error` a `Internal`, `static_assert` de los enums |
| Bridge | `rust/crates/ost-ffi/src/lib.rs:154-210` | `guarded()` con `catch_unwind`, estado envenenado, `map_error` |
| Opciones e importación | `pcapfileformat.cpp:48-107`, `tests/tst_pcapimportoptions.cpp` | claves de `QVariantMap`; lambdas de estado del diálogo |
| Filas por importador | `tests/tst_pcapimport.cpp:75-77`, `:125` | `initTestCase_data()` con las filas `legacy` y `rust` |
| Corpus y referencias | `tests/tst_capturecorpus.cpp`, `tests/corpusdump.h`, `tests/corpus/{legacy,rust}/`, `expected-differences.txt` | `dumpImport()`; referencias escritas con `OST_CORPUS_WRITE_REFERENCES=1`; diferencias E1-E6 con motivo |
| Tests de Rust | `rust/crates/ost-capture/tests/support/mod.rs` | constructores en memoria, FNV-1a 64 |

## Estructura de archivos

```
common/capture/packetsource.{h,cpp}       PacketSource (interfaz) y RustPacketSource
common/capture/captureimport.{h,cpp}      openErrorText() y linkTypeError() compartidos; política de FCS (OST-112)
common/capture/capturetiming.h            importedFrameLen(capturedLen, fcsLen), importedContentLen()
common/capture/framediff.{h,cpp}          comparador de DoDiff e importedFrame() (OST-113)
common/capture/rustcapturewriter.{h,cpp}  adaptador del escritor (con rustcapturereader.cpp, únicos que incluyen el header generado)
common/capture/capturetypes.h             kCaptureFfiVersion; ErrorCode::InvalidExportPacket = 15
common/pdmlreader.{h,cpp}                 lee los bytes de un PacketSource
common/pcapfileformat.{h,cpp}             LegacyPacketSource y runTshark() (privados), rutas con Rust por defecto, UseLegacyImporter, diff interno, save() con el escritor Rust
common/streamfileformat.{h,cpp}           stop_ atómico; filtros *.pcapng y *.gz
common/sessionfileformat.h                stop_ atómico (M5)
rust/crates/ost-capture/src/writer.rs     CaptureWriter: PCAP y PCAPNG
rust/crates/ost-capture/src/reader.rs     búfer de bloque incremental (M4)
rust/crates/ost-ffi/src/lib.rs            contrato v2
rust/fuzz/fuzz_targets/write_roundtrip.rs fuzzing del escritor (M3)
tests/tst_pdmlimport.cpp, tests/corpus/pdml/  PDML de prueba y referencias de la ruta PDML antigua
tests/faketshark.cpp                      ejecutable de prueba que hace de tshark: espera o falla (M1); no es un test de CTest
tests/tst_framediff.cpp
tests/tst_pcapexport.cpp, tests/corpus/export/streams-3.pcap (referencia del PCAP de hoy)
```

## Contrato del bridge, versión 2 (añadidos; lo fija OST-114)

```rust
    #[repr(u32)] enum ErrorCode { /* 0..=14 como en v1 */ InvalidExportPacket = 15 }
    struct WriterOptions { format: CaptureFormat, link_type: u32, snaplen: u32 }   // Pcap o PcapNg
    struct ExportPacket { ts_seconds: i64, ts_nanos: u32, captured_len: u32, original_len: u32, data_offset: u32 }
    extern "Rust" {
        type CaptureWriter;
        fn create_writer(path_utf8: &str, options: &WriterOptions) -> Result<Box<CaptureWriter>>;
        fn writer_error(writer: &CaptureWriter) -> Result<CaptureError>;
        fn write_batch(writer: &mut CaptureWriter, data: &[u8], packets: &[ExportPacket]) -> Result<CaptureError>;
        fn finish_writer(writer: &mut CaptureWriter) -> Result<CaptureError>;
    }
```

**Semántica:**
- **Apertura:** `create_writer` devuelve siempre un escritor. Si el archivo no se puede crear, `writer_error()` da `Io`.
- **Escritura:** `write_batch` y `finish_writer` devuelven `NoError` o el primer error. Tras un error, todas las llamadas devuelven ese mismo error.
- **Paquetes inválidos** (`InvalidExportPacket`):
  - `data_offset + captured_len` fuera de `data`;
  - `captured_len` > 262144, o mayor que `snaplen` si este no es 0;
  - `ts_seconds` < 0, o `ts_nanos` ≥ 10^9.
- **PCAP:** la cabecera y los registros, en big endian, son los mismos bytes que el `save()` de hoy con un `PcapFileFormat` recién creado (`kNanoSecondPcapFileMagic`, versión 2.4, `thisZone` y `sigfigs` a 0). La referencia `tests/corpus/export/streams-3.pcap` se genera **antes** del cambio.
- **PCAPNG:**
  - big endian, como el PCAP;
  - una SHB (versión 1.0, longitud de sección −1) y una IDB (`link_type`, `snaplen`, `if_tsresol` = 9);
  - un EPB por paquete (interfaz 0, tiempo en ns partido en dos `u32`, relleno a 4 bytes con ceros);
  - sin comentarios ni otras opciones. El documento lista lo que no se conserva.
- **Cierre:** `finish_writer` vacía el búfer y cierra el archivo. Si el escritor se destruye sin `finish`, se pierde lo que quedara en el búfer, y `RustCaptureWriter` siempre llama a `finish`.

## Orden y dependencias

```
Paso 0 ─► OST-111 ─► OST-112 ─► OST-113 ─► OST-114 ─► PR 1 ─► release 1.3.0-custom.2 ─► OST-115 ─► PR 2
```

Todas tocan `common/pcapfileformat.cpp`, y hay un solo implementer a la vez, así que van en serie. Puntos de corte:
- **Tras OST-111:** la ruta PDML puede leer con Rust (Preview), pero nada cambia por defecto.
- **Tras OST-112:** Rust es el lector por defecto.
- **Tras OST-114:** la fase está lista para su PR y la release.

| Tarea | Riesgo | Scout | Skills del implementer | Revisión de Opus | Tu aprobación |
|---|---|---|---|---|---|
| OST-111 | medio | `pdmlreader.*`, `pcapfileformat.cpp:159-375`, `streamfileformat.*`, `pdmlfileformat.cpp:40-60` | TDD, `ostinato-build-windows` | `qt-cpp-review` | — |
| OST-112 | alto | `pcapfileformat.cpp:48-164`, `captureimport.cpp`, `rustcapturereader.cpp:160-185`, `streamfileformat.cpp:48-63` | TDD | `qt-cpp-review`, `qt-ui-design`, `ecc:security-review`; app real sin tráfico | el brief (cambia el comportamiento por defecto); capturas reales; la prueba en la app |
| OST-113 | medio | `pcapfileformat.cpp:377-552`, `:759-850`, `client/preferences.*`, `ostprotolib.*` | TDD | `qt-cpp-review` | — |
| OST-114 | alto | `ost-ffi/src/lib.rs`, `ost-capture/src/{lib,model,error}.rs`, `pcapfileformat.cpp:759-850`, `streamswidget.cpp:465-505` | `ecc:rust-patterns`, `ecc:rust-testing`, TDD | `ecc:rust-review`, `qt-cpp-review`, `ecc:security-review` | el brief (contrato v2) |
| Release | — | `CLAUDE.md` "Release" | — | comprobación de la distribución | tag, release y NuGet |
| OST-115 | medio | llamadores de lo que se borra | TDD | `qt-cpp-review` | — |

---

### Paso 0 (Opus): worktree y línea base

- [ ] Crear el worktree `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase2b`, con la rama `worktree-next-fase2b` desde `origin/main` (`75fac6c`). La copia local de `main` no hace falta para esto.
- [ ] Línea base:
  - Windows: `cmake --preset msvc-release`, el build y `ctest --preset msvc-release` → `100% tests passed, 0 tests failed out of 40`;
  - WSL: lo mismo con `linux-release`. El build empieza desde cero: los builds del worktree anterior se borraron.
- [ ] Copiar este plan a `docs/superpowers/plans/2026-12-10-ostinato-next-fase2b-rust-preferred.md` y hacer commit: `docs: Phase 2b plan (Rust capture reader as the preferred importer)`.
- [ ] **M6:** en `windows.yml`, `linux.yml` y `rust.yml`, `push` solo con `branches: [main]` (se mantienen `paths-ignore`, `pull_request` y `workflow_dispatch`). Commit `ci: run once per pull request commit`. Se comprueba en el PR 1: cada workflow aparece una sola vez por commit.
- [ ] **M7 (con tu aprobación):** en `linux.yml`, solo en `linux-release`, instalar tshark con `sudo DEBIAN_FRONTEND=noninteractive apt-get install -y tshark` (paquete de Ubuntu 24.04).
  - Antes, en WSL, con ese mismo paquete, comprobar qué filas del corpus que hoy se saltan por falta de tshark pasan.
  - Las que den otra salida por la versión de tshark se quedan en `QSKIP` en la CI, con el motivo.
  - Commit `ci: install tshark on linux-release so the tshark rows run`.

---

### Tarea OST-111: `PacketSource` y la ruta PDML con el lector Rust (F-04)

**Archivos:**
- Crear:
  - `common/capture/packetsource.{h,cpp}`;
  - `tests/tst_pdmlimport.cpp`;
  - `tests/corpus/pdml/pcap-le-usec.pcap.pdml` y `tests/corpus/pdml/pcapng-le-single.pcapng.pdml`;
  - `tests/corpus/pdml/pcap-le-usec.pcap.txt`: referencia de la ruta PDML antigua;
  - `tests/corpus/pdml/README.md`: con qué versión de tshark y con qué orden se generan;
  - `tests/faketshark.cpp` (M1).
- Modificar:
  - `common/pdmlreader.{h,cpp}` (sin `friend` ni dependencia de `PcapFileFormat`);
  - `common/sessionfileformat.h:74` (M5: `std::atomic_bool stop_`);
  - `common/pcapfileformat.{h,cpp}`;
  - `common/capture/captureimport.{h,cpp}`: `openErrorText()` y `linkTypeError()` pasan a la cabecera, para compartirlos;
  - `common/streamfileformat.{h,cpp}`, `common/pdmlfileformat.cpp:52-54`;
  - `common/CMakeLists.txt`, `tests/CMakeLists.txt`, `tests/tst_captureimport.cpp:121`, `:145` (`const std::atomic_bool *`).

**Interfaces:**
- Consume: `RustCaptureReader`, `OstCapture::*`, `openErrorText()` y `dumpImport()` (Fase 2).
- Produce (lo usan OST-112 y OST-113):
  ```cpp
  // common/capture/packetsource.h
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
      bool next(QByteArray &data) override;   // a packet of a non-Ethernet interface is an error, as in importCapture()
      QString error() const override;
  };
  // common/pdmlreader.h: source_ takes the place of pcap_, including as the flag of :262, :326, :333
  bool read(QIODevice *device, PacketSource *source = nullptr, const std::atomic_bool *stop = nullptr);
  ```
- **`LegacyPacketSource`**, privado en `pcapfileformat.cpp`, envuelve `readPacket()` y, como hoy, ignora su resultado. Así "Use the previous importer" da exactamente lo de 1.3.0.
- **Errores de `PdmlReader`:** si la fuente falla o se acaba, llama a `raiseError()`. El texto es "packet %1 of the PDML is not in the capture" o el error de la fuente, y `PcapFileFormat` lo añade a `error`.
- **`StreamFileFormat::stop_` y `SessionFileFormat::stop_`** pasan a `std::atomic_bool` (M5).
- **`runTshark()` (M1)**, privado en `pcapfileformat.cpp`; lo usan la ruta PDML (las dos), la conversión (OST-112) y DoDiff hasta OST-113:
  ```cpp
  // Runs tshark with args and its stdout in outputFile. Checks stop_ every
  // 100 ms and kills tshark when it is set. False when tshark cannot start,
  // is cancelled or exits with a code other than 0; then error has the
  // exit code and the first 20 lines of its stderr
  bool runTshark(const QStringList &args, const QString &outputFile, QString &error);
  ```
  Si tshark falla, la ruta PDML hace lo mismo que hoy (`goto _non_pdml`): sigue por la ruta directa, y ahora el aviso lleva el código y el stderr.
- **`faketshark`** se compila con `add_executable`, sin `add_test`. `tst_pdmlimport` recibe su ruta con `target_compile_definitions(... FAKE_TSHARK="$<TARGET_FILE:faketshark>")`. Con la variable de entorno `FAKE_TSHARK_MODE=sleep` espera 60 s; con `fail`, escribe "boom" en stderr y sale con 2.
- **`PcapFileFormat::open()`** con `RustPreview` y `ViaPdml` toma una ruta nueva, `openPdmlWithRust()`:
  1. abre `RustPacketSource` sobre el archivo original, de modo que los errores de abrir y de enlace salen antes de lanzar tshark;
  2. lanza tshark sobre ese mismo archivo, con los argumentos de `:340-344` (tshark lee gzip y PCAPNG por sí mismo);
  3. llama a `PdmlReader::read()` con la fuente.
  
  Sin gzip ni conversión. En Preview, un formato que Rust no lee da el error de Rust; el respaldo de conversión llega en OST-112. El bloque de DoDiff (`:377-552`) pasa sin cambios a un método privado, `bool diffWithOriginal(const QString &fileName, const OstProto::StreamConfigList &streams, QString &error)`, que llaman las dos rutas PDML.
- **Diálogo:** `ViaPdml` ya no desactiva `rustPreview`, pero sí desactiva `compareWithLegacy`, que solo vale para la ruta directa.

- [ ] **Paso 1: fixtures, antes de tocar el código.**
  - Desde `tests/corpus`, con `TZ=UTC` y rutas relativas:
    ```
    tshark -r<captura> -otcp.desegment_tcp_streams:FALSE -Tpdml > pdml/<captura>.pdml
    ```
  - Escribir `pdml/pcap-le-usec.pcap.txt` con `dumpImport()` de la ruta PDML actual (`{ViaPdml:true, DoDiff:false}`, con tshark), mediante `OST_CORPUS_WRITE_REFERENCES=1`.
  - Comprobar con `git grep -n -i "C:/\|/home/\|Users\|hora\|standard time" tests/corpus/pdml` que no queda ninguna ruta absoluta ni el nombre de una zona horaria local (el atributo `capture_file` lleva solo el nombre).
- [ ] **Paso 2: tests que fallan** (`tst_pdmlimport`; ninguno necesita tshark):
  - **`pdmlRustSourceMatchesLegacy`:** `PdmlReader` con el PDML de `pcap-le-usec.pcap` y `RustPacketSource` sobre la captura da 3 streams, y `dumpImport()` es igual a `pdml/pcap-le-usec.pcap.txt`.
  - **`pdmlGzipMatchesPlain`:** el PDML de `pcapng-le-single.pcapng` con la fuente sobre `.pcapng` y sobre `.pcapng.gz` da el mismo `dumpImport()`. La ruta de gzip apunta a un archivo que no existe.
  - **`pdmlMorePacketsThanCaptureFails`:** con una copia de la captura cortada tras el segundo paquete (los 186 primeros bytes: cabecera de 24 bytes, 16+60 y 16+70), `read() == false` y `errorString().contains("packet 3")`.
  - **`sourceErrorFailsPdmlImport`:** con una copia cortada a 220 bytes (la cabecera del tercer paquete completa, 18 de sus 1514 bytes), `errorString()` contiene "Truncated packet data".
  - **`nonEthernetSourceFails`:** `RustPacketSource` sobre `pcapng-linktype-105-used.pcapng`: `next()` es false y `error()` contiene "105".
  - **`cancelStopsTshark` (M1):** con la ruta de tshark en `faketshark` y `FAKE_TSHARK_MODE=sleep`, `openAsync()` de `pcap-le-usec.pcap` por PDML y `cancel()` a los 300 ms. La importación termina antes de 3 s (`QTRY_VERIFY_WITH_TIMEOUT(..., 3000)`).
  - **`tsharkFailureIsReported` (M1):** con `FAKE_TSHARK_MODE=fail`, `open()` por PDML devuelve true con los 3 streams de la ruta directa, y `error` contiene "boom" y "2".
  - **En `tst_pcapimportoptions`:**
    - `pdmlKeepsRustPreviewEnabled`: con `viaPdml` marcada, `rustPreview` sigue activa y `compareWithLegacy` no;
    - `acceptStoresOptions`, ampliado.
- [ ] **Paso 3:** comprobar que fallan (falta `packetsource.h`).
- [ ] **Paso 4:** implementar las interfaces de arriba.
- [ ] **Paso 5:** con tshark presente (en este PC), `tst_capturecorpus` gana una fila `pdmlRustMatchesLegacy` por cada PCAP clásico del corpus que importe bien (`QSKIP` sin tshark). Por la ruta PDML, la Rust y la antigua deben dar el mismo `dumpImport()`.
- [ ] **Paso 6:** ctest completo en Windows Release y Debug y en WSL `linux-release`, `linux-clang-release` y `linux-asan`: 41 de 41.
- [ ] **Paso 7:** commit `feat: PacketSource; PDML import reads packets through the Rust reader in Preview`.

---

### Tarea OST-112: Rust como importador preferido (etapa C; F-02; condiciones 1, 2, 4, 6 y 7)

**Archivos:**
- Modificar:
  - `common/pcapfileformat.{h,cpp}` y `common/pcapfileimport.ui`;
  - `common/capture/captureimport.cpp`, `common/capture/capturetiming.h` y `common/capture/rustcapturereader.cpp`;
  - `common/streamfileformat.cpp:48-63`;
  - en `tests/`: `tst_pcapimport.cpp`, `tst_pcapimportoptions.cpp`, `tst_capturecorpus.cpp`, `tst_captureimport.cpp` y `tst_rustcapturereader.cpp`;
  - `tests/corpus/rust/pcapng-fcslen.pcapng.txt` y `tests/corpus/expected-differences.txt` (E7, el FCS declarado);
  - en `docs/next/`: `IMPORT_COMPATIBILITY_REPORT.md`, `CAPTURE_FORMAT_SUPPORT.md`, `FINDINGS-1.3.0.md` (F-02, F-04 y F-06) y `SECURITY_MODEL.md`;
  - `README.md`.

**Interfaces:**
- **Opciones:**
  - `RustPreview` desaparece y entra `UseLegacyImporter` (false por defecto), que vale para las dos rutas;
  - `CompareWithLegacy` sigue, y solo vale para la ruta directa sin `UseLegacyImporter`.
- **Diálogo:**
  - `rustPreview` pasa a `useLegacyImporter`, con el texto "Use the previous importer" y un tooltip: el de 1.3.0, que necesita gzip para `.gz` y tshark para PCAPNG; se mantiene durante una release;
  - `compareWithLegacy` pasa a "Compare with the previous importer", activa solo si `!viaPdml && !useLegacyImporter`.
- **`open()` sin `UseLegacyImporter`:**
  - con `ViaPdml`: `openPdmlWithRust()`;
  - sin `ViaPdml`: `openWithRust()`.
  - **Formato que Rust no lee** (`NotACapture`): si tshark arranca, `convertToStandardPcap()` escribe un PCAP temporal con `runTshark()` (M1: mira el código de salida y se puede cancelar), Rust lee ese PCAP y tshark sigue usando el original. Si tshark no arranca, el error es "%1 is not a PCAP or PCAPNG file; other formats are converted with tshark, which could not be started: %2".
- **FCS:**
  ```cpp
  // capturetiming.h: the FCS bytes a capture declares (fcsLen > 0) are not
  // imported; the stream gets its own 4-byte FCS, as with captures without one
  constexpr quint32 importedContentLen(quint32 capturedLen, int fcsLen);  // capturedLen - fcsLen if 0 < fcsLen <= capturedLen, else capturedLen
  constexpr quint32 importedFrameLen(quint32 capturedLen, int fcsLen);    // importedContentLen() + 4
  ```
- **Ruta del archivo:** `RustCaptureReader::open()` rechaza un `fileName` con un sustituto UTF-16 suelto antes de llamar a Rust, con `ErrorCode::Io` y el texto "The file name has a character that cannot be converted to UTF-8".
- **Filtro de abrir:** `PCAP (*.pcap *.pcapng *.pcap.gz *.pcapng.gz)`.

- [ ] **Paso 1 (Opus): puertas antes de cambiar el valor por defecto.**
  - **Condición 4:** `gh run list --workflow fuzz.yml --branch main` sin ninguna ejecución fallida desde el merge.
  - **Condición 6:**
    - `captureimporttool bench` con `1g.pcap` en WSL `linux-release` (3 medidas por importador);
    - `captureimporttool compare` con las capturas reales que tú quieras dar. No se versionan, y necesitan tu permiso. Si no hay ninguna, el informe lo dice.
  - Resultados en `IMPORT_COMPATIBILITY_REPORT.md`.
- [ ] **Paso 2: tests que fallan.**
  - **`tst_pcapimport`:** la fila `legacy` pone `UseLegacyImporter: true` y la fila `rust` usa las opciones por defecto. Los 28 casos, con sus aserciones, no cambian.
  - **`tst_pcapimportoptions`:**
    - `previousImporterOffByDefault`;
    - `compareNeedsDirectRust`: con `viaPdml` marcada, o con `useLegacyImporter` marcada, `compareWithLegacy` queda desmarcada y desactivada;
    - `acceptStoresOptions`;
    - `openFiltersOfferPcapng`: `StreamFileFormat::supportedFileTypes(kOpenFile)` contiene `*.pcapng`.
  - **`tst_captureimport`:**
    - `frameLenFollowsDeclaredFcs`, que sustituye a `frameLenAddsFcs`: filas `(60,-1)→64`, `(60,0)→64`, `(64,4)→64`, `(3,4)→7`, comprobando además `importedContentLen`;
    - `declaredFcsIsNotImportedTwice`: con `pcapng-fcslen.pcapng`, cada stream tiene un contenido de `caplen − 4` bytes, iguales a los primeros del paquete, y `frame_len == caplen`;
    - `unknownFormatWithoutTsharkSaysWhy`: con la ruta de tshark en un archivo inexistente y `pcapng-not-a-capture.pcapng`, el error contiene "not a PCAP or PCAPNG" y "tshark";
    - `unknownFormatConvertedByTshark`: con `QSKIP` sin tshark, el test genera un snoop (`tshark -r pcap-le-usec.pcap -F snoop -w <temp>`) y lo importa con las opciones por defecto sin PDML; da 3 streams con el mismo contenido que `pcap-le-usec.pcap`.
  - **`tst_rustcapturereader`:** `unpairedSurrogatePathFails`. `QString` con `QChar(0xD800)` en el nombre: `open()` es false con `code == Io` y el texto de arriba.
  - **`tst_capturecorpus`:**
    - `legacyMatchesReference` pone `UseLegacyImporter: true`;
    - `rustMatchesReference` usa las opciones por defecto (con `ViaPdml:false`);
    - la referencia de `pcapng-fcslen` cambia y `expected-differences.txt` gana la línea `pcapng-fcslen.pcapng E7 declared FCS not imported`.
- [ ] **Paso 3:** comprobar que fallan.
- [ ] **Paso 4:** implementar.
- [ ] **Paso 5:** ctest completo en las cinco configuraciones: 41 de 41.
- [ ] **Paso 6 (Opus, con tu aprobación): prueba en la app real** por UIA, sin tráfico, como la de OST-106:
  - estados del diálogo;
  - importar `pcapng-le-single.pcapng.gz` con las opciones por defecto (PDML), con tshark: 3 streams, y sin que se lance gzip;
  - lo mismo con PDML desmarcada;
  - "Use the previous importer" con un `.pcap`: los mismos streams que en 1.3.0.
- [ ] **Paso 7:** commit `feat: the Rust reader is the preferred PCAP importer; the previous one stays as a fallback`.

---

### Tarea OST-113: comparador interno en lugar de DoDiff (awk y diff)

**Archivos:**
- Crear `common/capture/framediff.{h,cpp}` y `tests/tst_framediff.cpp`.
- Modificar:
  - `common/pcapfileformat.cpp`: el cuerpo de `diffWithOriginal()`;
  - `common/ostprotolib.{h,cpp}`: `setExternalApplicationPaths(tshark, gzip)`;
  - `client/preferences.{ui,cpp}`: quitar los campos de diff y awk;
  - `client/settings.h` (`DiffPath`, `AwkPath`) y `client/main.cpp:117-121`;
  - los tests que pasan cuatro rutas (`tst_capturecorpus.cpp:144-147` y `tests/captureimporttool.cpp`);
  - `docs/next/SECURITY_MODEL.md` y `README.md`.

**Interfaces:**
```cpp
// common/capture/framediff.h
// The frame save() writes for a stream, before its snaplen cut:
// frameValue() of frame 0, frameProtocolLength(0) bytes long
QByteArray importedFrame(const OstProto::Stream &stream);
struct FrameDiff { int compared = 0; int differing = 0; QString details; };
// Packet by packet and in order, the captured bytes of original against
// importedFrame() of each stream. details: one line per differing packet,
// "packet N: X bytes in the capture, Y imported, first difference at offset Z",
// the first 50, each at most 300 characters; a count mismatch is one more line
FrameDiff compareFrames(PacketSource &original, const OstProto::StreamConfigList &imported);
```
- **`diffWithOriginal()`:**
  - abre la fuente que toque (`RustPacketSource`, o `LegacyPacketSource` con `UseLegacyImporter`) y llama a `compareFrames()`;
  - si `differing > 0`, añade el texto de hoy (`:548`), `"\n\n\n\n"` y `details`;
  - si la fuente falla, añade "<p>The capture could not be read again for the diff: %1</p>".
- **Sin awk ni diff en ninguna ruta.** gzip sigue solo para el importador antiguo, hasta OST-115.

- [ ] **Paso 1: tests que fallan** (`tst_framediff`):
  - `identicalFramesHaveNoDiff`: los streams de `importCapture()` sobre `pcap-le-usec.pcap` frente a `RustPacketSource` del mismo archivo dan `compared == 3` y `differing == 0`;
  - `changedByteIsReported`: con el byte de índice 10 del stream 2 cambiado, `differing == 1` y `details` contiene "packet 2" y "offset 10";
  - `missingStreamIsReported`: si se quita el último stream, `details` contiene "packet 3";
  - `detailsAreBounded`: 3000 paquetes todos distintos (una captura generada en `QTemporaryDir`) dan como mucho 51 líneas, cada una de 300 caracteres como mucho;
  - `importedFrameMatchesSave`: para los streams de `pcap-le-usec.pcap`, `importedFrame()` coincide con los bytes de cada paquete que escribe `save()`.
- [ ] **Paso 2:** comprobar que fallan.
- [ ] **Paso 3:** implementar. `save()` pasa a usar `importedFrame()`.
- [ ] **Paso 4:** con tshark (`QSKIP` sin él), una fila de `tst_capturecorpus` importa `pcap-le-usec.pcap` por PDML con DoDiff y deja `error` vacío.
- [ ] **Paso 5:** ctest completo en las cinco configuraciones: 42 de 42. `git grep -n "awkPath\|diffPath"` sin resultados en el código.
- [ ] **Paso 6:** commit `feat: internal frame comparison replaces the awk and diff of DoDiff`.

---

### Tarea OST-114: escritor Rust, contrato v2 y exportación PCAP/PCAPNG (CAP-010)

**Archivos:**
- Crear:
  - `rust/crates/ost-capture/src/writer.rs` y `rust/crates/ost-capture/tests/writer.rs`;
  - `rust/fuzz/fuzz_targets/write_roundtrip.rs` (M3);
  - `common/capture/rustcapturewriter.{h,cpp}`;
  - `tests/tst_pcapexport.cpp` y `tests/corpus/export/streams-3.pcap`.
- Modificar:
  - `rust/crates/ost-capture/src/lib.rs` y `error.rs` (`InvalidExportPacket`);
  - `rust/crates/ost-capture/src/reader.rs` (M4: `size_buf()`, `:250-256`, `:460`, `:516`);
  - `rust/fuzz/Cargo.toml`, `.github/workflows/fuzz.yml` (M3: 10 minutos más al día) y `docs/next/FUZZING_REPORT.md` (M3 y M4);
  - `rust/crates/ost-ffi/src/lib.rs` (el contrato v2);
  - `common/capture/capturetypes.h` y `common/capture/rustcapturereader.{h,cpp}` (`kCaptureFfiVersion`);
  - `common/pcapfileformat.cpp` (`save()`) y `common/streamfileformat.cpp` (filtro `PCAPNG (*.pcapng)` al guardar);
  - `common/CMakeLists.txt` y `tests/CMakeLists.txt`;
  - en `docs/next/`: `FFI_CONTRACT.md` (v2), `CAPTURE_FORMAT_SUPPORT.md` (exportación y lo que no se conserva) y `FINDINGS-1.3.0.md` (F-06 en la exportación);
  - `README.md`.

**Interfaces:**
```rust
// ost-capture
pub struct WriterOptions { pub format: Format, pub link_type: u32, pub snaplen: u32 }
pub struct CaptureWriter<W: Write> { /* ... */ }
impl CaptureWriter<BufWriter<File>> { pub fn create(path: &Path, options: WriterOptions) -> Result<Self, CaptureError>; }
impl<W: Write> CaptureWriter<W> {
    pub fn new(out: W, options: WriterOptions) -> Result<Self, CaptureError>;      // tests, in memory
    pub fn write_packet(&mut self, seconds: i64, nanos: u32, original_len: u32, data: &[u8]) -> Result<(), CaptureError>;
    pub fn finish(self) -> Result<W, CaptureError>;
}
```
```cpp
// common/capture/rustcapturewriter.h
class RustCaptureWriter {
public:
    RustCaptureWriter(); ~RustCaptureWriter();        // pimpl: std::optional<rust::Box<...>>
    bool create(const QString &fileName, OstCapture::Format format, quint32 snapLen, OstCapture::Error &error); // Ethernet
    bool write(qint64 seconds, quint32 nanos, quint32 originalLen, const QByteArray &data, OstCapture::Error &error); // a batch every 1024 packets or 4 MiB
    bool finish(OstCapture::Error &error);
};
```
- **`save()`:**
  - el formato se elige por la extensión: `.pcapng` (sin distinguir mayúsculas) da PCAPNG, y cualquier otra, PCAP. `streamswidget.cpp:489-494` ya añade la extensión del filtro elegido;
  - frames con `importedFrame()`, y tiempos y `origLen` como hoy (`:801-834`);
  - **snaplen del archivo (M2):** 65535 si todas las tramas caben, con los mismos bytes que hoy; si alguna es más larga, 262144 (`kMaxImportSnapLen`), sin cortar nada. `save()` tiene todos los streams antes de escribir la cabecera. Una trama de más de 262144 bytes da error, no se corta;
  - ya no escribe con `fd_`;
  - cualquier error de escritura devuelve false, con el texto.

- [ ] **Paso 1: referencia del PCAP de hoy, antes de tocar nada.** Un test temporal (o `captureimporttool`) guarda, con el `save()` actual y un `PcapFileFormat` recién creado, 3 streams fijos en `tests/corpus/export/streams-3.pcap`, y se versiona. El brief fija los 3 streams: 60, 61 y 1514 bytes, con tasas 1000, 2000 y ninguna.
- [ ] **Paso 2: tests que fallan.**
  - **Rust (`tests/writer.rs`):**
    - `pcap_round_trip` y `pcapng_round_trip`: escribir 3 paquetes de 60, 61 y 1514 bytes con tiempos en ns y leerlos con `CaptureReader::from_bytes` da los mismos datos, `caplen`, `origlen`, `seconds` y `nanos`, `link_type` 1 y, en PCAPNG, `ts_exponent == 9`;
    - `pcapng_padding_is_zero`;
    - `negative_timestamp_is_rejected` e `oversized_packet_is_rejected` (262145 bytes), los dos con `InvalidExportPacket`;
    - `failed_writer_stays_failed`.
  - **Rust, M4 (test de unidad en `reader.rs`, con acceso privado):** `short_file_with_huge_declared_block_allocates_little`. 64 bytes que declaran un bloque de 16 121 876 bytes dan el mismo error que hoy, y la capacidad del búfer queda en 1 MiB como mucho. Los tests de corpus y de límites siguen igual.
  - **`ost-ffi`:** `version_is_two`, `writer_panic_poisons`, `create_in_missing_dir_reports_io`.
  - **C++ (`tst_pcapexport`):**
    - `pcapOutputIsUnchanged`: los mismos 3 streams dan los mismos bytes que `streams-3.pcap`;
    - `pcapByteOrderDoesNotDependOnLastImport`: el mismo `PcapFileFormat` importa `pcap-le-usec.pcap` y luego guarda los 3 streams; el resultado es igual a `streams-3.pcap`;
    - `pcapngRoundTrip`: guardar como `.pcapng` y abrir con las opciones por defecto, sin PDML, da `compareStreamLists(...).differing == 0` frente a la vuelta por `.pcap`;
    - `exportToUnwritablePathFails`: una carpeta inexistente da false y el error no está vacío;
    - `exportEmptyStreamListIsValid`: el archivo se abre y tiene 0 paquetes;
    - `longFrameIsNotCut` (M2): un stream de 70000 bytes guardado como `.pcap` y como `.pcapng` y abierto otra vez tiene sus 70000 bytes, y el snaplen del archivo es 262144;
    - `saveFiltersOfferPcapng`;
    - `unpairedSurrogatePathFails` para el escritor.
  - **`tst_rustffi`:** `versionIsTwo`.
- [ ] **Paso 3:** comprobar que fallan.
- [ ] **Paso 4:** implementar el escritor, el bridge (con `guarded()` y el estado envenenado, como el lector), el adaptador y `save()`.
- [ ] **Paso 5:** cargo fmt, clippy `-D warnings`, test y deny en Windows y WSL; los avisos de terceros sin cambios (`rust.yml`).
- [ ] **Paso 6, fuzzing (M3 y M4).** En WSL, con el nightly fijado de `fuzz.yml` y el cargo-fuzz de OST-104 (si ya no están, te pido instalarlos otra vez):
  - **M3, `write_roundtrip`:** de los bytes de entrada salen una lista de paquetes y un formato. Lo que el escritor acepta, el lector lo lee igual; lo que rechaza da `InvalidExportPacket`; ningún pánico. Una ejecución local de 1 hora y un paso de 10 minutos en `fuzz.yml`.
  - **M4:** repetir la medida de la entrada más lenta de `read_capture` y anotarla en `FUZZING_REPORT.md`, junto al resultado de `write_roundtrip`.
- [ ] **Paso 7:** ctest completo en las cinco configuraciones: 43 de 43.
- [ ] **Paso 8:** commit `feat: Rust capture writer (bridge v2); export streams as PCAP or PCAPNG`.

---

### PR 1 y release 1.3.0-custom.2 (Opus, con tu aprobación en cada paso)

- [ ] **PR 1:** push y PR de `worktree-next-fase2b` con OST-111 a OST-114. CI en verde; merge con tu decisión.
- [ ] **Release**, siguiendo `CLAUDE.md`, "Release":
  - `cmake --install` en `out/release-dist/1.3.0-custom.2`;
  - comprobar que la distribución lleva `THIRD-PARTY-NOTICES.txt`, que `drone.exe` no tiene Rust y que `ostinato.exe` abre un `.pcapng.gz` sin gzip;
  - `make_release.py`: zip, NuGet, SBOM con las crates y `SHA256SUMS`;
  - tag anotado `v1.3.0-custom.2` sobre el merge de `main`;
  - `gh release create` y push al NuGet, con el token de `write:packages`, que te pido entonces;
  - las notas, en inglés, dicen qué cambia por defecto y cómo volver al importador anterior.

---

### Tarea OST-115: retirar el importador anterior (etapa D), después de la release

**Archivos:**
- Modificar:
  - `common/pcapfileformat.{h,cpp}`: fuera la ruta directa antigua (`:557-614`), `readPacket()`, `LegacyPacketSource`, el `QProcess` de gzip (`:191-231`), la ruta PDML antigua, `fd_` si ya nadie lo usa, `UseLegacyImporter`, `CompareWithLegacy` y la parte de comparación de `openWithRust()`;
  - `common/pcapfileimport.ui`;
  - `common/ostprotolib.*`, `client/preferences.*`, `client/settings.h` y `client/main.cpp`: fuera la ruta de gzip;
  - en `tests/`: `tst_pcapimport.cpp` (fuera la fila `legacy`), `tst_capturecorpus.cpp` (fuera `legacyMatchesReference`, `referencesAgree` y `pdmlRustMatchesLegacy`), `tst_pdmlimport.cpp` y `tst_pcapimportoptions.cpp`;
  - `tests/captureimporttool.cpp`: queda `bench <archivo>`, sin `compare` ni `--importer`.
- Borrar `tests/corpus/legacy/` y `tests/corpus/expected-differences.txt`.
- Documentos:
  - `README.md` y `CLAUDE.md`;
  - en `docs/next/`: `IMPORT_COMPATIBILITY_REPORT.md` (una nota de que es histórico), `FINDINGS-1.3.0.md` (F-02 y F-04 cerrados), `SECURITY_MODEL.md` y `ARCHITECTURE.md`.
- **Se queda `convertToStandardPcap()`**, como respaldo para otros formatos (decisión 2).

- [ ] **Paso 1:** test que falla, `tst_pcapimportoptions::noPreviousImporterOption`: el diálogo ya no tiene `useLegacyImporter` ni `compareWithLegacy`.
- [ ] **Paso 2:** borrar lo de arriba y comprobar `git grep -n "readPacket\|gzipPath\|UseLegacyImporter\|CompareWithLegacy\|LegacyPacketSource"`, sin resultados en el código.
- [ ] **Paso 3:** ctest completo en las cinco configuraciones: todos en verde, con los mismos ejecutables que tras OST-114.
- [ ] **Paso 4:** commit `refactor: retire the previous PCAP importer (gzip process, readPacket)`. Push y PR 2 con tu aprobación.

---

## Comandos de verificación

Los de la Fase 2 (`docs/superpowers/plans/2026-12-10-ostinato-next-fase2-rust-capture.md`, "Comandos de verificación"), y además:

```powershell
git grep -n "awkPath\|diffPath"                          # sin resultados tras OST-113
git grep -n "readPacket\|gzipPath\|UseLegacyImporter"   # sin resultados en el código tras OST-115
gh run list --workflow fuzz.yml --branch main            # OST-112, condición 4
```

## Aprobaciones que necesito de ti

1. **El brief de OST-112**, porque cambia el comportamiento por defecto (tabla del plan maestro, `:291`), y **el de OST-114**, porque cambia el contrato del bridge.
2. **Capturas reales** para las medidas de OST-112, sin versionar. También puedes decidir que no las hay.
3. **La prueba en la app real** de OST-112, sin tráfico.
4. **Los dos push y PR**, y los merges.
5. **La release 1.3.0-custom.2:** tag, GitHub Release y NuGet, con el token de `write:packages`.
6. **El escritor PCAP en Rust** (decisión 3 ampliada). Si prefieres que solo el PCAPNG vaya en Rust, el `save()` PCAP de C++ se queda y gana solo las comprobaciones de error, un `QDataStream` propio en big endian y M2.
7. **Las mejoras M1 a M7**, o las que elijas.
8. **M7, tshark de Ubuntu:**
   - en WSL: `sudo apt-get install tshark`;
   - en la CI de Linux: el mismo paquete en `linux-release`.
   
   Sin M7, las filas que necesitan tshark solo corren en este PC.

Fuera de M7 no hay descargas, ni instalaciones, ni dependencias nuevas.

## Riesgos

| Riesgo | Prob. | Mitigación |
|---|---|---|
| tshark tolera archivos que Rust rechaza, y la importación PDML falla donde antes salía a medias | Media | Es lo buscado (F-04): error con "packet N". El respaldo de una release y las condiciones 2 y 3 lo cubren |
| El PCAP exportado cambia sin querer, en el orden de bytes o los tiempos | Media | Referencia `streams-3.pcap` generada antes del cambio; tests byte a byte, también tras importar un PCAP little endian |
| El contrato v2 rompe el lector | Baja | La API del lector no cambia; `tst_rustcapturereader`, los tests de cargo y la constante única de versión |
| Los PDML de prueba llevan rutas absolutas, la zona horaria local u otros datos personales | Media | Se generan desde `tests/corpus` con rutas relativas y `TZ=UTC`, y se comprueban con `git grep` antes del commit |
| La primera release con Rust se publica sin avisos o con un SBOM incompleto | Baja | Comprobación de la distribución y del SBOM antes del tag |
| Scripts que leen los textos de error antiguos | Baja | Condición 2 aceptada; los textos compartidos no cambian y el README lo avisa |
| La copia local de `main` tiene cambios sin commitear que se solapan con la fase | Media | El worktree sale de `origin/main`; actualizar esa copia es decisión tuya |
| Con miles de streams, la GUI usa unos 2,1 KiB por paquete (condición 5) | — | Igual que hoy, sin regresión; queda fuera de alcance |
| M1: matar tshark en Windows deja el archivo temporal a medias o un proceso vivo | Baja | `QProcess::kill()` y `waitForFinished()`; `QTemporaryFile` lo borra; `cancelStopsTshark` comprueba el tiempo |
| M7: el tshark de Ubuntu da otra salida que el de Windows en alguna fila | Media | Se comprueba antes en WSL; esas filas quedan en `QSKIP` en la CI, con el motivo |
| M6: un push a una rama sin PR ya no lanza la CI | Baja | `workflow_dispatch` sigue disponible; los PR la lanzan |

## Complejidad

**Media-alta.** Unas 2,5-3,5 semanas con la revisión de Opus. El plan maestro da 1,5-2,5 semanas para la 2b; el escritor en Rust y las mejoras M1-M7 añaden unos 4 días.

| Tarea | Estimación |
|---|---|
| Paso 0, con M6 y M7 | 1 día |
| OST-111, con M1 y M5 | 4-5 días |
| OST-112 | 3-4 días, más las medidas |
| OST-113 | 2 días |
| OST-114, con M2, M3 y M4 | 5-6 días, más 1 h de fuzzing |
| Release | 1 día |
| OST-115 | 2 días |

## Aceptación

- [ ] OST-111 a OST-115 commiteadas, cada una con su brief, el PASS de Opus y su entrada en `.claude/orchestrator-log.md`.
- [ ] Con las opciones por defecto, la importación lee PCAP, PCAPNG y gzip con Rust, por PDML y por la ruta directa, sin lanzar gzip ni la conversión de tshark. tshark solo disecciona.
- [ ] DoDiff sin awk ni diff (aceptación de la 2b en el plan maestro).
- [ ] Exportación PCAP idéntica byte a byte a la de un `PcapFileFormat` recién creado, sea cual sea la última importación, y PCAPNG con ida y vuelta por el lector (CAP-010).
- [ ] La release 1.3.0-custom.2 publicada sin regresiones: CI verde en Windows, Linux (GCC, Clang y ASan) y Rust, más la comprobación de la distribución. "Use the previous importer" y "Compare" están disponibles en esa release.
- [ ] Tras OST-115, sin `readPacket` ni el proceso gzip. F-02 y F-04 cerrados y F-06 con política explícita.
- [ ] Mejoras M1 a M7 hechas, cada una con su test o su comprobación, o descartadas con tu decisión.
  - Con M1, Cancel para tshark.
  - Con M2, ninguna trama se corta al exportar.
  - Con M3, `write_roundtrip` corre en `fuzz.yml` sin hallazgos.
  - Con M6, cada workflow corre una vez por commit de un PR.
- [ ] Condiciones del informe:
  - la 1, en OST-111 y OST-112;
  - la 2, aceptada en OST-112;
  - la 3, con el respaldo durante una release;
  - la 4 y la 6, como puertas de OST-112;
  - la 5, fuera de alcance y documentada;
  - la 7, en OST-112.
- [ ] Ningún dato personal ni cambio del About en los commits.

## Fuera de alcance

- **La memoria de las importaciones grandes y un límite de streams** (condición 5): pide otra representación, en la Fase 3.
- La política FCS en la ruta PDML, que la decide la disección.
- **Leer el PDML de tshark sin archivo temporal.** El PDML puede ocupar en disco varias veces lo que ocupa la captura, igual que hoy. Ver "Descartadas".
- El inspector Rust (R5), Rust en `drone`, BPF y la edición de varias capturas (CAP-011).
