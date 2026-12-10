# Brief de implementación — OST-105: bridge `ost-ffi`, adaptador C++, avisos de terceros y SBOM

- **Plan:** `docs/superpowers/plans/2026-12-10-ostinato-next-fase2-rust-capture.md`, tarea OST-105 (Anexo C CAP-007, CAP-008 y CAP-012).
- **Riesgo (§34.7):** alto. Es el primer código Rust que entra en `ostprotogui` y cambia el contrato ABI entre Rust y C++. Toca el empaquetado (avisos y SBOM) y la CI.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase2`, rama `worktree-next-fase2`, base `383af61`.

## Objetivo

El bridge CXX de `ost-ffi` sustituye las funciones de humo de OST-101 por el contrato de captura versión 1, sobre `ost-capture`. Un adaptador C++ (`common/capture/`) lo envuelve en tipos de Qt.

Además:
- los avisos de terceros de las crates enlazadas se generan, se versionan y se instalan con la distribución;
- `make_sbom.py` añade esas crates al SBOM;
- la CI comprueba que los avisos están al día.

La GUI no cambia: el importador que lo usa llega en OST-106.

## Comportamiento actual (evidencia)

**`ost-ffi`**
- **El bridge de humo:** `rust/crates/ost-ffi/src/lib.rs` define `ffi_version`, `smoke_batch` y `smoke_checked`, con `#[allow(unsafe_code)]` solo en el módulo del bridge, y `CAPTURE_FFI_VERSION = 1`.
- **Dependencias:** solo `cxx` (`rust/crates/ost-ffi/Cargo.toml:14-15`). No hay `build.rs`.
- **Cómo se genera el bridge** (`cmake/OstRust.cmake`):
  - `corrosion_import_crate(... CRATES ost-ffi CRATE_TYPES staticlib LOCKED)` (`:28-32`);
  - `corrosion_add_cxxbridge(ostcapture_ffi CRATE ost_ffi FILES lib.rs)` (`:39`), con `cxxbridge` 1.0.206 desde `PATH`;
  - el header es `"ostcapture_ffi/lib.h"`, y `"rust/cxx.h"` acompaña;
  - en Debug con MSVC, `CFLAGS/CXXFLAGS=-MDd` (`:44-46`).
- **El único consumidor:** `tests/tst_rustffi.cpp`, con `versionIsOne`, `vecOfSharedStructsCrossesBridge`, `countIsClamped` y `errorBecomesRustError`, registrado en `tests/CMakeLists.txt:300-301` (`LIBS ostcapture_ffi`).

**`ost-capture`** (`7a3a83b`; el fuzzing de OST-104 sigue en curso sobre él)
- `CaptureReader::open(&Path, OpenOptions) -> Result<_, CaptureError>` solo falla con `Io`; un error de cabecera queda en `error()` y en el primer lote (`reader.rs:83-92`).
- Además: `info() -> &FileInfo` (con `header: Option<Header>`), `error()`, `counts()` y `next_batch(max_packets, max_bytes) -> Batch` (`reader.rs:132-149`).
- `ErrorCode` tiene 13 valores, el último `OutOfMemory` (`error.rs`).
- `Interface::fcs_len` es `Option<u8>` y `PacketMeta::timestamp` es `Option<Timestamp>` (`model.rs`).
- La cabecera se guarda antes de dar `UnsupportedVersion` (`reader.rs:317-324`, `:538-546`).

**C++**
- `ostprotogui` es STATIC, con sus enlaces PUBLIC (`common/CMakeLists.txt:131-269`). La enlazan `ostinato` (`client/CMakeLists.txt:80-85`) y varios tests.
- `drone` no la enlaza (`server/CMakeLists.txt:63-71`).
- **Patrón de test con el corpus:** `tst_capturecorpus` usa `SOURCES linkstubs.cpp`, `LIBS ostprotogui ostproto ostversion Qt6::Widgets` y `OST_CORPUS_DIR` (`tests/CMakeLists.txt:53-59`).
- `fnv1a64` está en `tests/corpusdump.h:31-39`.
- **El formato `.expect`**, y cómo lo compara el test de Rust, está en `rust/crates/ost-capture/tests/support/mod.rs:321-426`:
  - `render` agrupa las líneas en cuatro partes: cabecera (`format`, `gzip`, `header`), `interface`, `packet` y `end`;
  - `compare_parts` compara parte por parte.

**Empaquetado**
- `CMakeLists.txt:60` instala `COPYING` en la raíz de la distribución.
- **`packaging/make_sbom.py`:**
  - solo usa la stdlib y no lanza procesos;
  - los paquetes enlazados estáticamente van como `STATIC_LINK` desde `SPDXRef-Package-ostinato` (vcpkg en `:409-417`, qhexedit2 en `:449-455`);
  - un archivo de la distribución que no reconoce queda como `'other'`, con el comentario "component not identified" (`:232`, `:381-382`).
- `make_release.py:143-144` llama a `build_sbom` con los argumentos de la línea de órdenes.

**Herramientas y CI**
- **cargo-about 0.9.3:** es la última versión (crates.io, 2026-10-26; MIT OR Apache-2.0) y ya está instalada en Windows (`cargo-about --version`). En WSL no está comprobada.
- **El binario de la release `0.9.3`** que usará la CI:
  - archivo: `cargo-about-0.9.3-x86_64-unknown-linux-musl.tar.gz`, de 6 843 671 bytes;
  - SHA-256 según la API de GitHub: `3ad1e94ea1e63d69d1961f4fb15ccbbe9575d906111f96d2cb4dce6df48f71b4`.
- **`rust.yml`:** instala cargo-deny con `.github/scripts/install-cargo-deny.sh`, un binario con el SHA-256 fijado (`:67-73`). Ese patrón se copia para cargo-about.

## Alcance permitido

**Crear:**
- `common/capture/capturetypes.h` y `common/capture/rustcapturereader.{h,cpp}`;
- `tests/tst_rustcapturereader.cpp`;
- `rust/about.toml`, `rust/about.hbs` y `rust/THIRD-PARTY-NOTICES.txt` (generado);
- `.github/scripts/install-cargo-about.sh`.

**Modificar:**
- `rust/crates/ost-ffi/{Cargo.toml,src/lib.rs}`, y crear `src/guard.rs` si conviene;
- `rust/Cargo.lock`, solo con la arista `ost-ffi → ost-capture`, sin crates nuevas;
- `common/CMakeLists.txt`, `tests/CMakeLists.txt`, `tests/tst_rustffi.cpp` y `CMakeLists.txt` (la línea de instalación);
- `packaging/make_sbom.py`;
- `.github/workflows/rust.yml` y `.gitattributes`;
- `docs/next/DEPENDENCIES.md`.

## Fuera de alcance

- `common/pcapfileformat.*`, el diálogo de importación, `CaptureImportService` y cualquier cambio visible en la GUI. Son de OST-106.
- `ost-capture`. Si hace falta cambiarlo, BLOCKED.
- `drone` y `server/`.
- `make_release.py`.
- Regenerar `docs/next/sbom/ostinato.spdx.json`: ver la desviación 3.
- `ARCHITECTURE.md`, `FFI_CONTRACT.md` y el resto de documentos de OST-107.
- Instalaciones distintas de la de cargo-about en WSL, y nada de `sudo`.

## Diseño

### 1. Contrato del bridge, versión 1 (`rust/crates/ost-ffi/src/lib.rs`)

```rust
#[cxx::bridge(namespace = "ostinato::capture")]
mod ffi {
    #[repr(u32)] enum CaptureFormat { Unknown = 0, Pcap = 1, PcapNg = 2 }
    #[repr(u32)] enum ErrorCode {
        NoError = 0, Io = 1, NoMagic = 2, TruncatedFileHeader = 3, NotACapture = 4,
        UnsupportedVersion = 5, TruncatedPacketHeader = 6, TruncatedPacketData = 7,
        PacketTooLarge = 8, CapturedAboveSnapLen = 9, MalformedBlock = 10,
        DecompressedLimit = 11, CorruptCompressed = 12, Internal = 13, OutOfMemory = 14,
    }
    #[repr(u32)] enum BatchStatus { More = 0, Eof = 1, Failed = 2 }

    struct CaptureError { code: ErrorCode, message: String, packet_index: u64, byte_offset: u64 }
    struct OpenOptions { max_packet_bytes: u32, max_decompressed_bytes: u64 }
    struct CaptureInfo {
        api_version: u32, format: CaptureFormat, gzip: bool, file_size: u64,
        has_header: bool, version_major: u16, version_minor: u16, big_endian: bool,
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
        fn ffi_version() -> u32;
        fn open(path_utf8: &str, options: &OpenOptions) -> Result<Box<CaptureReader>>;
        fn info(reader: &CaptureReader) -> Result<CaptureInfo>;
        fn next_batch(reader: &mut CaptureReader, max_packets: u32, max_bytes: u32)
            -> Result<PacketBatch>;
    }
}
```

Cambios respecto al plan (desviación 1):
- `NoError` en vez de `None`, porque las cabeceras X11 definen la macro `None`;
- se añade `OutOfMemory = 14`, que añadió OST-103;
- se añade `has_header`.

**Semántica:**
- **`Err` (`rust::Error`) solo significa un pánico capturado.**
  - Cada función que puede fallar pasa por `guarded`: `std::panic::catch_unwind(AssertUnwindSafe(..))`. El texto del error es `"internal error in the capture library: <mensaje del pánico>"`, con el payload si es `&str` o `String`.
  - Después de un pánico, el lector queda envenenado: `poisoned: Cell<bool>`, porque `info` toma `&self`. Toda llamada posterior devuelve `Err`.
  - Las funciones del lector usan una ayuda `fn with_reader<T>(r, f) -> Result<T, InternalError>`, que es la que el test de envenenamiento llama con un cierre que entra en pánico.
- **Los errores de datos van como valores:**
  - `open` devuelve siempre un lector. Si el archivo no se abre, el lector queda en un estado `Failed(CaptureError Io)`: `info().error.code == Io`, `format Unknown`, `file_size 0`, y cada `next_batch` da `Failed` con ese error.
  - Un `ost_capture::ErrorCode` pasa al del bridge con un `match` exhaustivo, sin `_`. Así, un código nuevo rompe la compilación.
  - `CaptureInfo.error` lleva `NoError` y `message` vacío si no hay error.
- **El resto de campos:**
  - `CaptureInfo` junta `info()`, `counts()` y `error()`;
  - `has_header=false` deja las versiones y `big_endian` a 0/false;
  - `fcs_len` vale −1 si es `None`;
  - una SPB da `timestamp_present=false` y los tres campos de tiempo a 0;
  - `api_version = CAPTURE_FFI_VERSION`;
  - `path_utf8` se convierte con `Path::new` (std pasa a UTF-16 en Windows).
- **Lints y crates:**
  - `ost-ffi` añade `ost-capture = { path = "../ost-capture" }` y sigue con `cxx`;
  - se quitan las funciones y tipos de humo;
  - `#[allow(unsafe_code)]` sigue solo en el módulo del bridge;
  - nada de `unwrap`, `expect` ni indexación fuera de los tests.

### 2. Adaptador C++ (`common/capture/`)

**`capturetypes.h`** solo usa Qt, sin CXX. Va en `namespace OstCapture`:
- `enum class Format : quint32 { Unknown = 0, Pcap = 1, PcapNg = 2 }`;
- `enum class ErrorCode : quint32`, con los 15 valores de arriba y los mismos números;
- `enum class BatchStatus : quint32 { More = 0, Eof = 1, Failed = 2 }`.

Y estas estructuras:
- `Error`: `code`, `message` (`QString`), `packetIndex` y `byteOffset`;
- `OpenOptions`: `maxPacketBytes = 262144` y `maxDecompressedBytes = 4294967296ULL`;
- `Info`: `format`, `gzip`, `fileSize`, `hasHeader`, `versionMajor`, `versionMinor`, `bigEndian`, `sections`, `interfaces`, `packets` y `error`;
- `Interface`: `section`, `id`, `linkType`, `snapLen`, `tsBase = 10`, `tsExponent = 6`, `tsOffsetSeconds`, `fcsLen = -1` y `name`;
- `PacketMeta`: `index`, `section`, `interfaceId`, `capturedLen`, `originalLen`, `hasTimestamp`, `ticks`, `seconds`, `nanos` y `dataOffset`;
- `Batch`: `status = Failed`, `error`, `data` (`QByteArray`), `packets` (`QList<PacketMeta>`), `newInterfaces` (`QList<Interface>`) y `fileOffset`.

Añade también `const char *errorCodeName(ErrorCode)`, que devuelve el nombre del `.expect` (`"Io"`, `"NotACapture"`…).

**`rustcapturereader.h`:**

```cpp
class RustCaptureReader {
public:
    static constexpr quint32 kFfiVersion = 1;
    RustCaptureReader();
    ~RustCaptureReader();
    RustCaptureReader(const RustCaptureReader &) = delete;
    RustCaptureReader &operator=(const RustCaptureReader &) = delete;
    bool open(const QString &fileName, const OstCapture::OpenOptions &options, OstCapture::Error &error);
    OstCapture::Info info() const;
    OstCapture::Batch nextBatch(quint32 maxPackets, quint32 maxBytes);
private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};
```

**`rustcapturereader.cpp`** es el único archivo que incluye `"ostcapture_ffi/lib.h"`.

- **`open()`:**
  - comprueba `ffi_version() == kFfiVersion`; si no coinciden, devuelve false con `Internal` "capture library version %1, expected %2";
  - pasa el nombre con `fileName.toUtf8()` a `rust::Str`;
  - si `info().error.code != NoError`, devuelve false con ese error.
- **Excepciones:** cada llamada al bridge va en `try`, y `catch (const std::exception &)` cubre `rust::Error` y el `std::invalid_argument` de `rust::Str`. Una excepción da `ErrorCode::Internal` con `what()`, y el adaptador no vuelve a llamar al bridge: `nextBatch` devuelve ese mismo `Failed`.
- **Sin abrir:** `nextBatch` sin un `open()` correcto devuelve `Failed` con `Internal` "not open". Pero si `open()` falló por un error de datos, el lector de Rust existe y sigue dando su `Failed`.
- **Conversiones:**
  - `rust::Vec<uint8_t>` a `QByteArray`, con una copia por lote;
  - `rust::String` a `QString::fromUtf8`.
- **Comprobaciones de compilación:** un `static_assert` por cada valor de `ErrorCode`, `Format` y `BatchStatus` compara `OstCapture` con `ostinato::capture`.

**CMake:**
- las tres fuentes van en la lista de `ostprotogui`;
- `target_link_libraries(ostprotogui PRIVATE ostcapture_ffi)`. Al ser una biblioteca STATIC, CMake propaga el enlace como `$<LINK_ONLY>` a quien enlace `ostprotogui`, sin exponer el header generado;
- `ostinato.exe` no contendrá código Rust hasta que OST-106 lo use, porque el enlazador no extrae un objeto que nadie referencia.

### 3. Avisos de terceros (`rust/about.toml`, `rust/about.hbs`, `rust/THIRD-PARTY-NOTICES.txt`)

- **Qué cubren:** el grafo de dependencias normales de `ost-ffi`.
- **Configuración de `about.toml`:**
  - `accepted`: las licencias que admite `rust/deny.toml`, en el mismo orden de preferencia;
  - `targets = ["x86_64-pc-windows-msvc", "x86_64-unknown-linux-gnu"]`;
  - sin dependencias de build ni de dev;
  - `private = { ignore = true }`, para no listar las crates propias (`publish = false`);
  - `no-clearly-defined = true`, para no consultar la red.

  Comprueba los nombres de las opciones con `cargo about --help` y `cargo about generate --help`.
- **Plantilla:** `about.hbs` genera texto plano: un título, y para cada licencia su nombre, las crates con su versión y el texto completo.
- **El archivo generado** se versiona con `eol=lf` en `.gitattributes`.
- **Mismo resultado en las dos plataformas:** generado en Windows y en WSL debe dar los mismos bytes.
- **Instalación:** `CMakeLists.txt`, en el bloque de Windows, tras `install(FILES COPYING ...)`: `install(FILES rust/THIRD-PARTY-NOTICES.txt DESTINATION .)`.
- **`.github/scripts/install-cargo-about.sh`:** la copia de `install-cargo-deny.sh` para cargo-about 0.9.3, con el SHA-256 de arriba.
- **`rust.yml`:**
  - tras cargo-deny, un paso que instala cargo-about con el script y otro que regenera los avisos y hace `git diff --exit-code -- rust/THIRD-PARTY-NOTICES.txt`;
  - el script se añade a los dos `paths:`.

### 4. SBOM (`packaging/make_sbom.py`)

- **Una función nueva, `_rust_crates(repo)`:**
  - ejecuta `cargo metadata --locked --offline --format-version 1 --filter-platform x86_64-pc-windows-msvc --manifest-path <repo>/rust/Cargo.toml` con `subprocess.run([...], check=True)`, sin shell. Toma `cargo` de `PATH` y, si no está, de `~/.cargo/bin`;
  - recorre `resolve.nodes` desde `ost-ffi`, solo por las aristas con un `dep_kinds` de `kind` nulo (normal);
  - se salta las crates `proc-macro`, porque no se enlazan, y las de ruta (`source` nulo), que son propias;
  - lee el SHA-256 de cada una del campo `checksum` de `rust/Cargo.lock`, con `tomllib`.
- **Un paquete SPDX por crate:**
  - `name`, `versionInfo`;
  - `downloadLocation`: `https://crates.io/api/v1/crates/<n>/<v>/download`;
  - `checksums` SHA256;
  - `licenseDeclared` y `licenseConcluded`: la expresión de `cargo metadata`;
  - `externalRefs` purl `pkg:cargo/<n>@<v>`;
  - una relación `STATIC_LINK` desde `SPDXRef-Package-ostinato`, como vcpkg.
- **Falla con `SbomError`** si no encuentra cargo, si la lista sale vacía, o si una crate no tiene licencia o checksum o su licencia lleva `/`.
- **`rust/THIRD-PARTY-NOTICES.txt`**, ya instalado como `THIRD-PARTY-NOTICES.txt`, deja de ser "component not identified": su comentario dice "Licenses of the Rust crates linked into Ostinato (rust/THIRD-PARTY-NOTICES.txt, generated by cargo-about)".

### 5. `docs/next/DEPENDENCIES.md`

- En las filas de `cxx`, `flate2` y sus transitivas, "not linked until OST-105" pasa a: "in `ostprotogui` (static); in `ostinato.exe` once the importer uses it (OST-106); never in `drone.exe`".
- Filas nuevas:
  - cargo-about 0.9.3 (build tool, MIT OR Apache-2.0, binario de la CI con SHA-256 fijado);
  - `THIRD-PARTY-NOTICES.txt`.

## Tests

### Rust (`ost-ffi`, en `src/lib.rs`)

Los tests leen el corpus desde `env!("CARGO_MANIFEST_DIR")/../../../tests/corpus`.

1. `version_is_one`.
2. `guard_turns_panic_into_error`: `guarded(|| -> u32 { panic!("boom") })` es `Err`, y el texto contiene `"internal error"` y `"boom"`.
3. `panic_poisons_the_reader`: un `with_reader` con un cierre que entra en pánico hace que `info` y `next_batch` devuelvan después `Err`.
4. `open_missing_file_reports_io`: `open` es `Ok`. Después, `info().error.code == Io`, y dos `next_batch` dan `Failed` e `Io`.
5. `maps_a_pcap`, sobre `pcap-le-usec.pcap`:
   - `info` da `format Pcap`, `has_header` y la versión 2.4;
   - `next_batch(2, 0)` da 2 paquetes y una interfaz con `link_type 1`, `ts_base 10`, `ts_exponent 6` y `fcs_len -1`;
   - el paquete 0 tiene `timestamp_present`, `ts_ticks == 1700000000000000`, `ts_seconds == 1700000000`, `ts_nanos == 0` y `data_offset == 0`;
   - el lote siguiente da 1 paquete y luego `Eof`, y `info().packet_count == 3`.
6. `spb_has_no_timestamp`, sobre `pcapng-spb.pcapng`: `timestamp_present == false` y los tres campos a 0.
7. `failed_reader_stays_failed`, sobre `pcap-trunc-packet-data.pcap`:
   - el primer lote da `Failed`, con 1 paquete, `TruncatedPacketData` y `packet_index 1`;
   - el siguiente da `Failed`, igual y sin paquetes.
8. `error_codes_keep_their_numbers`: los 13 códigos de `ost_capture` pasan a los valores 1 a 12 y 14, todos distintos.

### C++

**`tests/tst_rustcapturereader.cpp`**, nuevo. Usa `QTEST_GUILESS_MAIN`, `OST_CORPUS_DIR` y `fnv1a64` de `corpusdump.h`, y se registra como `tst_capturecorpus`.

1. `versionMatches`: `QCOMPARE(ostinato::capture::ffi_version(), RustCaptureReader::kFfiVersion)`. Es el único test que incluye el header generado.
2. `corpusMatchesExpectations` / `_data()`, una fila por cada captura con `.expect` (44 filas):
   - lee con lotes `(7, 300000)`;
   - genera las líneas con el formato de `render` de `support/mod.rs`, con `errorCodeName` para `end error`;
   - compara con el `.expect` parte por parte (cabecera, `interface`, `packet` y `end`), con `QCOMPARE` sobre `QStringList`.
3. `readsPcapInBatches`: con lotes de 2 sobre `pcap-le-usec.pcap`, los bytes del paquete 0 son los del archivo en el desplazamiento 40, y `dataOffset` del paquete 1 del primer lote es 60.
4. `unicodePath`: el mismo archivo copiado a `QTemporaryDir` como `u"captura \u00f1 \u65e5\u672c.pcap"`, con escapes y no un literal UTF-8, da 3 paquetes y `Eof`.
5. `missingFile`: `open()` es false con `code == Io`, y `nextBatch` da `Failed` con `Io`.
6. `notACapture`: `pcapng-not-a-capture.pcapng` da `open()` false con `NotACapture`, e `info().format == Unknown`.
7. `failedBatchCarriesPacketsBefore`: `pcap-trunc-packet-data.pcap` da 1 paquete, `Failed`, `TruncatedPacketData` y `packetIndex 1`.
8. `gzipPcapng`: `pcapng-le-single.pcapng.gz` da `format PcapNg` y `gzip == true`.
9. `limitsFromOptions`: `pcap-le-usec.pcap.gz` con `maxDecompressedBytes = 1024` acaba en `Failed` con `DecompressedLimit`.

**`tests/tst_rustffi.cpp`:**
- quita los tres tests de humo y conserva `versionIsOne`;
- añade `rawBridgeReadsAPcap`, que usa el bridge sin el adaptador: `open` sobre `pcap-le-usec.pcap`, `next_batch(65536, 0)` con 3 paquetes, el tamaño de `data` igual a la suma de `captured_len`, y `Eof` en la siguiente llamada.

  Necesita `OST_CORPUS_DIR`.

Con esto, `ctest` pasa de 37 a 38 tests.

**Sin test automático:** la rama `catch (const std::exception &)` del adaptador ante un pánico de verdad, porque el contrato no tiene ningún gancho para provocarlo. Se revisa leyendo el código; el envenenamiento se prueba en Rust (test 3).

## Comandos

### Windows (PowerShell)

```powershell
& 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\Tools\Launch-VsDevShell.ps1' -Arch amd64 -HostArch amd64 -SkipAutomaticLocation *> $null
$env:PATH = "C:\Qt\6.12.1\msvc2022_64\bin;$env:USERPROFILE\.cargo\bin;$env:PATH"
$env:CARGO_TARGET_DIR = "out/cargo/windows"
cargo fmt --manifest-path rust/Cargo.toml --all -- --check
cargo clippy --manifest-path rust/Cargo.toml --workspace --all-targets --locked -- -D warnings
cargo test --manifest-path rust/Cargo.toml --workspace --locked
cargo deny --manifest-path rust/Cargo.toml check
cmake --preset msvc-release; cmake --build --preset msvc-release; ctest --preset msvc-release
cmake --preset msvc-debug;   cmake --build --preset msvc-debug;   ctest --preset msvc-debug
cmake --install out/build/msvc-release --prefix out/release-dist/fase2-check
python packaging/make_sbom.py out/release-dist/fase2-check 1.3.0-custom.dev 383af61 out/release-dist/fase2.spdx.json --qt-prefix C:/Qt/6.12.1/msvc2022_64 --vcpkg-installed vcpkg_installed/x64-windows-static-md
```

La orden de `cargo about generate` (con `-m`, `-c`, la plantilla y `-o`) la fijas tú tras leer su `--help`. Escríbela igual en `rust.yml` y en el informe.

### WSL

Desde el worktree, con `bash -l`:
1. Instala cargo-about con `bash .github/scripts/install-cargo-about.sh "$HOME/.local/bin"`. Es la descarga aprobada.
2. Regenera los avisos y compáralos con `cmp` con los de Windows.
3. Con `CARGO_TARGET_DIR=out/cargo/linux`, ejecuta `cargo test`.
4. Ejecuta configure, build y ctest de `linux-release`, `linux-clang-release` y `linux-asan`.

Ten en cuenta que hay un fuzzing en marcha que ocupa 4 de los 12 núcleos. No lo toques: está en `~/ost-fuzz`.

### Comprobaciones del binario (Python, desde Windows)

- **`drone.exe` sin Rust:** ni `out/build/msvc-release/drone.exe` ni el instalado contienen las cadenas `ost-capture` ni `ostinato::capture`. Su regla de enlace en `build.ninja` no nombra `ost_ffi`.
- **`ostinato.exe`:** di si contiene `ost-capture` (lo esperado es que no, hasta OST-106).
- **Los avisos instalados:** `out/release-dist/fase2-check/THIRD-PARTY-NOTICES.txt` existe y es idéntico a `rust/THIRD-PARTY-NOTICES.txt`.
- **El SBOM:** el JSON tiene un paquete por crate del grafo, cada uno con `STATIC_LINK`. El informe da la lista (nombre, versión y licencia) y la compara con `cargo tree --manifest-path rust/crates/ost-ffi/Cargo.toml --locked -e normal --target x86_64-pc-windows-msvc --prefix none --format "{p} {l}"`.
- **El YAML:** `python -c "import yaml; yaml.safe_load(open('.github/workflows/rust.yml'))"`, en WSL.

## Criterios de aceptación

- [ ] El rojo está registrado:
  - Rust: los tests del contrato no compilan antes del bridge;
  - C++: `tst_rustcapturereader` no compila sin el adaptador.
- [ ] `cargo fmt`, `clippy` (0 avisos), `test` (con los 8 nuevos de `ost-ffi`) y `deny` están en ok, en Windows y en WSL.
- [ ] `ctest` da 38 de 38 en `msvc-release`, `msvc-debug` (sin `LNK2038` ni `LNK4098`), `linux-release`, `linux-clang-release` y `linux-asan`. `tst_rustcapturereader` tiene 44 filas de corpus en PASS.
- [ ] Los avisos son idénticos generados en Windows y en WSL, están versionados con LF e instalados junto a `COPYING`.
- [ ] El SBOM contiene las crates enlazadas, sin proc-macros ni crates propias, y `make_sbom.py` falla en los casos descritos.
- [ ] `drone.exe` sin Rust.
- [ ] `rust.yml` y el script de cargo-about tienen el SHA-256 fijado, sin secretos, y el YAML carga.
- [ ] `git diff --check` limpio; nada fuera del alcance; sin datos personales ni rutas de usuario. `Cargo.lock` solo con la arista nueva.

## Riesgos y rollback

- **CXX no admite un nombre o tipo del contrato** (por ejemplo, un `#[repr(u32)]` con un valor hueco, o un `i16`): BLOCKED con el error. No se recorta el contrato sin Opus.
- **LNK2038 o LNK4098 en Debug, o un símbolo duplicado** al enlazar `ostprotogui` en varios tests: BLOCKED con la salida del enlazador.
- **cargo-about da un resultado distinto en Windows y en Linux** (los textos de licencia con CRLF, el orden): se normaliza en la plantilla o en `.gitattributes`. Si no se puede, BLOCKED.
- **`cargo metadata --offline` falla porque falta el registro en caché:** el informe lo dice, y la orden se ejecuta una vez sin `--offline`.
- **Rollback:** revertir el commit. `out/release-dist/fase2-check` y `~/.local/bin/cargo-about` (en WSL) se pueden borrar sin afectar al repo. Nunca borres `out/ostinato-windows`.

## Rust y FFI

- **Crates y versiones:** no hay crates externas nuevas. `ost-ffi` pasa a depender de `ost-capture` (ruta). `cxx` y `cxxbridge` siguen en 1.0.206.
- **Licencias:** las de las crates ya aprobadas (MIT, Apache-2.0, Zlib, MIT OR Zlib OR Apache-2.0, 0BSD OR MIT OR Apache-2.0). Los avisos las incluyen, y `deny.toml` no cambia.
- **Superficie del bridge:** la del contrato de arriba: 4 funciones y 1 tipo opaco. Ninguna llamada va de C++ a Rust por paquete, solo por lote, y no hay callbacks.
- **`unsafe`:** solo el que genera `#[cxx::bridge]`, bajo el `#[allow(unsafe_code)]` que ya existe. `ost-capture` sigue con `forbid(unsafe_code)`.
- **Pánicos:** `catch_unwind` en cada función que puede fallar. `panic = "unwind"` ya está en los perfiles.
- **Límites:** los de `ost-capture`, más los recortes de lote y los valores por defecto de `OpenOptions` en C++ (262 144 bytes y 4 GiB).
- **Builds:** CMake Debug y Release en Windows, y las tres configuraciones de Linux.

## Desviaciones del plan (las aprueba el usuario con este brief)

1. **Contrato:**
   - `ErrorCode::NoError` en vez de `None`, por la macro de X11;
   - `OutOfMemory = 14`, nuevo de OST-103;
   - `CaptureInfo.has_header`;
   - `open` en Rust devuelve un lector `Failed` cuando el archivo no se abre, porque `ost_capture::open` falla con `Io`.
2. **`tst_rustffi`:** pierde los tests de humo, conserva la versión y gana `rawBridgeReadsAPcap`.
3. **`docs/next/sbom/ostinato.spdx.json`** se regenera en OST-106, cuando `ostinato.exe` enlace Rust de verdad. Aquí se cambia `make_sbom.py` y se prueba sobre una instalación, sin versionar su salida.
4. **cargo-about en la CI** usa el binario oficial con el SHA-256 fijado (como cargo-deny), no `cargo install`.
5. **La rama `catch` del adaptador** ante un pánico solo se cubre por revisión; el envenenamiento se prueba en Rust.

## Aprobaciones

- Revisión de Opus: aprobada.
- Aprobación del usuario: aprobada el 2026-12-10 ("Sí, apruebo"). Cubre:
  - el riesgo alto;
  - la descarga de cargo-about 0.9.3 en WSL y en la CI;
  - los avisos de terceros instalados;
  - el cambio de `make_sbom.py`;
  - las desviaciones 1 a 5.
