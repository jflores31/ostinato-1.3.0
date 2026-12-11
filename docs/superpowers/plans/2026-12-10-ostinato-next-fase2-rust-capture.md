# Fase 2 de Ostinato Next: Rust Capture Core en modo Preview — plan de implementación

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking. En este repo el ciclo es el de `CLAUDE.md` ("AI workflow"): scout Haiku → brief → aprobación → implementer Sonnet con TDD → revisión de Opus → commit y log.

**Goal:** un lector PCAP/PCAPNG en Rust (`ost-capture`), conectado a la GUI por un bridge CXX (`ost-ffi`), que importa streams en modo Preview (opción que el usuario marca; el importador actual sigue por defecto) y se compara con el importador actual en un corpus propio.

**Architecture:** `ost-capture` es Rust puro y sin `unsafe`: lee PCAP y PCAPNG con pcap-parser y gzip con flate2, en lotes acotados. `ost-ffi` es el único staticlib, enlazado por Corrosion en `ostprotogui`, que solo enlazan `ostinato` y los tests (`drone` enlaza `ostproto` y no `ostprotogui`: `server/CMakeLists.txt:63-71`, así que queda sin Rust). En C++, `common/capture/` aísla el header generado (`RustCaptureReader`) y convierte los lotes en `OstProto::Stream` con las mismas reglas que el importador actual (`CaptureImportService`).

**Tech Stack:** Rust 1.100.1 (edition 2024, MSRV 1.88), cxx/cxx-build 1.0.205, pcap-parser 0.17.0, flate2 1.1.11, Corrosion 0.6.1, CMake 3.25, Qt 6.12.1, protobuf 3.21.12 (`MessageDifferencer`), Qt Test + CTest, `cargo test`, clippy, rustfmt, cargo-deny, cargo-about, cargo-fuzz (nightly, solo en WSL).

**Spec:**
- Plan maestro de la sesión de orquestación (`revisa-todo-el-c-digo-structured-milner.md`, en la carpeta de planes de Claude Code, fuera del repo): tablas "Fase 2" (`:276-285`) y "Fase 2b" (`:287-293`), "Reescritura de módulos en Rust" (`:367-408`) y "Global Constraints" (`:450-458`).
- Plan maestro v1.8 (`D:\Proyectos\ostinato-next-orchestrator-kit\Plan_Maestro_Ostinato_Next_2026_v1.8.docx`): §10 (diseño), §11 (contrato FFI), §12 (integración), §15.1-15.4 (pruebas), §16.1 (pasos 6-10), §22.3-22.4 y Anexo C (aceptación).

## Contexto

La Fase 1 (OST-001 a OST-037) está en `main` desde el 2026-12-10 (`70a27f5`, PR #1). El importador PCAP actual (`common/pcapfileformat.cpp`, 798 líneas) ya no reserva 4 GiB ni lee fuera del buffer (OST-002), pero:
- descomprime gzip con un proceso externo y un temporal sin límite (F-02, `:120-153`);
- convierte PCAPNG con `tshark` (`:194-219`, `:612-638`);
- y fija `frame_len = inclLen + 4` (F-06, `:515`).

En este PC no hay `tshark` ni `gzip` en Windows; en WSL solo `gzip`. Por eso, en Windows, hoy un PCAPNG o un `.pcap.gz` no se pueden importar. El plan maestro exige un plan propio de la Fase 2 antes de empezarla (`:1125`).

El resultado esperado:
- un importador en Rust que lee PCAP, PCAPNG y gzip sin procesos externos y con memoria acotada;
- probado con un corpus propio y 24 h de CPU de fuzzing;
- visible en la GUI como opción Preview, con una comparación con el importador actual;
- un informe diferencial que diga si el importador Rust puede ser el preferido en la Fase 2b.

Estado del entorno (comprobado el 2026-12-10, solo lectura):
- Windows: sin `rustup`, `cargo` ni `rustc`; sin `tshark` ni `gzip`.
- WSL Ubuntu: sin Rust; tiene `clang`, CMake 3.28.3 y `gzip`, 12 CPUs y 951 GB libres.

Actualización del 2026-12-10, al empezar la ejecución: el usuario instaló en Windows Rust 1.100.1 (`stable-x86_64-pc-windows-msvc`, en `%USERPROFILE%\.cargo\bin`) y `tshark` 5.0.0 (`C:\Program Files\Wireshark`); `gzip` 1.15 y `awk` 5.4.2 son los de Git for Windows (`C:\Program Files\Git\usr\bin`). Ninguno de los tres está en el `PATH`. WSL sigue sin Rust ni `tshark`. Por eso las referencias legacy de OST-102 se generan en Windows, con todas las herramientas.

## Global Constraints

- **Toolchain:** Rust **1.100.1** fijado en `rust-toolchain.toml` (componentes `rustfmt` y `clippy`, perfil `minimal`), edition **2024**, `rust-version = "1.88"` (el MSRV de cxx 1.0.205).
- **Crates fijados** con `=`, en `[workspace.dependencies]`:
  - `cxx = "=1.0.205"` y `cxx-build = "=1.0.205"`;
  - `pcap-parser = "=0.17.0"`, sin la feature `serialize`;
  - `flate2 = "=1.1.11"`, con el backend Rust puro (miniz_oxide).
- **Corrosion 0.6.1** (pide CMake ≥ 3.22; el repo pide 3.25, `CMakeLists.txt:1`), descargado por `FetchContent` con `URL_HASH SHA256`.
- `Cargo.lock` versionado y todas las órdenes de cargo con `--locked`.
- **Windows:** target `x86_64-pc-windows-msvc`. **Un único staticlib `ost-ffi`** por binario. En Debug, `corrosion_set_env_vars(... "CXXFLAGS=-MDd")`, para evitar LNK2038 con `/MDd`. `drone.exe` sin Rust.
- **FFI:**
  - cada función del bridge que pueda fallar devuelve `Result` y envuelve su cuerpo en `catch_unwind`; el adaptador C++ captura `rust::Error`;
  - `#![forbid(unsafe_code)]` en `ost-capture`;
  - lints deny `clippy::unwrap_used`, `expect_used`, `indexing_slicing`, `arithmetic_side_effects` y `panic` en el workspace (permitidos en tests, con `clippy.toml`);
  - reservas con `try_reserve` y límites explícitos;
  - sin callbacks de C++ a Rust;
  - no cruzan tipos Qt, Protobuf ni punteros crudos;
  - una llamada por lote, nunca por paquete;
  - `panic = "unwind"` en los perfiles, porque `catch_unwind` no funciona con `abort`.
- **Licencias:** MIT, Apache-2.0 y Zlib son compatibles con GPL-3.0-or-later. Se comprueban con `cargo deny check`, y los avisos de terceros (`cargo about`) se instalan con la distribución desde que `ostinato.exe` contiene Rust (OST-105).
- **Preview:** el importador actual sigue por defecto. Rust solo se usa si el usuario marca la opción, y solo en la ruta directa: con "Intelligent Import (via PDML)" la ruta es la de siempre, porque `PdmlReader` lee con `readPacket()` (`common/pdmlreader.cpp:237`, Fase 2b, OST-111).
- **Reglas del importador que se conservan:**
  - un stream HexDump por paquete, con `pad_until_end=false`;
  - `stream_id` empieza en 1;
  - `num_packets=1` y `is_enabled=true`;
  - `frame_len = captured_len + 4` (`pcapfileformat.cpp:515`);
  - la tasa según la regla de `:519-536` (ver OST-106);
  - el máximo de 262144 bytes por paquete (`PcapFileFormat::kMaxImportSnapLen`, `pcapfileformat.h:63`);
  - `inclLen > snapLen` es un error si `snapLen != 0` (`:498-501`);
  - versión PCAP 2.4 (`:236-238`);
  - solo Ethernet (DLT 1) para crear streams (`:240-244`).
- **Repositorio:**
  - trabajo en un worktree (`superpowers:using-git-worktrees`); los cambios locales del About de `main` no se commitean nunca;
  - un commit por tarea; sin push, PR, tag ni release sin aprobación;
  - las acciones de GitHub se fijan por SHA;
  - archivos nuevos con la cabecera GPL del repo, en `.rs` y `.py` como comentario;
  - sin tráfico de red: todo offline, con fixtures propios.
- **Tests:** Qt Test + CTest (`ost_add_test`, `tests/CMakeLists.txt:4-12`) y `cargo test`. Un test que nunca se ejecutó no cuenta como pasado.

## Review Focus

Entradas que el spec implica y que ningún test cubría; cada una tiene ya su test en la tarea dueña:
1. **Cancelar una importación grande en Preview:** la GUI sigue respondiendo y quedan los streams leídos, como en el importador actual (`:540-549`). Test `cancelStopsBetweenBatches` (OST-106).
2. **Ruta de Windows con espacios y caracteres no ASCII** (`captura ñ 日本.pcap`): Rust la abre como el importador actual. Test `unicodePath` (OST-105).
3. **PCAPNG con longitudes capturadas que no son múltiplo de 4:** el relleno del bloque no entra en el contenido del stream (pcap-parser da el bloque con relleno). Test `pcapng_padding_not_in_data` (OST-103) y la fila `pcapng-odd-lengths` del corpus (OST-102, OST-106).
4. **gzip de varios miembros, truncado o con CRC mala:** se leen todos los miembros; uno truncado o corrupto falla con un error, nunca con una importación parcial callada. Tests `gzip_multi_member_reads_all_members`, `gzip_truncated_is_corrupt` y `gzip_bad_crc_is_corrupt` (OST-103).
5. **PCAPNG con dos interfaces de distinta resolución** (µs y ns) intercaladas: las tasas salen de la diferencia real en nanosegundos, como el importador actual tras `tshark -Fnsecpcap` (`:623`). Tests `rateFollowsLegacyRule` (fila `cross-interface`, OST-106) y `tsresol_binary_and_offset` (OST-103).

## Patrones a imitar

| Categoría | Fuente | Patrón |
|---|---|---|
| Nombres | `client/framecutwarning.h`, `client/richtexticon.cpp` | archivos en minúsculas sin separador; miembros `name_` |
| Errores | `common/pcapfileformat.h:50-51` | `bool open(..., QString &error)`: devuelve false y escribe el texto en `error` |
| Cancelación | `common/pdmlreader.cpp:93`, `common/streamfileformat.h:75` | `bool *stop` que el lector consulta; `stop_` lo pone `cancel()` |
| Progreso | `common/streamfileformat.h:64-67` | señales `status(QString)`, `target(int)` y `progress(int)` (porcentaje) |
| Opciones | `common/pcapfileformat.cpp:52-59, 70-72`, `pcapfileformat.h:65-69` | claves de `QVariantMap` (`ViaPdml`, `DoDiff`); `setImportOptions()` en tests |
| Avisos con detalle | `common/pcapfileformat.cpp:477`, `client/streamswidget.cpp:444-456` | texto, `"\n\n\n\n"` y detalle; `ret && !error.isEmpty()` sale como Warning |
| Logs | `client/portgroup.cpp:708-710`, `client/framecutwarning.h:60-73` | `logWarn(portGroupId, portId, frameCutWarning(...))` |
| Tests | `tests/CMakeLists.txt:4-12`, `tests/tst_pcapimport.cpp:88-116` | `tst_<nombre>.cpp` con `ost_add_test(... SOURCES/LIBS/INCLUDES)`; fixtures en `QTemporaryDir` |
| CI | `.github/workflows/windows.yml:48-64` | acciones por SHA; caché restore/save con clave de hash |
| Presets | `CMakePresets.json:5-21` | Ninja, `binaryDir out/build/${presetName}`, rutas en `cacheVariables` |

## Estructura de archivos

```
rust-toolchain.toml                 1.100.1 + rustfmt + clippy (en la raíz: lo ven cargo, Corrosion y out/build/*)
rust/Cargo.toml, Cargo.lock         workspace (resolver 3), dependencias fijadas, lints, exclude = ["fuzz"]
rust/deny.toml, rust/clippy.toml    licencias y advisories; unwrap/expect/indexing permitidos en tests
rust/about.toml, about.hbs          plantilla de cargo-about
rust/THIRD-PARTY-NOTICES.txt        avisos generados (se instalan con la distribución)
rust/crates/ost-capture/            lector puro: lib.rs, error.rs, model.rs, source.rs (archivo, gzip, límites),
                                    pcap.rs, pcapng.rs, reader.rs; tests/ (corpus, límites, tiempos); examples/scan.rs
rust/crates/ost-ffi/                bridge CXX: build.rs (cxx-build, c++20), src/lib.rs, src/guard.rs
rust/fuzz/                          cargo-fuzz (nightly, fuera del workspace)
cmake/OstRust.cmake                 FetchContent de Corrosion, corrosion_import_crate, target ostcapture_ffi
common/capture/capturetypes.h       tipos de dominio C++ (sin CXX): OstCapture::Info, Interface, PacketMeta, Batch, Error
common/capture/rustcapturereader.*  único archivo que incluye el header generado
common/capture/capturetiming.h      packetRate() e importedFrameLen() (F-06), puros
common/capture/captureimportservice.*  lotes → OstProto::Stream, con las reglas del importador actual
common/capture/streamlistdiff.*     comparación con MessageDifferencer
tools/capture-corpus/make_corpus.py generador determinista del corpus (Python 3, solo stdlib)
tests/corpus/                       capturas, *.expect (verdad del generador), legacy/*.txt y rust/*.txt (referencias),
                                    expected-differences.txt, README.md
tests/corpusdump.h                  volcado canónico de una importación y FNV-1a 64
tests/tst_rustffi, tst_capturecorpus, tst_rustcapturereader, tst_captureimport, tst_pcapimportoptions
tests/captureimporttool.cpp         ejecutable de comparación y benchmark (no es un test de CTest)
docs/next/FFI_CONTRACT.md, CAPTURE_FORMAT_SUPPORT.md, IMPORT_COMPATIBILITY_REPORT.md, FUZZING_REPORT.md
```

## Contrato del bridge CXX (versión 1; lo fija OST-105 y lo usan OST-106 y OST-107)

```rust
#[cxx::bridge(namespace = "ostinato::capture")]
pub mod ffi {
    #[repr(u32)] enum CaptureFormat { Unknown = 0, Pcap = 1, PcapNg = 2 }
    #[repr(u32)] enum ErrorCode {
        None = 0, Io = 1, NoMagic = 2, TruncatedFileHeader = 3, NotACapture = 4,
        UnsupportedVersion = 5, TruncatedPacketHeader = 6, TruncatedPacketData = 7,
        PacketTooLarge = 8, CapturedAboveSnapLen = 9, MalformedBlock = 10,
        DecompressedLimit = 11, CorruptCompressed = 12, Internal = 13,
    }
    #[repr(u32)] enum BatchStatus { More = 0, Eof = 1, Failed = 2 }

    struct CaptureError { code: ErrorCode, message: String, packet_index: u64, byte_offset: u64 }
    struct OpenOptions { max_packet_bytes: u32, max_decompressed_bytes: u64 }
    struct CaptureInfo {
        api_version: u32, format: CaptureFormat, gzip: bool, file_size: u64,
        version_major: u16, version_minor: u16, big_endian: bool,
        section_count: u32, interface_count: u32, packet_count: u64, error: CaptureError,
    }
    struct InterfaceInfo {
        section_index: u32, interface_id: u32, link_type: u32, snaplen: u32,
        ts_base: u8, ts_exponent: u8, ts_offset_seconds: i64, fcs_len: i16, name: String,
    }
    struct PacketMeta {
        packet_index: u64, section_index: u32, interface_id: u32,
        captured_len: u32, original_len: u32,
        timestamp_present: bool, ts_ticks: u64, ts_seconds: i64, ts_nanos: u32,
        data_offset: u32,
    }
    struct PacketBatch {
        status: BatchStatus, error: CaptureError,
        data: Vec<u8>, packets: Vec<PacketMeta>, new_interfaces: Vec<InterfaceInfo>,
        file_offset: u64,
    }

    extern "Rust" {
        type CaptureReader;
        fn ffi_version() -> u32;                                          // CAPTURE_FFI_VERSION = 1
        fn open(path_utf8: &str, options: &OpenOptions) -> Result<Box<CaptureReader>>;
        fn info(reader: &CaptureReader) -> Result<CaptureInfo>;
        fn next_batch(reader: &mut CaptureReader, max_packets: u32, max_bytes: u32)
            -> Result<PacketBatch>;
    }
}
```

**Semántica fijada:**
- **`Err` (`rust::Error` en C++) solo significa pánico capturado,** es decir, `ErrorCode::Internal`. Después, el lector queda envenenado y toda llamada devuelve `Err`.
- **Los errores de datos van como valores.** `open` devuelve siempre un lector; si el archivo no se puede leer, `info().error.code != None`, y `next_batch` devuelve `Failed` con ese error. Así cruzan el código, el índice de paquete y el desplazamiento (§10.4), que un `rust::Error` (solo texto) no puede llevar.
- **`message`** es el detalle en inglés, sin el nombre del archivo, por ejemplo "Truncated packet data (40 of 100 bytes)". C++ compone el texto final.
- **Lotes:**
  - `max_packets` se ajusta a 1..=65536, y `max_bytes` a [`max_packet_bytes`, 64 MiB];
  - un lote no pasa de `max_bytes`, salvo un único paquete que no quepa, que viaja solo;
  - con `Failed`, el lote trae los paquetes válidos anteriores al error, y los lotes siguientes vuelven a dar `Failed` con lo mismo.
- **Interfaces:**
  - `new_interfaces` lleva las IDB leídas al producir el lote; en PCAP clásico es una sola interfaz sintética (sección 0, id 0);
  - `link_type` es el valor crudo: en PCAP, el campo `network` entero, con sus bits de FCS, para que C++ rechace lo mismo que hoy;
  - `fcs_len` vale −1 si la captura no lo declara.
- **Tiempos:**
  - `ts_ticks` es el valor tal como está, en unidades de `ts_base^-ts_exponent`; en PCAP, `sec·10^6 + usec` (o 10^9), sin validar `usec`, como `:525`;
  - `ts_seconds` y `ts_nanos` = ticks convertidos con aritmética de 128 bits (los nanosegundos, truncados), más `ts_offset_seconds`;
  - una resolución que no cabe en 128 bits, o unos segundos que no caben en `i64` tras sumar el offset, son `MalformedBlock`;
  - SPB: `timestamp_present=false` y los tres a 0.
- **`file_offset`** son los bytes leídos del archivo en disco (comprimidos si es gzip): sirve para el progreso.
- **Valores por defecto del C++:** `max_packet_bytes=262144` y `max_decompressed_bytes=4 GiB`; lotes de 1024 paquetes y 4 MiB.
- **`cancel()` y `close()` de §22.3 no hacen falta:**
  - se cancela entre lotes, con el `stop_` del hilo;
  - se cierra con RAII: `rust::Box` en `RustCaptureReader`.
- **Hilos:** el lector se crea y se usa en el hilo de trabajo de `StreamFileFormat::run()`.
- **Plan B, si el smoke de OST-101 muestra que CXX 1.0.205 no admite `Vec<SharedStruct>` dentro de una struct compartida** (§11.1): `PacketBatch` pasa a ser un tipo opaco con getters, y se recorta este contrato en el brief de OST-105. Nunca punteros crudos.

## Orden, dependencias y paralelismo

```
Paso 0 ─► OST-101 ─┬─► OST-103 ─┬─► OST-104 (24 h de CPU en WSL, en segundo plano)
OST-102 ───────────┘            └─► OST-105 ─► OST-106 ─► OST-107 (con el informe de OST-104)
```

- OST-102 no necesita Rust: si la instalación de OST-101 espera tu aprobación, se hace antes.
- La ejecución larga de OST-104 no escribe en el repo: corre en WSL mientras el implementer hace OST-105. Sigue habiendo un solo implementer a la vez.
- Puntos de corte: tras OST-103, el núcleo está probado sin tocar la GUI; tras OST-105, el bridge está enlazado pero la GUI no cambia; tras OST-106, Preview es usable.

## Ciclo de cada tarea

Igual que en la Fase 1 (`CLAUDE.md`, "AI workflow"):
1. Opus prepara: estado de git y riesgo según §34.7.
2. `ostinato-scout` (Haiku) mapea con ruta:línea lo que dice la columna "Scout".
3. Brief en `docs/ai/implementation-briefs/OST-1NN-<tema>.md`.
4. Tu aprobación si el riesgo es alto o hay dependencias, descargas o `sudo`.
5. `ostinato-implementer` (Sonnet) hace test primero, código, build, ctest y cargo.
6. Opus revisa el diff y las salidas reales, con `docs/ai/REVIEW_CHECKLIST.md` y las skills de la columna "Revisión": PASS, FAIL o BLOCKED.
7. Commit y entrada en `.claude/orchestrator-log.md`.

| Tarea | Riesgo | Scout | Skills del implementer | Revisión de Opus | Tu aprobación |
|---|---|---|---|---|---|
| OST-101 | alto | `CMakeLists.txt`, `common/CMakeLists.txt`, `tests/CMakeLists.txt`, presets, workflows | `ecc:rust-build`, `ostinato-build-windows` | build Debug y Release real en Windows y WSL; YAML; `ecc:rust-review` | instalar rustup y Rust; Corrosion, cxx, cargo-deny |
| OST-102 | bajo | formatos que acepta el importador (`pcapfileformat.cpp`), `ostprotolib` (rutas de gzip y tshark) | `superpowers:test-driven-development` | evidencias, `qt-cpp-review` del test | `tshark` en WSL, opcional |
| OST-103 | alto | API de pcap-parser 0.17.0 y flate2 1.1.11 (en `~/.cargo/registry/src`) | `ecc:rust-patterns`, `ecc:rust-testing` | `ecc:rust-review` + `ecc:security-review` | pcap-parser y flate2 |
| OST-104 | medio | — | `ecc:rust-testing` | informe de fuzzing | nightly, cargo-fuzz, 24 h de CPU, `sudo` si falta un paquete |
| OST-105 | alto | `common/CMakeLists.txt`, `packaging/make_sbom.py`, install de `CMakeLists.txt:52-84` | `ecc:rust-build`, `ostinato-build-windows` | `ecc:rust-review` + `qt-cpp-review` + `ecc:security-review` | ABI CXX, cargo-about, avisos |
| OST-106 | medio | `pcapfileformat.*`, `pcapfileimport.ui`, `client/port.cpp:598-690`, `streamswidget.cpp:398-462` | TDD, `ostinato-build-windows` | `qt-cpp-review` + `qt-ui-design` + `ecc:security-review` + app real sin tráfico | prueba en la app real |
| OST-107 | bajo | documentos de `docs/next/` | `ecc:update-docs` | evidencias ruta:línea y datos brutos | — |

---

### Paso 0 (Opus): worktree y línea base

- [ ] Crear el worktree `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase2`, rama `worktree-next-fase2`, desde `main` (`70a27f5`). Los cambios locales del About se quedan en el árbol de `main`.
- [ ] Línea base: `cmake --preset msvc-release`, el build y `ctest --preset msvc-release` → `100% tests passed, 0 tests failed out of 35`; lo mismo con `linux-release` en WSL.
- [ ] Copiar este plan a `docs/superpowers/plans/2026-12-10-ostinato-next-fase2-rust-capture.md` y hacer commit: `docs: Phase 2 plan (Rust capture core, Preview)`.

---

### Tarea OST-101: toolchain Rust 1.100.1, workspace y smoke de CXX con Corrosion

**Archivos:**
- Crear:
  - `rust-toolchain.toml` y `rust/Cargo.toml` (workspace con `members = ["crates/ost-ffi"]` y `exclude = ["fuzz"]`, `[workspace.package]`, `[workspace.dependencies]`, `[workspace.lints]`, `panic = "unwind"`);
  - `rust/Cargo.lock`, `rust/deny.toml`, `rust/clippy.toml`;
  - `rust/crates/ost-ffi/{Cargo.toml,build.rs,src/lib.rs}`;
  - `cmake/OstRust.cmake`, `tests/tst_rustffi.cpp` y `.github/workflows/rust.yml`.
- Modificar:
  - `CMakeLists.txt` (`include(cmake/OstRust.cmake)` tras `find_package`) y `tests/CMakeLists.txt`;
  - `.github/workflows/windows.yml` y `linux.yml`;
  - `.gitattributes` (`*.rs`, `*.toml` y `Cargo.lock` con `eol=lf`) y `.gitignore` (`rust/target/`);
  - `docs/ai/TASK_BRIEF_TEMPLATE.md` y `docs/ai/REVIEW_CHECKLIST.md`: la sección "Rust y FFI" que anuncian (`:57` y `:58`);
  - `.claude/agents/ostinato-implementer.md`: reglas de Rust (cargo con `--locked`, `CARGO_TARGET_DIR` por plataforma, fmt y clippy antes de informar);
  - `docs/next/DEPENDENCIES.md`: filas de Rust, cxx, Corrosion y cargo-deny.

**Interfaces:**
- Produce:
  - el target CMake `ostcapture_ffi` (`INTERFACE`), que enlaza el staticlib `ost_ffi` de Corrosion y publica el directorio del header de cxx-build;
  - C++ incluye `"ost-ffi/src/lib.rs.h"` y `"rust/cxx.h"`;
  - en Rust, `pub const CAPTURE_FFI_VERSION: u32 = 1;` y `fn ffi_version() -> u32` en el bridge `ostinato::capture`;
  - `cmake/OstRust.cmake` con `corrosion_import_crate(MANIFEST_PATH ${PROJECT_SOURCE_DIR}/rust/Cargo.toml CRATES ost-ffi LOCKED)`; antes de `FetchContent_MakeAvailable(Corrosion)`, `Rust_TOOLCHAIN` se lee de la línea `channel` de `rust-toolchain.toml` (`file(STRINGS ... REGEX)`), para que Corrosion no dependa del directorio desde el que corre cargo;
  - con MSVC en Debug, `corrosion_set_env_vars(ost_ffi "CXXFLAGS=-MDd" "CFLAGS=-MDd")`;
  - `build.rs`: `cxx_build::bridge("src/lib.rs").std("c++20").compile("ost-ffi-bridge")`.

- [ ] **Paso 1 (tú, con aprobación):** instalar rustup y la toolchain. Opus confirma cada descarga antes (nombre, origen y tamaño).
  - Windows: `rustup-init.exe` de `https://win.rustup.rs/x86_64` y luego `rustup toolchain install 1.100.1 --profile minimal --component rustfmt --component clippy`.
  - WSL: el instalador de `https://sh.rustup.rs` con `--default-toolchain none` y luego la misma orden.
  - Se comprueba con `rustc +1.100.1 --version`, que debe empezar por `rustc 1.100.1`.
- [ ] **Paso 2 (Opus):** comprobar en crates.io y GitHub que cxx 1.0.205, pcap-parser 0.17.0, flate2 1.1.11 y Corrosion 0.6.1 siguen siendo los últimos sin advisories. Si hay un parche nuevo, te pregunto antes de cambiar el pin. Calcular el SHA-256 del tarball `v0.6.1` de Corrosion para el `URL_HASH`.
- [ ] **Paso 3: test que falla.** En `tests/tst_rustffi.cpp`, `void versionIsOne() { QCOMPARE(ostinato::capture::ffi_version(), 1u); }`, registrado con `ost_add_test(tst_rustffi LIBS ostcapture_ffi)`. Al ejecutar `cmake --build --preset msvc-release`, falla con `Cannot open include file: 'ost-ffi/src/lib.rs.h'`.
- [ ] **Paso 4:** crear el workspace, `ost-ffi` (solo `ffi_version`) y `cmake/OstRust.cmake`.
  - Si cxx-build no deja el header en `<CARGO_TARGET_DIR>/cxxbridge/`, que es donde Corrosion pone `CARGO_TARGET_DIR` (`${CMAKE_BINARY_DIR}/cargo/build`), el plan B es `corrosion_add_cxxbridge`. Ese plan B necesita `cxxbridge-cmd 1.0.205`: es otra instalación, que te pido entonces.
- [ ] **Paso 5:** builds reales.
  - Windows `msvc-release` y `msvc-debug`: `100% tests passed, 0 tests failed out of 36`, y en Debug sin `LNK2038` ni `LNK4098`. Si en Debug queda `LNK4098` por el `msvcrt` que pide la std de Rust frente a `msvcrtd`, se añade `$<$<CONFIG:Debug>:/NODEFAULTLIB:msvcrt.lib>` a las opciones de enlace de `ostcapture_ffi`, y el informe lo anota.
  - WSL `linux-release`, `linux-clang-release` y `linux-asan`: 36 de 36.
- [ ] **Paso 6:** cargo, desde la raíz, con `CARGO_TARGET_DIR=out/cargo/windows` (o `out/cargo/linux` en WSL):
  - `cargo fmt --manifest-path rust/Cargo.toml --all -- --check` sin salida;
  - `cargo clippy --manifest-path rust/Cargo.toml --workspace --all-targets --locked -- -D warnings` sin avisos;
  - `cargo test --manifest-path rust/Cargo.toml --workspace --locked` con `test result: ok`;
  - `cargo deny --manifest-path rust/Cargo.toml check` con `advisories ok, bans ok, licenses ok, sources ok`.
- [ ] **Paso 7:** CI.
  - En `windows.yml` y `linux.yml`, un paso "Install Rust toolchain" (`rustup toolchain install` en la raíz, que lee `rust-toolchain.toml`) y una caché de `~/.cargo/registry` y `~/.cargo/git` con la clave `cargo-${{ runner.os }}-${{ hashFiles('rust/Cargo.lock') }}`, con las acciones ya fijadas (`actions/cache` `55cc834…`).
  - `rust.yml` nuevo (ubuntu-24.04, `permissions: contents: read`): fmt, clippy, test y `cargo deny check`. cargo-deny se instala con `cargo install cargo-deny --version <fijada> --locked` o con la acción de EmbarkStudios fijada por SHA.
  - Se valida en el primer push, que necesita tu aprobación.
- [ ] **Paso 8:** documentos: las secciones de Rust de la plantilla del brief, el checklist y el implementer; las filas de `DEPENDENCIES.md`.
- [ ] **Paso 9:** commit `build: Rust 1.100.1 toolchain, cargo workspace and CXX smoke test through Corrosion`.

---

### Tarea OST-102: corpus de prueba y referencias del importador actual

**Archivos:**
- Crear:
  - `tools/capture-corpus/make_corpus.py`, con `--out DIR`, `--check DIR` y `--large PATH --bytes N`;
  - las capturas de `tests/corpus/` y un `<archivo>.expect` por cada una;
  - `tests/corpus/legacy/<archivo>.txt` y `tests/corpus/README.md`;
  - `tests/corpusdump.h` y `tests/tst_capturecorpus.cpp`.
- Modificar: `tests/CMakeLists.txt`, `.gitattributes` (`*.pcap`, `*.pcapng` y `*.gz` como `binary`) y `.github/workflows/linux.yml` (paso `python3 tools/capture-corpus/make_corpus.py --check tests/corpus`).

**Interfaces:**
- Produce:
  - **`.expect`, la verdad del generador**, en texto de líneas que leen Python, Rust y C++:
    ```
    format pcap|pcapng
    gzip yes|no
    interface <section> <id> link=<u32> snaplen=<u32> ts=<base>^<exp> offset=<i64> fcs=<i16>
    packet <index> <section> <id> caplen=<u32> origlen=<u32> ts=<ticks>|none sec=<i64> ns=<u32> fnv=<hex16>
    end eof
    end error <ErrorCode> <packet_index>
    ```
  - **`tests/corpusdump.h`:** `QString dumpImport(bool ok, const QString &error, const OstProto::StreamConfigList &streams)`, que da:
    - `result ok|fail`;
    - `error-kind <categoría>`, sacada del texto por subcadena, la primera que coincida: `Unable to open file` → `open`, `Unable to read magic` → `magic`, `is too short` → `too-short`, `is not a valid PCAP` → `not-capture`, `PCAP version` → `version`, `encapsulation` o `link type` → `link-type`, `Truncated packet header` → `packet-header`, `Truncated packet data` → `packet-data`, `exceeds the maximum` → `too-large`, `snapshot length` → `above-snaplen`, `gzip`, `tshark` o `awk` → `tool-missing`; vacío → `none`; lo demás, `other`;
    - y por stream, `stream <id> enabled=<0|1> frame_len=<n> num_packets=<n> pps=<%.17g|none> fnv=<hex16>`, solo con `result ok` (con `fail` no se vuelcan los streams a medias);
    - más `quint64 fnv1a64(const char *data, qsizetype size)`.

**Corpus.** Todo sintético, determinista y propio (GPL), menos de 2 MiB:
- **PCAP clásico:**
  - `pcap-le-usec`, `pcap-be-usec`, `pcap-le-nsec` y `pcap-be-nsec`, con 3 paquetes de 60, 70 y 1514 bytes;
  - `pcap-empty`, `pcap-caplen-lt-origlen`, `pcap-equal-ts`, `pcap-decreasing-ts`, `pcap-zero-length-packet`;
  - `pcap-max-packet` (262144) y `pcap-over-max` (262145);
  - `pcap-linktype-105`, `pcap-version-2-3` y `pcap-fcs-flag` (bits de FCS en `network`);
  - `pcap-snaplen-zero`, `pcap-snaplen-huge` e `pcap-incl-above-snaplen`;
  - truncados: `pcap-trunc-file-header` (10 bytes), `pcap-trunc-packet-header`, `pcap-trunc-packet-data` y `pcap-trailing-bytes`;
  - `pcap-1-byte` y `pcap-2-bytes`.
- **PCAPNG:**
  - `pcapng-le-single` y `pcapng-be-single`;
  - `pcapng-multi-section` (la segunda sección en big endian, con ids que empiezan de nuevo);
  - `pcapng-multi-interface` (µs y ns, intercaladas);
  - `pcapng-tsresol-binary` (2^-20), `pcapng-tsoffset`, `pcapng-spb`;
  - `pcapng-unknown-blocks` (NRB, ISB, custom y un tipo desconocido);
  - `pcapng-odd-lengths` (61 y 63 bytes), `pcapng-fcslen` e `pcapng-linktype-105-unused`;
  - `pcapng-linktype-105-used`, `pcapng-bad-block-length`, `pcapng-trunc-block`, `pcapng-unknown-interface` y `pcapng-not-a-capture`.
- **gzip:** `pcap-le-usec.pcap.gz`, `pcapng-le-single.pcapng.gz`, `multi-member.pcap.gz`, `trunc.pcap.gz` y `bad-crc.pcap.gz`. La bomba gzip se genera en memoria en los tests de OST-103, no se versiona.

- [ ] **Paso 1: test que falla.** `tst_capturecorpus::legacyMatchesReference_data()` añade una fila por archivo con referencia legacy; `legacyMatchesReference()` importa con `{ViaPdml:false, DoDiff:false}` y compara:
  ```cpp
  QCOMPARE(dumpImport(ok, error, streams), readFile("tests/corpus/legacy/" + name + ".txt"));
  ```
  Además, `allCapturesHaveExpectations()` comprueba `QVERIFY(QFile::exists(path + ".expect"))` para cada captura. Falla: el directorio no existe.
- [ ] **Paso 2:** `make_corpus.py --out tests/corpus`: determinista, con gzip `mtime=0` y `compresslevel=9`. `--check` regenera en memoria y compara los archivos sin comprimir y el contenido descomprimido de los `.gz` (otra versión de zlib puede cambiar los bytes del gzip).
- [ ] **Paso 3:** referencias legacy con `OST_CORPUS_WRITE_REFERENCES=1 ctest -R tst_capturecorpus`.
  - En WSL, para que los `.gz` usen `gzip`.
  - Los PCAPNG necesitan `tshark`. Si apruebas `sudo apt-get install tshark` en WSL, se generan; si no, su referencia dice `result unavailable (tshark not found)` y la fila hace `QSKIP`. En los dos casos, el informe de OST-107 lo dice.
  - Cada referencia nombra la herramienta que usó (`tools none|gzip|tshark`), y la fila hace `QSKIP` si esa herramienta falta: en Windows y en la CI de Windows, los `.gz` se saltan.
- [ ] **Paso 4:** `ctest --preset msvc-release -R tst_capturecorpus`, con las filas PCAP clásicas en PASS y las demás en SKIP con motivo; en WSL, también las de gzip en PASS. ctest completo: 37 de 37 si OST-101 ya está; 36 de 36 si esta tarea va antes.
- [ ] **Paso 5:** commit `test: capture corpus, generator and legacy importer references`.

---

### Tarea OST-103: crate `ost-capture` (backlog CAP-001…006)

**Archivos:**
- Crear `rust/crates/ost-capture/`:
  - `Cargo.toml` y `src/{lib.rs,error.rs,model.rs,source.rs,pcap.rs,pcapng.rs,reader.rs}`;
  - `tests/{corpus.rs,limits.rs,timestamps.rs,support/mod.rs}`; `support` lleva FNV-1a 64, constructores en memoria de PCAP, PCAPNG y gzip, y el lector de `.expect`.
- Modificar: `rust/Cargo.toml` (miembro y dependencias), `rust/Cargo.lock` y `docs/next/DEPENDENCIES.md` (pcap-parser y flate2, "enlazados desde OST-105").

**Interfaces:**
- Consume: `tests/corpus/*.expect` (OST-102).
- Produce (lo usan OST-104 y OST-105):
  ```rust
  pub const DEFAULT_MAX_PACKET_BYTES: u32 = 262_144;
  pub const DEFAULT_MAX_DECOMPRESSED_BYTES: u64 = 4 << 30;
  pub const MAX_BLOCK_BYTES: usize = 16 << 20;          // buffer del lector: empieza en 1 MiB y dobla hasta aquí
  pub struct OpenOptions { pub max_packet_bytes: u32, pub max_decompressed_bytes: u64 } // impl Default
  pub enum Format { Pcap, PcapNg }
  pub struct FileInfo { pub format: Format, pub gzip: bool, pub file_size: u64,
                        pub version_major: u16, pub version_minor: u16, pub big_endian: bool }
  pub struct Interface { pub section_index: u32, pub interface_id: u32, pub link_type: u32, pub snaplen: u32,
                         pub ts_base: u8, pub ts_exponent: u8, pub ts_offset_seconds: i64,
                         pub fcs_len: Option<u8>, pub name: String }
  pub struct Timestamp { pub ticks: u64, pub seconds: i64, pub nanos: u32 }
  pub struct PacketMeta { pub packet_index: u64, pub section_index: u32, pub interface_id: u32,
                          pub captured_len: u32, pub original_len: u32,
                          pub timestamp: Option<Timestamp>, pub data_offset: u32 }
  pub enum ErrorCode { Io, NoMagic, TruncatedFileHeader, NotACapture, UnsupportedVersion,
                       TruncatedPacketHeader, TruncatedPacketData, PacketTooLarge,
                       CapturedAboveSnapLen, MalformedBlock, DecompressedLimit, CorruptCompressed }
  pub struct CaptureError { pub code: ErrorCode, pub message: String, pub packet_index: u64, pub byte_offset: u64 }
  pub enum BatchEnd { More, Eof, Failed(CaptureError) }
  pub struct Batch { pub data: Vec<u8>, pub packets: Vec<PacketMeta>, pub new_interfaces: Vec<Interface>,
                     pub file_offset: u64, pub end: BatchEnd }          // #[derive(Debug, PartialEq)]
  pub struct Counts { pub sections: u32, pub interfaces: u32, pub packets: u64 }
  impl CaptureReader {
      pub fn open(path: &Path, options: OpenOptions) -> Result<Self, CaptureError>;
      pub fn from_bytes(bytes: Vec<u8>, options: OpenOptions) -> Result<Self, CaptureError>; // tests y fuzzing
      pub fn info(&self) -> &FileInfo;
      pub fn counts(&self) -> Counts;
      pub fn next_batch(&mut self, max_packets: u32, max_bytes: u32) -> Batch;
  }
  ```
- **Reglas** (§10.5, y la paridad con `pcapfileformat.cpp`):
  - **gzip:** si los dos primeros bytes son `1f 8b`, se lee con `MultiGzDecoder`, a través de un lector que cuenta los bytes descomprimidos (pasar de `max_decompressed_bytes` da `DecompressedLimit`) y otro que cuenta los comprimidos (`file_offset`); un error del decodificador es `CorruptCompressed`.
  - **Errores de cabecera:** con menos de 2 bytes, `NoMagic`; con una cabecera incompleta, `TruncatedFileHeader`; con otra magia, `NotACapture`.
  - **Versión:** PCAP distinto de 2.4, o SHB con major distinto de 1, da `UnsupportedVersion`.
  - **Truncados:** el resto de un registro de menos de 16 bytes es `TruncatedPacketHeader`; si los datos no llegan, `TruncatedPacketData` con el mensaje "Truncated packet data (X of Y bytes)".
  - **Longitudes:** `caplen > max_packet_bytes` da `PacketTooLarge`; `caplen > snaplen` con `snaplen != 0` da `CapturedAboveSnapLen`.
  - **Interfaces PCAPNG:** son por sección; un EPB o SPB que nombra una interfaz inexistente es `MalformedBlock`.
  - **SPB:** `captured_len = min(origlen, snaplen de la interfaz 0 si no es 0, datos del bloque)`, sin timestamp.
  - **Contenido:** el relleno no entra (se toma `caplen`).
  - **Bloques:** los desconocidos se saltan; uno de más de `MAX_BLOCK_BYTES` es `MalformedBlock`, sin reservarlo.
  - **Memoria:** el buffer del lote con `try_reserve` (un fallo es un error, nunca un abort).
  - **Mensajes** (`message`), en inglés y con las palabras del importador actual, que `tst_pcapimport` comprueba (`:199`, `:212`, `:224`, `:252`): `Truncated packet header`; `Truncated packet data (X of Y bytes)`; `Captured length X exceeds the maximum of N bytes`; `captured length X exceeds the snapshot length Y` (`pcapfileformat.cpp:580-581`, `:656-679`).

- [ ] **Paso 1: tests que fallan** (`cargo test -p ost-capture`):
  - **`corpus_matches_expectations`:** cada `.expect`, leído en lotes de `(7, 300_000)` para cruzar los bordes de lote, coincide en `FileInfo`, en las interfaces, en cada `PacketMeta` y en `fnv1a64(&data[off..off+caplen])`, y en el final: `Eof`, o `Failed(code)` con su `packet_index`.
  - **`batch_respects_limits`:** 10 000 paquetes de 1500 bytes, `max_packet_bytes = 2000`:
    ```rust
    assert!(b.packets.len() <= 100 && (b.data.len() <= 65_536 || b.packets.len() == 1));
    assert_eq!(concat_all_packets, input_packets);
    ```
  - **`single_packet_larger_than_max_bytes_comes_alone`** y **`packet_above_max_packet_bytes_fails`:** 262145 da `PacketTooLarge` en `packet_index == 0`.
  - **gzip:**
    - `gzip_multi_member_reads_all_members`: dos miembros, 6 paquetes;
    - `gzip_bomb_stops_at_limit`: una cabecera PCAP válida más 64 MiB de paquetes a cero, con `max_decompressed_bytes = 1 << 20`, da `Failed(DecompressedLimit)`, y la suma de `caplen` leídos es ≤ 1 MiB;
    - `gzip_truncated_is_corrupt` y `gzip_bad_crc_is_corrupt`: `Failed(CorruptCompressed)`, nunca `Eof`.
  - **PCAPNG:**
    - `spb_has_no_timestamp`: `timestamp == None`;
    - `pcapng_padding_not_in_data`: `caplen 61` da un slice de 61 bytes, iguales a los escritos;
    - `interface_ids_are_per_section`;
    - `unknown_interface_is_malformed`;
    - `tsresol_binary_and_offset`: `ticks = 3·2^20 + 2^19`, `if_tsoffset = 100` dan `seconds == 103` y `nanos == 500_000_000`;
    - `huge_block_is_rejected_without_allocating`: longitud de bloque `0xFFFF_FFF0` da `MalformedBlock`.
  - **`truncation_errors_match_legacy_categories`:** 1 byte da `NoMagic`; 10 bytes, `TruncatedFileHeader`; la cabecera más 8 bytes, `TruncatedPacketHeader`; datos cortados, `TruncatedPacketData` con `message == "Truncated packet data (40 of 100 bytes)"`.
  - **`unsupported_pcap_version`** y **`captured_above_snaplen`**: con `snaplen` 0, no se comprueba.
  - **`same_input_same_output`** (Anexo C CAP-009): dos lecturas completas dan los mismos `Vec<Batch>`.
- [ ] **Paso 2:** ejecutarlos y ver que fallan porque el crate no existe.
- [ ] **Paso 3:** implementar con `pcap_parser::create_reader` (o el lector que el scout confirme para 0.17.0), con `#![forbid(unsafe_code)]` y sin `unwrap`.
- [ ] **Paso 4:** `cargo test -p ost-capture --locked` con `test result: ok`; clippy y fmt limpios; `cargo deny check` en ok, con las licencias de los transitivos revisadas una a una en el informe (`cargo tree -e normal -p ost-capture`).
- [ ] **Paso 5:** commit `feat(rust): ost-capture streaming PCAP/PCAPNG/gzip reader with bounded batches`.

---

### Tarea OST-104: fuzzing con cargo-fuzz en WSL (24 h de CPU, backlog CAP-013)

**Archivos:**
- Crear:
  - `rust/fuzz/Cargo.toml` (`[workspace]` propio);
  - `rust/fuzz/fuzz_targets/read_capture.rs` y `read_gzip.rs`;
  - `.github/workflows/fuzz.yml` (diario y `workflow_dispatch`: 10 minutos por target);
  - `docs/next/FUZZING_REPORT.md`.
- Modificar: `.gitignore` (`rust/fuzz/corpus/`, `rust/fuzz/artifacts/`).

**Interfaces:** consume `CaptureReader::from_bytes` y `next_batch` (OST-103). Los dos targets comprueban estos invariantes con `assert!` (un pánico es un hallazgo):
- cada lote cumple `data.len() <= max(max_bytes, max_packet_bytes)`;
- `data_offset + captured_len <= data.len()`;
- `packet_index` crece de uno en uno;
- tras `Failed`, el siguiente lote es `Failed` con el mismo código.

En `read_gzip` se usa `max_decompressed_bytes = 8 MiB`.

- [ ] **Paso 1 (tú, con aprobación):**
  - un nightly fijado por fecha: `rustup toolchain install nightly-<fecha> --profile minimal`, que se fija en el brief;
  - `cargo install cargo-fuzz --version <fijada> --locked`;
  - `sudo apt-get install` solo si el build de libFuzzer pide un paquete que falta (`clang` ya está).
- [ ] **Paso 2:** semillas: copiar `tests/corpus/*` a `rust/fuzz/corpus/<target>/` (no se versiona).
- [ ] **Paso 3:** prueba corta: `cargo +nightly-<fecha> fuzz run read_capture -- -max_total_time=60` sin hallazgos.
- [ ] **Paso 4:** ejecución larga, en segundo plano: los dos targets, cada uno con `-fork=2 -max_total_time=21600 -rss_limit_mb=2048 -max_len=1048576`. Son 2 × 2 procesos × 6 h, 24 h de CPU. Ocupa 4 de los 12 núcleos de WSL.
- [ ] **Paso 5:** si hay un fallo:
  - `cargo fuzz tmin`;
  - la entrada mínima va a `tests/corpus/fuzz/<id>.bin`, con un test de regresión en `rust/crates/ost-capture/tests/fuzz_regressions.rs` que espera un error;
  - la corrección vuelve al ciclo (FAIL → implementer), y se repite 1 h del target afectado.
- [ ] **Paso 6:** `FUZZING_REPORT.md`: toolchain, commit, opciones, ejecuciones, `cov`/`ft` finales, tamaño del corpus, horas de CPU, hallazgos (aceptación: 0 pánicos sin corregir) y la memoria máxima.
- [ ] **Paso 7:** commit `test(rust): cargo-fuzz targets and 24 CPU-hour fuzzing report`.

---

### Tarea OST-105: bridge `ost-ffi`, adaptador C++, licencias y SBOM (Anexo C CAP-007, 008 y 012)

**Archivos:**
- Modificar `rust/crates/ost-ffi/`: `Cargo.toml` (dependencia de `ost-capture`), `src/lib.rs` (el contrato de arriba) y `build.rs`. Crear `src/guard.rs`.
- Crear:
  - `common/capture/capturetypes.h` y `common/capture/rustcapturereader.{h,cpp}`;
  - `tests/tst_rustcapturereader.cpp`;
  - `rust/about.toml`, `rust/about.hbs` y `rust/THIRD-PARTY-NOTICES.txt`, generado con cargo-about y una versión fijada.
- Modificar:
  - `common/CMakeLists.txt`: las fuentes de `common/capture/` en `ostprotogui` y `target_link_libraries(ostprotogui PRIVATE ostcapture_ffi)`;
  - `tests/CMakeLists.txt`;
  - `CMakeLists.txt`: `install(FILES rust/THIRD-PARTY-NOTICES.txt DESTINATION .)` en el bloque de Windows;
  - `packaging/make_sbom.py`: los crates de las dependencias normales de `ost-ffi`, de `cargo metadata --locked --offline --format-version 1`, con nombre, versión, licencia SPDX y origen crates.io. `make_release.py` no cambia;
  - `rust.yml`: un paso que regenera los avisos y falla si difieren;
  - `docs/next/DEPENDENCIES.md`.

**Interfaces:**
- Consume: la API de `ost-capture` (OST-103) y `ostcapture_ffi` (OST-101).
- Produce (lo usa OST-106):
  ```cpp
  // common/capture/capturetypes.h: Qt puro, sin CXX
  namespace OstCapture {
  enum class Format : quint32 { Unknown = 0, Pcap = 1, PcapNg = 2 };
  enum class ErrorCode : quint32 { None = 0, Io, NoMagic, TruncatedFileHeader, NotACapture,
      UnsupportedVersion, TruncatedPacketHeader, TruncatedPacketData, PacketTooLarge,
      CapturedAboveSnapLen, MalformedBlock, DecompressedLimit, CorruptCompressed, Internal };
  enum class BatchStatus : quint32 { More = 0, Eof = 1, Failed = 2 };
  struct Error { ErrorCode code = ErrorCode::None; QString message; quint64 packetIndex = 0; quint64 byteOffset = 0; };
  struct OpenOptions { quint32 maxPacketBytes = 262144; quint64 maxDecompressedBytes = 4294967296ULL; };
  struct Info { Format format = Format::Unknown; bool gzip = false; quint64 fileSize = 0;
                quint16 versionMajor = 0, versionMinor = 0; bool bigEndian = false;
                quint32 sections = 0, interfaces = 0; quint64 packets = 0; Error error; };
  struct Interface { quint32 section = 0, id = 0, linkType = 0, snapLen = 0; quint8 tsBase = 10, tsExponent = 6;
                     qint64 tsOffsetSeconds = 0; qint16 fcsLen = -1; QString name; };
  struct PacketMeta { quint64 index = 0; quint32 section = 0, interfaceId = 0, capturedLen = 0, originalLen = 0;
                      bool hasTimestamp = false; quint64 ticks = 0; qint64 seconds = 0; quint32 nanos = 0;
                      quint32 dataOffset = 0; };
  struct Batch { BatchStatus status = BatchStatus::Failed; Error error; QByteArray data;
                 QList<PacketMeta> packets; QList<Interface> newInterfaces; quint64 fileOffset = 0; };
  }
  // common/capture/rustcapturereader.h
  class RustCaptureReader {
  public:
      static constexpr quint32 kFfiVersion = 1;
      RustCaptureReader(); ~RustCaptureReader();                 // pimpl: std::optional<rust::Box<...>>
      RustCaptureReader(const RustCaptureReader &) = delete;
      RustCaptureReader &operator=(const RustCaptureReader &) = delete;
      bool open(const QString &fileName, const OstCapture::OpenOptions &options, OstCapture::Error &error);
      OstCapture::Info info() const;
      OstCapture::Batch nextBatch(quint32 maxPackets, quint32 maxBytes);
  };
  ```
- `open()`:
  - convierte con `fileName.toUtf8()`;
  - comprueba `ffi_version() == kFfiVersion`; si no coinciden, es `Internal` con "capture library version N, expected 1";
  - y devuelve false si `info().error.code != None`.
- Un `rust::Error` capturado se convierte en `ErrorCode::Internal`.
- `static_assert` de que cada valor de `OstCapture::ErrorCode`, `Format` y `BatchStatus` es igual al de `ostinato::capture`.

- [ ] **Paso 1: tests que fallan.**
  - En Rust (`ost-ffi`):
    - `guard_turns_panic_into_error`: `guarded(|| -> u32 { panic!("x") })` es `Err`, cuyo texto contiene "internal error";
    - `open_missing_file_reports_io_in_info`: `info(&r)?.error.code == ErrorCode::Io`;
    - `failed_reader_stays_failed`.
  - En C++ (`tst_rustcapturereader`, sobre el corpus):
    - `versionMatches`: `QCOMPARE(ostinato::capture::ffi_version(), RustCaptureReader::kFfiVersion)`;
    - `readsPcapInBatches`: `pcap-le-usec.pcap` con lotes de 2 da 3 paquetes; el primer lote trae `newInterfaces.size() == 1` con `linkType == 1` y `tsExponent == 6`; el paquete 0 tiene `capturedLen == 60`, y sus bytes son los del archivo; al final, `Eof` y `info().packets == 3`;
    - `unicodePath`: el mismo archivo, copiado a `QTemporaryDir/"captura ñ 日本.pcap"`, da 3 paquetes;
    - `missingFile`: `open()` es false con `code == Io`;
    - `notACapture`: `NotACapture`;
    - `failedBatchCarriesPacketsBefore`: `pcap-trunc-packet-data.pcap` da los paquetes previos, `Failed`, `TruncatedPacketData` y su `packetIndex`;
    - `gzipPcapng`: `pcapng-le-single.pcapng.gz` da `format == PcapNg` y `gzip == true`;
    - `limitsFromOptions`: con `maxDecompressedBytes = 1024`, `DecompressedLimit`.
- [ ] **Paso 2:** ver que fallan.
- [ ] **Paso 3:** implementar el bridge.
  - Cada función que puede fallar pasa por `guarded()` (`catch_unwind(AssertUnwindSafe(..))`) y marca el lector como envenenado tras un pánico.
  - `#![deny(unsafe_code)]` en el crate, con `#[allow(unsafe_code)]` solo en el módulo del bridge si la macro lo exige; el informe lo justifica.
- [ ] **Paso 4:** builds y tests en Windows Debug y Release y en las tres configuraciones de WSL: 38 de 38. `cargo test`, clippy, fmt y deny limpios.
- [ ] **Paso 5:** distribución.
  - `cmake --install out/build/msvc-release --prefix out/release-dist/fase2-check` deja `THIRD-PARTY-NOTICES.txt` junto a `COPYING`.
  - `python packaging/make_sbom.py out/release-dist/fase2-check 1.3.0-custom.dev <commit> out/release-dist/fase2.spdx.json --qt-prefix C:/Qt/6.12.1/msvc2022_64 --vcpkg-installed vcpkg_installed/x64-windows-static-md` termina con código 0, y el JSON contiene `pcap-parser` 0.17.0, `flate2` 1.1.11 y `cxx` 1.0.205.
  - `dumpbin /dependents out/build/msvc-release/drone.exe` no cambia, y `drone.exe` no contiene símbolos `ost_ffi`.
- [ ] **Paso 6:** commit `feat: CXX bridge to the Rust capture reader, C++ adapter and third-party notices`.

---

### Tarea OST-106: `CaptureImportService` y modo Preview en la GUI (backlog CAP-014 en parte; F-06; D38)

**Archivos:**
- Crear `common/capture/capturetiming.h`, `common/capture/captureimportservice.{h,cpp}`, `common/capture/streamlistdiff.{h,cpp}`, `tests/tst_captureimport.cpp`, `tests/tst_pcapimportoptions.cpp`, `tests/corpus/rust/*.txt` y `tests/corpus/expected-differences.txt`.
- Modificar:
  - `common/pcapfileformat.{h,cpp}`: claves `RustPreview` y `CompareWithLegacy` (las dos false por defecto) y `MaxDecompressedBytes` (oculta, para tests); la rama al principio de `open()`; el diálogo;
  - `common/pcapfileimport.ui`: dos casillas;
  - `common/CMakeLists.txt`;
  - `client/port.cpp`: el aviso D38 tras importar;
  - `tests/tst_pcapimport.cpp`, `tests/tst_capturecorpus.cpp` y `tests/CMakeLists.txt`.

**Interfaces:**
- Consume: `RustCaptureReader` y `OstCapture::*` (OST-105); `dumpImport()` (OST-102); `frameCutWarning(const RepeatedPtrField<OstProto::Stream>&)` (`client/framecutwarning.h:60`).
- Produce:
  ```cpp
  // capturetiming.h
  // Packets per second from one packet to the next, as the legacy importer
  // (pcapfileformat.cpp:519-536): none without both timestamps or when the
  // delta is not positive; the delta is taken in nanoseconds (64-bit, checked)
  std::optional<double> packetRate(const OstCapture::PacketMeta &from, const OstCapture::PacketMeta &to);
  // F-06: the legacy rule, captured length plus the 4-byte FCS
  constexpr quint32 importedFrameLen(quint32 capturedLen) { return capturedLen + 4; }

  // captureimportservice.h
  class CaptureImportService {
  public:
      static constexpr quint32 kBatchPackets = 1024;
      static constexpr quint32 kBatchBytes = 4 * 1024 * 1024;
      using Progress = std::function<void(int percent)>;
      bool import(const QString &fileName, const OstCapture::OpenOptions &options,
                  OstProto::StreamConfigList &streams, QString &error,
                  const bool *stop, const Progress &progress);
  };

  // streamlistdiff.h
  struct StreamListDiff { int compared = 0; int differing = 0; QString details; }; // details: las 50 primeras
  StreamListDiff compareStreamLists(const OstProto::StreamConfigList &rust,
                                    const OstProto::StreamConfigList &legacy);
  ```
- **Reglas de `import()`**, iguales a la ruta directa actual:
  - un stream HexDump por paquete, con `pad_until_end=false`, `stream_id` desde 1, `is_enabled` y `num_packets=1`;
  - `frame_len = importedFrameLen(captured_len)`;
  - **la tasa:** el stream k (k < n) lleva `packetRate(k, k+1)`, el último lleva `packetRate(n-1, n)`, y uno solo no lleva tasa. Sin tasa, el `control` del stream no tiene `packets_per_sec`, como el `CopyFrom` de `:532-533`;
  - **linktype:** en PCAP clásico se comprueba al abrir, como `:240-244`: falla aunque no haya paquetes, con el texto actual ("%1 has non-ethernet encapsulation (%2) which is not supported - Sorry!"). En PCAPNG, un paquete de una interfaz con `link_type != 1` hace fallar la importación, con "%1: packet %2 has link type %3, which is not supported (only Ethernet, 1)", y una interfaz sin paquetes no la hace fallar;
  - `stop` se consulta tras cada paquete y tras cada llamada a `progress`, y cancelar devuelve true con los streams ya hechos (`:540-549`);
  - `target(100)` al empezar, como `:489`, y `progress(fileOffset·100/fileSize)` una vez por cada lote que trae paquetes, después de convertirlo (0 si `fileSize` es 0);
  - los textos de error por código copian los de hoy (`:554-598`): `Io` "Unable to open file: %1", `NoMagic` "Unable to read magic from %1", `TruncatedFileHeader` "%1 is too short", `UnsupportedVersion` "%1 is in PCAP version %2.%3 format which is not supported - Sorry!", `NotACapture` "%1 is not a valid PCAP or PCAPNG file", y los errores de paquete "%1: packet %2: %3", con el paquete desde 1 y el `message` de Rust.
- **`PcapFileFormat::open()`:** si `RustPreview && !ViaPdml`, emite `status("Reading packets (Rust Preview)...")` y usa el servicio.
  - Con `CompareWithLegacy`, después importa con un `PcapFileFormat` local (`{ViaPdml:false, DoDiff:false, RustPreview:false}`) y llama a `compareStreamLists()`.
  - Si `differing > 0`, añade a `error` "<p>The Rust importer (Preview) and the current importer differ in %1 of %2 streams.</p>", `"\n\n\n\n"` y `details`.
  - Si el importador actual falla, añade "<p>The current importer could not read this file: %1</p>".
- **Diálogo:**
  - `rustPreview` ("Read with the Rust importer (Preview)", con un tooltip: lee PCAP, PCAPNG y gzip sin tshark ni gzip; el importador actual sigue por defecto);
  - y `compareWithLegacy` ("Compare with the current importer", con sangría).
  - Marcar `viaPdml` desmarca y desactiva las dos; desmarcar `rustPreview` desmarca y desactiva `compareWithLegacy`.
- **D38:** en `Port::openStreams()`, tras una apertura correcta, `logWarn(mPortGroupId, mPortId, frameCutWarning(streams.stream()))` si el texto no está vacío. Vale para cualquier archivo de streams, como el aviso de OST-035 al abrir una sesión.

- [ ] **Paso 1: tests que fallan.**
  - **`tst_pcapimport`:** añadir `initTestCase_data()` con `QTest::addColumn<bool>("rustPreview")`, y las filas `legacy` (false) y `rust` (true). `importFile()` pone `{ViaPdml:false, DoDiff:false, RustPreview:QFETCH_GLOBAL}`. Los 14 tests actuales se ejecutan con los dos importadores, 28 casos, sin cambiar sus aserciones.
  - **`tst_captureimport`:**
    - **`rateFollowsLegacyRule_data`:**

      | Fila | Del paquete | Al paquete | Tasa |
      |---|---|---|---|
      | `usec` | 1 s | 1,001 s | 1000.0 |
      | `nsec` | 0 | 500 µs | 2000.0 |
      | `equal` | t | t | ninguna |
      | `decreasing` | 10 s | 5 s | ninguna |
      | `missing` | sin timestamp | — | ninguna |
      | `cross-interface` | (1 s, 999 999 999 ns) | (2 s, 0 ns) | 1e9 |

      En cada fila: `QCOMPARE(packetRate(a, b), expected)`.
    - `frameLenAddsFcs`: `importedFrameLen(0) == 4`, `(60) == 64` y `(262144) == 262148`.
    - `lastStreamKeepsPreviousRate`: los tiempos 0, 1 ms y 3 ms dan las tasas `[1000, 500, 500]`.
    - `singlePacketHasNoRate`: `!has_packets_per_sec()`.
    - `cancelStopsBetweenBatches`: un PCAP de 5000 paquetes, con el progreso poniendo `stop = true` en la primera llamada, devuelve true, 1024 streams y los ids 1 a 1024.
    - `nonEthernetLinkTypeFails`: `pcapng-linktype-105-used` devuelve false, y el error contiene "105".
    - `nonEthernetInterfaceWithoutPacketsIsFine`: `pcapng-linktype-105-unused` devuelve true.
    - `pcapNonEthernetFailsWithoutPackets`: un PCAP clásico con linktype 105 y ningún paquete devuelve false, y el error contiene "non-ethernet encapsulation (105)", como el importador actual.
    - `progressOncePerBatch`: un PCAP de 3000 paquetes de 60 bytes da `progress` 3 veces (lotes de 1024, 1024 y 952), con valores que no decrecen y el último 100.
    - `diffFindsChangedContent`: con un byte cambiado en el stream 3, `differing == 1` y `details.contains("stream 3")`; con listas iguales, `differing == 0`.
    - `compareWithLegacyIsQuietWhenEqual`: `pcap-le-usec.pcap` con `RustPreview` y `CompareWithLegacy` devuelve true y deja `error` vacío.
  - **`tst_pcapimportoptions`** (`QTEST_MAIN`, offscreen):
    - `rustPreviewOffByDefault`: con `{ViaPdml:true}`, `rustPreview` desmarcada y desactivada;
    - `uncheckingPdmlEnablesRust`;
    - `pdmlDisablesRust`: `rustPreview` y `compareWithLegacy` pasan a false;
    - `acceptStoresOptions`: `RustPreview == true`, `CompareWithLegacy == true` y `ViaPdml == false`.
  - **`tst_capturecorpus`:**
    - `rustMatchesReference`: cada captura comparada con `tests/corpus/rust/<archivo>.txt`;
    - `referencesAgree`: si existen las dos referencias, `legacy == rust`, salvo las líneas de `expected-differences.txt` (`<archivo> <E1..E6> <motivo>`).
- [ ] **Paso 2:** ver que fallan.
- [ ] **Paso 3:** implementar el servicio, la tasa, la comparación (`google::protobuf::util::MessageDifferencer`, comparación de `double` EXACT), la rama de `open()`, el diálogo y D38.
- [ ] **Paso 4:** generar `tests/corpus/rust/*.txt` (`OST_CORPUS_WRITE_REFERENCES=1`) y revisar a mano cada diferencia con legacy. Las diferencias esperadas:
  - **E1**, magia desconocida: el actual prueba `tshark`;
  - **E2**, PCAPNG: el actual necesita `tshark`;
  - **E3**, SPB sin timestamp;
  - **E4**, PCAPNG con varios linktypes;
  - **E5**, gzip: el actual necesita `gzip`;
  - **E6**, el texto de error (la categoría coincide).
  - Cualquier otra diferencia es un FAIL.
- [ ] **Paso 5:** ctest completo en Windows Debug y Release y en las tres configuraciones de WSL: 40 de 40, y `tst_pcapimport` con 28 casos en PASS.
- [ ] **Paso 6 (Opus, con tu aprobación):** prueba en la app real, sin tráfico, por UIA.
  - Abrir el diálogo de importación y comprobar las dos casillas y sus estados.
  - Importar `pcapng-le-single.pcapng.gz` en Preview a un puerto del loopback de Npcap: 3 streams, sin `tshark` ni `gzip` en el PC.
  - Importar `pcap-max-packet.pcap`: el aviso D38 en Logs.
  - No se pulsa Apply ni Start.
- [ ] **Paso 7:** commit `feat: Rust Preview import of PCAP/PCAPNG/gzip with legacy comparison`.

---

### Tarea OST-107: informe diferencial, rendimiento y documentos (backlog CAP-014; Anexo C CAP-010 y CAP-011)

**Archivos:**
- Crear:
  - `tests/captureimporttool.cpp`: `add_executable` sin `add_test`, enlazado con `ostprotogui`;
  - `rust/crates/ost-capture/examples/scan.rs`;
  - `docs/next/FFI_CONTRACT.md`, `docs/next/CAPTURE_FORMAT_SUPPORT.md` y `docs/next/IMPORT_COMPATIBILITY_REPORT.md`.
- Modificar:
  - `tools/capture-corpus/make_corpus.py` (`--large`) y `tests/CMakeLists.txt`;
  - en `docs/next/`: `README.md` (índice), `FINDINGS-1.3.0.md` (F-02 y F-06 pasan a parcial, con la evidencia), `SECURITY_MODEL.md` (fila de la importación PCAP) y `ARCHITECTURE.md` (sección de Rust);
  - `README.md`: la opción Preview y Rust como requisito del build;
  - `CLAUDE.md`: Rust en la tabla de toolchain, `rust/` en la estructura, órdenes cargo y la regla de `CARGO_TARGET_DIR`;
  - `.claude/skills/ostinato-build-windows/SKILL.md`: los pasos de Rust.

**Interfaces:**
- Consume `compareStreamLists()`, `CaptureImportService` y `PcapFileFormat` (OST-106), y el informe de fuzzing (OST-104).
- `captureimporttool compare <archivo>...` escribe una línea por archivo: `<archivo> legacy=ok|fail(<texto>) rust=ok|fail(<código>) streams=<n> differing=<n>`.
- `captureimporttool bench --importer legacy|rust <archivo>` escribe `elapsed_ms=<n> peak_rss_kib=<n>`. La memoria se lee con `GetProcessMemoryInfo` en Windows y con `getrusage(RUSAGE_SELF)` en Linux.

- [ ] **Paso 1:** `captureimporttool compare tests/corpus/*`, en Windows y en WSL: 0 diferencias no explicadas. La tabla completa va al informe. Opcional: tus capturas reales, solo con tu permiso y sin versionarlas.
- [ ] **Paso 2:** rendimiento.
  - `make_corpus.py --large out/corpus-large/{10m,100m,1g}.pcap`.
  - 3 ejecuciones por importador y tamaño, en Release, en el mismo disco; se anota la mediana y los datos brutos.
  - Aceptación del plan maestro: Rust ≤ legacy en tiempo con 1 GB. Si no se cumple, BLOCKED con el perfil, sin cambiar el comportamiento por defecto.
  - En WSL: `/usr/bin/time -v cargo run --release --example scan -- out/corpus-large/4g.pcap`, con "Maximum resident set size" ≤ 64 MiB (Anexo C CAP-005).
- [ ] **Paso 3:** documentos.
  - `FFI_CONTRACT`: la versión 1, cada tipo, la propiedad, los hilos, los errores, los límites y cxx 1.0.205.
  - `CAPTURE_FORMAT_SUPPORT`: los formatos, los bloques, los linktypes, las bases de tiempo, los límites y la tabla del corpus.
  - `IMPORT_COMPATIBILITY_REPORT`: el resultado por archivo, E1 a E6, el rendimiento y la recomendación para la Fase 2b.
- [ ] **Paso 4:** verificación final.
  - ctest completo y cargo (fmt, clippy, test y deny) en Windows y WSL.
  - `git diff main --stat` sin los archivos del About.
  - `git grep -n` de rutas personales y del teléfono: sin resultados.
- [ ] **Paso 5:** commit `docs: capture FFI contract, format support and import compatibility report`.

---

## Comandos de verificación

**Windows**, en PowerShell, en el worktree:

```powershell
& 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\Tools\Launch-VsDevShell.ps1' -Arch amd64 -HostArch amd64 -SkipAutomaticLocation
$env:PATH = "C:\Qt\6.12.1\msvc2022_64\bin;$env:USERPROFILE\.cargo\bin;$env:PATH"
$env:CARGO_TARGET_DIR = "out/cargo/windows"
cmake --preset msvc-release; cmake --build --preset msvc-release; ctest --preset msvc-release
cmake --preset msvc-debug;   cmake --build --preset msvc-debug;   ctest --preset msvc-debug
cargo fmt --manifest-path rust/Cargo.toml --all -- --check
cargo clippy --manifest-path rust/Cargo.toml --workspace --all-targets --locked -- -D warnings
cargo test --manifest-path rust/Cargo.toml --workspace --locked
cargo deny --manifest-path rust/Cargo.toml check
```

**WSL Ubuntu:**

```bash
export CARGO_TARGET_DIR=out/cargo/linux
for p in linux-release linux-clang-release linux-asan; do
  cmake --preset $p && cmake --build --preset $p && ctest --preset $p || break
done
cargo test --manifest-path rust/Cargo.toml --workspace --locked
python3 tools/capture-corpus/make_corpus.py --check tests/corpus
```

Al final de la fase: Windows Debug y Release y las tres configuraciones de Linux con 40 de 40; `cargo test` en ok; corpus reproducible; CI de Windows, Linux y Rust en verde tras el push aprobado.

## Cambios de CI (resumen)

| Workflow | Cambio | Tarea |
|---|---|---|
| `windows.yml` | instalar la toolchain de `rust-toolchain.toml`; caché de cargo por `rust/Cargo.lock`; el build ya compila `ost-ffi` con Corrosion | OST-101 |
| `linux.yml` | lo mismo en las 3 configuraciones; paso `make_corpus.py --check` | OST-101, OST-102 |
| `rust.yml` (nuevo) | fmt, clippy `-D warnings`, `cargo test --locked`, `cargo deny check` (advisories de RustSec incluidos, que sustituye a cargo-audit), avisos de terceros regenerados y comparados | OST-101, OST-105 |
| `fuzz.yml` (nuevo) | diario y manual, nightly fijado, 10 min por target, artefactos si hay fallo | OST-104 |

Todas las acciones van fijadas por SHA, con `permissions: contents: read` y `persist-credentials: false`. Ningún secreto.

## Aprobaciones que necesito de ti

1. **Instalar rustup y Rust 1.100.1** (rustfmt y clippy), en Windows (`rustup-init.exe` de win.rustup.rs) y en WSL (sh.rustup.rs). OST-101, paso 1.
2. **Dependencias nuevas**, con versión fijada, y sus transitivas, que el brief lista tras `cargo tree`; deny rechaza cualquier licencia fuera de la lista permitida:
   - `cxx` y `cxx-build` 1.0.205 (MIT o Apache-2.0; arrastran `foldhash`, Zlib);
   - **Corrosion 0.6.1** (MIT, solo para el build, por FetchContent con SHA-256);
   - `pcap-parser` 0.17.0 (MIT o Apache-2.0);
   - `flate2` 1.1.11 (MIT o Apache-2.0, con miniz_oxide).
3. **Herramientas por `cargo install --locked`**, con versión fijada: `cargo-deny` (OST-101) y `cargo-about` (OST-105).
4. **Fuzzing (OST-104):** un nightly fijado por fecha y `cargo-fuzz`; 24 h de CPU en WSL (unas 6 h con 4 núcleos); `sudo apt-get` solo si falta un paquete.
5. **Opcional:** `sudo apt-get install tshark` en WSL, para las referencias PCAPNG del importador actual. Sin él, el informe las da como "no disponible".
6. **Prueba en la app real sin tráfico** (OST-106, paso 6), y **push y PR** de la rama `worktree-next-fase2` al final, cuando la CI pueda verificarse.
7. **Briefs de riesgo alto** (OST-101, 103 y 105): te los enseño antes de pasarlos al implementer, como pide §34.7.

## Riesgos

| Riesgo | Prob. | Mitigación |
|---|---|---|
| cxx-build no deja el header donde Corrosion lo busca, o hace falta `cxxbridge-cmd` | Media | Smoke de OST-101 antes de escribir el bridge; plan B `corrosion_add_cxxbridge`, con otra aprobación |
| LNK2038/LNK4098 en Debug por `/MD` frente a `/MDd` | Media | `corrosion_set_env_vars(... CXXFLAGS=-MDd)`; `msvc-debug` obligatorio en OST-101 y OST-105 |
| CXX 1.0.205 no admite `Vec<PacketMeta>` dentro de `PacketBatch` | Baja | Smoke; tipo opaco con getters (§11.1) |
| pcap-parser 0.17.0 lleva 16 meses sin publicar y tiene fallos con entradas raras | Media | Comprobaciones propias de longitudes y secciones; 24 h de fuzzing; si falla, corrección propia o un fork aprobado |
| pcap-parser devuelve el relleno del bloque en EPB y SPB | Alta | Se toma `caplen`; test `pcapng_padding_not_in_data` |
| Las tasas de Preview difieren en el último bit de las del importador actual | Baja | Mismo cociente racional y una sola división IEEE (`1e9/Δns` es igual a `1e6/Δµs`); 28 casos de `tst_pcapimport` y `referencesAgree` |
| Sin `tshark`, no hay referencia legacy de los PCAPNG | Alta | Verdad del generador (`.expect`); `tshark` opcional en WSL (aprobación 5) |
| La CI tarda más (toolchain y crates) | Media | Caché de cargo; solo se compila `ost-ffi`; timeout de 90 min |
| `linux-asan` o Clang no enlazan bien con el staticlib | Baja | Las 3 configuraciones en OST-101 |
| Licencias de transitivas inesperadas (Unicode-3.0, BSD) | Media | `deny.toml` con lista cerrada; revisión una a una en OST-103 y OST-105 |
| Conflicto al traer la fase a la copia de `main`, que tiene cambios locales sin commitear en `CLAUDE.md`, `README.md`, `SKILL.md` y `make_release.py` | Media | Esta fase no toca `make_release.py`; el merge va por PR y la copia local se actualiza como en la Fase 1, con tu decisión |
| Una ruta de Windows con surrogates sueltos no pasa a UTF-8 | Baja | `Io` con mensaje; documentado en `FFI_CONTRACT` |
| `stop_` es un `bool` que escribe el hilo GUI y lee el de trabajo (patrón existente) | Baja | Sin cambios en esta fase; anotado para la 2b |
| Las versiones fijadas quedan viejas el día de ejecutar | Media | Comprobación en OST-101, paso 2, y pregunta antes de cambiar |
| La importación de capturas enormes agota la memoria con un stream por paquete (igual que hoy) | Media | Fuera de alcance; el benchmark lo mide y el informe lo anota para la 2b |

## Complejidad

**Alta.** Estimación, contando la revisión de Opus:
- OST-101: 1-2 días, más la instalación.
- OST-102: 2-3 días.
- OST-103: 1,5-2 semanas.
- OST-104: 1 día de preparación, 6 h de ejecución y el triaje.
- OST-105: 4-5 días.
- OST-106: 1-1,5 semanas.
- OST-107: 3-4 días.

Total: **5-7 semanas**, dentro de las 5-8 del plan maestro (`:403-404`).

## Aceptación

- [ ] OST-101 a OST-107 commiteadas en `worktree-next-fase2`, cada una con su brief, su informe, el PASS de Opus y una entrada en `.claude/orchestrator-log.md`.
- [ ] Anexo C del v1.8:
  - CAP-001 a CAP-004: tests de OST-103 y corpus;
  - CAP-005: `batch_respects_limits` y RSS ≤ 64 MiB con 4 GB (OST-107);
  - CAP-006: los tests de gzip;
  - CAP-007: `tst_rustffi` y `tst_rustcapturereader` en Windows/MSVC y Linux;
  - CAP-008: revisión, clippy y `forbid(unsafe_code)`;
  - CAP-009: `same_input_same_output`;
  - CAP-010: `referencesAgree` y el informe sin diferencias no explicadas;
  - CAP-011: el benchmark con datos brutos;
  - CAP-012: `Cargo.lock`, `cargo deny`, los avisos instalados y el SBOM con los crates.
- [ ] 24 h de CPU de fuzzing sin pánicos sin corregir (`FUZZING_REPORT.md`).
- [ ] Rust ≤ legacy en tiempo con el PCAP de 1 GB, o BLOCKED documentado.
- [ ] Debug y Release en Windows y las 3 configuraciones de Linux en verde.
- [ ] El importador actual sigue siendo el de por defecto: con las opciones por defecto, `tst_pcapimport` (fila `legacy`) y `tst_capturecorpus` (`legacyMatchesReference`) no cambian.
- [ ] `drone.exe` sin Rust. `FFI_CONTRACT`, `CAPTURE_FORMAT_SUPPORT` e `IMPORT_COMPATIBILITY_REPORT` escritos; F-02 y F-06 actualizados.
- [ ] Ningún dato personal ni cambio local del About en los commits; push y PR solo con tu aprobación.

## Fuera de alcance (Fase 2b y siguientes)

- Que Rust pase a ser el importador por defecto, el fin de gzip y tshark en la ruta actual, y `PacketSource` para PDML: OST-111 y OST-112.
- El comparador que sustituye a DoDiff (OST-113), y retirar `readPacket` y `convertToStandardPcap` o exportar PCAPNG (OST-114).
- Una política de FCS configurable por interfaz: en esta fase, F-06 queda explícita y probada, pero fija.
- BPF (CAP-007 del backlog).
- Límite del número de streams.
- Fixtures de sesiones y RPC (F-17, OST-302).
- Rust en `drone`.
- Filtros `*.pcapng` en el diálogo de abrir.
