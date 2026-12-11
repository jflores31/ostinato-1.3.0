# Brief de implementación — OST-107: informe de compatibilidad, rendimiento y documentos de la Fase 2

- **Plan:** `docs/superpowers/plans/2026-12-10-ostinato-next-fase2-rust-capture.md`, tarea OST-107 (backlog CAP-014; Anexo C CAP-005, CAP-010 y CAP-011).
- **Riesgo (§34.7):** bajo. Ningún cambio en el código de la aplicación: una herramienta de pruebas, un ejemplo de cargo, la opción `--large` del generador del corpus y documentos.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase2`, rama `worktree-next-fase2`, base `abb1323`.

## Objetivo

Cerrar la Fase 2 con datos:
- una herramienta que compara los dos importadores archivo a archivo y mide su tiempo y su memoria;
- la memoria del lector Rust con un PCAP de más de 4 GiB;
- los tres documentos que el índice de `docs/next/` deja para esta fase: `FFI_CONTRACT`, `CAPTURE_FORMAT_SUPPORT` e `IMPORT_COMPATIBILITY_REPORT`;
- los documentos existentes al día con lo que hicieron OST-101 a OST-106.

El informe termina con una recomendación para la Fase 2b: si el importador Rust puede pasar a ser el preferido.

## Comportamiento actual (evidencia del scout y de Opus)

**`docs/next/`.**
- `README.md:7-20`: tabla `Document | What it holds | Plan 16.2 row`. En `:22` quedan como "planned for later phases" FFI_CONTRACT, CAPTURE_FORMAT_SUPPORT, IMPORT_COMPATIBILITY_REPORT y PERFORMANCE_BASELINE.
- `FINDINGS-1.3.0.md:11`: tabla `ID | Finding | Status | Evidence now | Where fixed | What is left, phase`.
  - F-01 (`:13`) está `partial`.
  - F-02 (`:14`, gzip con proceso externo y temporal) y F-06 (`:18`, `frame_len = inclLen + 4`) están `open`.
  - Recuento en `:50`.
- `SECURITY_MODEL.md:24-25`: tabla `Surface | Where | What is there now | Phase`. Fila "PCAP import" en `:32`, "External processes" en `:33`. No hay fila del lector Rust.
- `ARCHITECTURE.md`:
  - la fila PCAP de "File formats" (`:73-80`) dice "others through TShark";
  - "Tasks already applied" (`:99-101`) llega a OST-011;
  - "Target architecture" (`:103-105`) dice que el núcleo Rust "None of that exists yet".
- `FUZZING_REPORT.md`: "Long run" pendiente (`:3`, `:69-71`). **Lo completa Opus** al cerrar OST-104, no esta tarea.
- `DEPENDENCIES.md:99-107`: el comando de `make_sbom.py`. `sbom/ostinato.spdx.json` es una referencia del commit base `61c49b8` (`1.3.0-custom.dev`), sin los crates Rust.

**Raíz.**
- `README.md`:
  - "Use" (`:27-42`) y "What's different" (`:44-52`) no mencionan la importación PCAP ni Rust;
  - `:50` dice "18 Qt Test executables" (hoy son 40);
  - la tabla de herramientas (`:56-62`) no tiene Rust y dice "Python 3.x, only to package a release" (`make_sbom.py` necesita Python ≥ 3.11 y `cargo` desde OST-105).
- `CLAUDE.md`: ni la tabla Toolchain (`:59-65`) ni "Project structure" (`:73-94`) mencionan `rust/`, `cargo` ni `CARGO_TARGET_DIR`.
- `.claude/skills/ostinato-build-windows/SKILL.md`: no menciona Rust (secciones `:10` Environment, `:20` Build and test loop, `:75` Pitfalls).

**Corpus.**
- `tests/corpus/README.md` no explica `rust/` ni `expected-differences.txt`, que añadió OST-106.
- `tools/capture-corpus/make_corpus.py` (656 líneas):
  - CLI en `:645-652`, con `--out` o `--check` obligatorio;
  - escritor PCAP `pcap_bytes()` en `:117`, que construye todo el archivo en memoria.

**Tests y Rust.**
- `tests/CMakeLists.txt:4-12`: `ost_add_test`. No hay ningún `add_executable` que no sea un test.
- `tests/tst_capturecorpus.cpp:45-56` define `findTool()` (variable de entorno, luego `PATH`), usado en `:159-162`.
- `rust/crates/ost-capture`:
  - sin `examples/`;
  - API: `CaptureReader::open(&Path, OpenOptions)` en `src/reader.rs:85` y `next_batch(u32, u32) -> Batch` en `:149`;
  - `Batch` y `BatchEnd` en `src/model.rs:114-132`;
  - el límite de descompresión solo se aplica a gzip (`src/source.rs:151-170`).

**Entorno.**
- WSL tiene `/usr/bin/time` y 949 GB libres en ext4.
- D: tiene 247 GB libres.
- El PC tiene 40 GB de RAM.
- El fuzzing largo de OST-104 corre en WSL hasta las 22:10 UTC (procesos `cargo +nightly-2026-12-09 fuzz run`).

## Comportamiento deseado

### 1. `tools/capture-corpus/make_corpus.py --large PATH --bytes N`

- Escribe un PCAP clásico: little endian, microsegundos, snaplen 65535, Ethernet.
- Paquetes de 1514 bytes, con un contenido determinista (por ejemplo, el índice del paquete repetido) y tiempos separados 1 ms desde 0.
- Para en el primer paquete con el que el archivo llega a ≥ N bytes, e imprime `packets=<n> bytes=<tamaño>`.
- **Escritura en streaming** (por bloques): nunca construye el archivo entero en memoria.
- Va en el mismo grupo excluyente que `--out` y `--check`; `--bytes` es obligatorio con `--large`.
- No cambia nada de lo que escriben `--out` y `--check`: `--check tests/corpus` sigue limpio.

### 2. `rust/crates/ost-capture/examples/scan.rs`

```
cargo run --release --example scan -- <archivo>
```

- Lee con `CaptureReader::open(path, OpenOptions::default())` en lotes de 1024 paquetes y 4 MiB.
- Imprime una línea `packets=<n> bytes=<suma de captured_len> end=eof|<ErrorCode>`.
- Código de salida: 0 con `Eof`, 1 con `Failed`, 2 si no puede abrir o le faltan argumentos.
- Sin `unwrap`, `expect` ni indexación: los lints del workspace se aplican también a los ejemplos.
- Sin dependencias nuevas.

### 3. `tests/captureimporttool.cpp` (ejecutable, no test de CTest)

Lo define `tests/CMakeLists.txt` con `add_executable` y `target_link_libraries`, como `ost_add_test` pero sin `add_test`:
- `SOURCES linkstubs.cpp`;
- `LIBS ostprotogui ostproto ostversion Qt6::Widgets`;
- los `INCLUDES` de `tst_captureimport`;
- en Windows, `psapi` si `GetProcessMemoryInfo` lo pide.

No se instala. Usa `QCoreApplication` y `OstProtocolManager = new ProtocolManager()`, como los tests.

**Modos:**
- `captureimporttool compare <archivo>...`: una línea por archivo:
  ```
  <nombre> legacy=ok|fail(<categoría>) rust=ok|fail(<categoría>) streams=<legacy>/<rust> differing=<n>
  ```
  - La categoría es la de `errorKind()` (`tests/corpusdump.h`).
  - `differing` sale de `compareStreamLists()` (solo si los dos dan `ok`; si no, `-`).
  - Las rutas de `tshark` y `gzip` se buscan como en `tst_capturecorpus`: `findTool()` pasa de `tst_capturecorpus.cpp` a `tests/corpusdump.h` (inline) y lo usan los dos.
- `captureimporttool bench --importer legacy|rust <archivo>`: una línea:
  ```
  importer=<x> ok=<0|1> streams=<n> elapsed_ms=<n> peak_rss_kib=<n>
  ```
  - `elapsed_ms` mide solo `PcapFileFormat::open()` con `QElapsedTimer`.
  - `peak_rss_kib` es la memoria máxima del proceso: `PeakWorkingSetSize` de `GetProcessMemoryInfo` en Windows y `ru_maxrss` de `getrusage(RUSAGE_SELF)` en Linux.

**Opciones de cada importador** (las de los tests):
- legacy: `{ViaPdml:false, DoDiff:false, RustPreview:false}`;
- rust: `{ViaPdml:false, DoDiff:false, RustPreview:true}`.

### 4. Mediciones

**Compatibilidad.** `captureimporttool compare tests/corpus/*.pcap tests/corpus/*.pcapng tests/corpus/*.gz`, en Windows (`msvc-release`) y en WSL (`linux-release`), con la salida completa en el informe:
- en Windows, las 9 capturas de `expected-differences.txt` difieren (o falla uno de los dos) y las 35 restantes dan `differing=0`;
- en WSL, lo que salga, explicado por las herramientas que haya allí.

**Rendimiento en Windows.**
- Primero hay que comprobar que **no corre el fuzzing de OST-104** (`pgrep -fa "fuzz run"` en WSL sin resultados). Si sigue, se hacen antes los documentos y se mide al final.
- Se generan `out/corpus-large/10m.pcap` (10 000 000 bytes), `100m.pcap` (100 000 000) y `1g.pcap` (1 000 000 000) con `--large`.
- Por tamaño e importador: una ejecución de calentamiento que se descarta, y tres que cuentan.
- El informe da los datos brutos y la mediana de `elapsed_ms` y `peak_rss_kib`.
- **Aceptación (plan maestro):** la mediana de Rust ≤ la de legacy con `1g.pcap`. Si no se cumple, el veredicto es BLOCKED, con los datos, sin optimizar nada en esta tarea y sin cambiar el comportamiento por defecto.

**Memoria del lector (CAP-005), en WSL.**
- Se genera `~/ost-large/4g.pcap` con `--bytes 4400000000`, en ext4, no en `/mnt/d`.
- `cargo build --release --example scan --manifest-path rust/Cargo.toml --locked`, con `CARGO_TARGET_DIR=out/cargo/linux`.
- Después, `/usr/bin/time -v out/cargo/linux/release/examples/scan ~/ost-large/4g.pcap`: el binario directamente, no a través de `cargo run`, para no medir cargo.
- **Aceptación:** "Maximum resident set size" ≤ 65536 KiB y `end=eof`, con el número de paquetes que imprimió `make_corpus.py`.
- `~/ost-large` se borra al terminar. `out/corpus-large/` se queda para la revisión (está en `out/`, que git ignora).

### 5. Documentos nuevos (en inglés, como el resto de `docs/next/`)

Cada afirmación lleva su evidencia `path:línea` y la marca **[observed]** o **[documented]**, como los documentos existentes.

**`docs/next/FFI_CONTRACT.md`** — el contrato v1 del bridge, según `rust/crates/ost-ffi/src/lib.rs` y `common/capture/`:
- versión (`CAPTURE_FFI_VERSION`, comprobación en `RustCaptureReader::open`);
- cada tipo compartido y sus campos;
- propiedad: `rust::Box` en el pimpl, y los datos del lote copiados a `QByteArray`;
- hilos: se crea y se usa en el hilo de trabajo de `StreamFileFormat::run()`;
- errores:
  - `Err` solo por pánico capturado, que da `Internal` y deja el lector envenenado;
  - los errores de datos van como valores;
  - `catch (std::exception)` en C++ da `Internal`;
- límites: ajuste de `max_packets` y `max_bytes`, `max_packet_bytes`, `max_decompressed_bytes`, `MAX_BLOCK_BYTES`;
- rutas: UTF-8 con `QString::toUtf8()`; lo que pasa con una ruta que no se puede codificar, **verificado leyendo el código**, no supuesto;
- versiones: cxx 1.0.206, Corrosion 0.6.1, Rust 1.100.1;
- cómo cambiar el contrato: subir la versión, y los `static_assert` de `capturetypes.h`.

**`docs/next/CAPTURE_FORMAT_SUPPORT.md`** — lo que lee `ost-capture` y lo que importa la ruta Preview:
- PCAP 2.4 (LE/BE, µs/ns);
- PCAPNG:
  - versión de SHB;
  - bloques SHB, IDB, EPB y SPB, y los que se saltan;
  - varias secciones;
  - `if_tsresol` decimal y binario, `if_tsoffset`, `if_fcslen`;
- gzip con varios miembros;
- link types: solo Ethernet crea streams; en PCAP, el valor crudo con los bits de FCS; en PCAPNG, por interfaz;
- límites;
- cada `ErrorCode` con su mensaje y el texto que ve el usuario (`common/capture/captureimport.cpp`).

Para la lista de capturas, enlaza la sección "Captures" de `tests/corpus/README.md`; no la copia.

**`docs/next/IMPORT_COMPATIBILITY_REPORT.md`:**
- **Método:** las referencias de `tests/corpus/legacy` y `rust`, `referencesAgree` y la salida de `captureimporttool compare`.
- **Resultados:** una tabla con las 44 capturas (archivo | importador actual | Rust | categoría E1–E6 o "same").
- **Rendimiento:** los datos brutos y las medianas de 10m, 100m y 1g, en tiempo y en memoria, con el equipo (CPU y RAM), la build y el disco.
- **Memoria del lector con 4,4 GB.**
- **Fuzzing:** enlace a `FUZZING_REPORT.md`, sin copiar sus números.
- **Recomendación para la Fase 2b**, con sus condiciones (por ejemplo: la ruta PDML sigue con `readPacket`, o los textos de error que cambian).

### 6. Documentos que se actualizan

- **`docs/next/README.md`:** filas de los tres documentos nuevos. La línea `:22` deja solo PERFORMANCE_BASELINE. La línea de estado `:3` añade "updated in OST-107 (Phase 2)".
- **`docs/next/FINDINGS-1.3.0.md`:**
  - F-01: lo que queda pasa a "PCAPNG is read natively by the Rust Preview (OST-106); the default path still uses TShark: Phase 2b";
  - F-02 pasa a `partial`: la ruta Preview descomprime en streaming y con límite, sin proceso externo (`rust/crates/ost-capture/src/source.rs`), y la ruta por defecto no cambia;
  - F-06 pasa a `partial`: `importedFrameLen()` está en un solo sitio (`common/capture/capturetiming.h`), con el test `frameLenAddsFcs`, y la política sigue fija;
  - el recuento de `:50` se ajusta.
- **`docs/next/SECURITY_MODEL.md`:**
  - una fila nueva "Capture reader (Rust, Preview)": `rust/crates/ost-capture`, `ost-ffi` y `common/capture`; sin `unsafe` en `ost-capture`; límites; fuzzing (enlace); solo con la opción marcada;
  - en "External processes", que la ruta Preview no los usa.
- **`docs/next/ARCHITECTURE.md`:**
  - en "Build targets", `ostcapture_ffi` dentro de `ostprotogui` (`ostinato.exe`) y no en `drone`;
  - en "File formats", la ruta Preview en la fila PCAP;
  - en "Build and CI", `rust.yml` y `fuzz.yml`;
  - en "Tasks already applied", OST-101 a OST-106 con sus commits;
  - "Target architecture" se reescribe: el núcleo de captura Rust existe, en modo Preview; el motor C++ y los scripts aislados siguen siendo objetivo.
- **`docs/next/DEPENDENCIES.md:107`:** la referencia SBOM cita ahora el commit de OST-106 (ver la sección 7).
- **`README.md`:**
  - en "Use", un punto sobre "Read with the Rust importer (Preview)": qué lee, que no necesita tshark ni gzip, que la comparación avisa de las diferencias y que el importador actual sigue por defecto;
  - en "What's different", un punto;
  - en "Building from source": Rust 1.100.1 (rustup lee `rust-toolchain.toml`) y Python ≥ 3.11 con `cargo` para el SBOM;
  - el número de tests en `:50`.
- **`CLAUDE.md`:**
  - una fila Rust en la tabla Toolchain;
  - `rust/`, `cmake/OstRust.cmake`, `common/capture/`, `tools/capture-corpus/` y `tests/corpus/` en "Project structure";
  - en "Build, test, package", las órdenes cargo (fmt, clippy, test, deny) con la regla de `CARGO_TARGET_DIR` (`out/cargo/windows` y `out/cargo/linux`, nunca el mismo para los dos);
  - una nota de arquitectura breve: la importación Preview y el contrato del bridge, con enlace a `FFI_CONTRACT.md`.
- **`.claude/skills/ostinato-build-windows/SKILL.md`:**
  - en Environment, la toolchain Rust;
  - en el bucle de build, las órdenes cargo;
  - en Pitfalls, `CARGO_TARGET_DIR` por plataforma.
- **`tests/corpus/README.md`:**
  - las referencias `rust/`;
  - `expected-differences.txt` (formato, E1–E6, qué hace `referencesAgree`);
  - que `OST_CORPUS_WRITE_REFERENCES=1` escribe las dos;
  - la opción `--large`.

### 7. SBOM de referencia (desviación 5 de OST-106)

- `cmake --install out/build/msvc-release --prefix out/release-dist/ost107-sbom` (carpeta nueva).
- Después:
  ```
  python packaging/make_sbom.py out/release-dist/ost107-sbom 1.3.0-custom.dev <hash completo de 9c6ab43> docs/next/sbom/ostinato.spdx.json --qt-prefix C:/Qt/6.12.1/msvc2022_64 --vcpkg-installed vcpkg_installed/x64-windows-static-md --created <fecha del commit 9c6ab43 en UTC>
  ```
  `9c6ab43` es el primer commit cuyo `ostinato.exe` enlaza Rust. OST-107 no cambia nada de lo que se instala, así que la distribución es la de ese commit.
- El JSON debe contener `cxx` 1.0.206, `flate2` 1.1.11, `miniz_oxide`, `adler2`, `simd-adler32`, `crc32fast`, `cfg-if`, `foldhash` y `link-cplusplus`.
- Repetir el comando con los mismos argumentos da los mismos bytes.

## Alcance permitido

- **Nuevos:**
  - `tests/captureimporttool.cpp` y `rust/crates/ost-capture/examples/scan.rs`;
  - `docs/next/FFI_CONTRACT.md`, `docs/next/CAPTURE_FORMAT_SUPPORT.md` y `docs/next/IMPORT_COMPATIBILITY_REPORT.md`.
- **Modificados:**
  - `tools/capture-corpus/make_corpus.py`;
  - `tests/CMakeLists.txt`, `tests/corpusdump.h` y `tests/tst_capturecorpus.cpp` (solo para mover `findTool`);
  - `tests/corpus/README.md`;
  - en `docs/next/`: `README.md`, `FINDINGS-1.3.0.md`, `SECURITY_MODEL.md`, `ARCHITECTURE.md`, `DEPENDENCIES.md` y `sbom/ostinato.spdx.json`;
  - `README.md`, `CLAUDE.md` y `.claude/skills/ostinato-build-windows/SKILL.md`;
  - este brief: solo la línea de estado.

## Fuera de alcance

- El código de la aplicación (`common/`, `client/`, `server/`, `rust/crates/*/src`) y los workflows de CI.
- `docs/next/FUZZING_REPORT.md`: la sección "Long run" la completa Opus al cerrar OST-104.
- Optimizar cualquiera de los dos importadores, aunque el benchmark lo pida (eso sería un BLOCKED con datos).
- PERFORMANCE_BASELINE, que es de otra fase.
- Capturas reales del usuario: solo con su permiso, y sin versionarlas.
- `out/ostinato-windows` y nada fuera del worktree, salvo `~/ost-large` en WSL.

## Interfaces y compatibilidad

- **Sin cambios en la aplicación:** la distribución instalada es idéntica.
- **`captureimporttool`** solo existe en el árbol de build.
- **`make_corpus.py`:** `--out` y `--check` no cambian (el workflow de Linux usa `--check`).
- **`findTool()`** se mueve sin cambiar su comportamiento: `tst_capturecorpus` da los mismos resultados.

## Dependencias y licencia

- Nada nuevo, sin descargas.
- `psapi` es una biblioteca del sistema de Windows.

## Tests

Esta tarea no añade tests de CTest. Sus comprobaciones son estas:
- **`make_corpus.py --large`:**
  - genera `out/corpus-large/1m.pcap` (`--bytes 1048576`);
  - `scan` da `end=eof` con el número de paquetes que imprimió el generador;
  - `captureimporttool compare` da `legacy=ok rust=ok differing=0`;
  - `make_corpus.py --check tests/corpus` sigue limpio.
- **`scan`:** con `tests/corpus/pcap-trunc-packet-data.pcap` sale con código 1 y `end=TruncatedPacketData`; con un archivo que no existe, con código 2.
- **`captureimporttool compare`** sobre el corpus en Windows: el resultado de la sección 4.
- **ctest:** 40 de 40 en `msvc-release` y `linux-release` (el ejecutable nuevo compila en las dos).
- **cargo**, con `CARGO_TARGET_DIR` por plataforma: `cargo fmt --check`, `cargo clippy --workspace --all-targets --locked -- -D warnings` y `cargo test --workspace --locked`, limpios en Windows y en WSL.

## Comandos

- **Windows:** los de `CLAUDE.md` (`Launch-VsDevShell.ps1` y `PATH` con Qt y `.cargo\bin`), `cmake --build --preset msvc-release` y `ctest --preset msvc-release`. Después, `out\build\msvc-release\captureimporttool.exe` y `python tools/capture-corpus/make_corpus.py`.
- **WSL:** scripts en el scratchpad. `linux-release` con `-j 6` como mucho mientras dure el fuzzing, y `CARGO_TARGET_DIR=out/cargo/linux`.
- **Sin tocar:** `~/ost-fuzz` en WSL (el fuzzing en curso).

## Criterios de aceptación

- [ ] **`make_corpus.py --large`:** escribe en streaming y concuerda con `scan` y `compare`; `--check tests/corpus` sigue limpio.
- [ ] **`captureimporttool compare`:** en Windows, las 9 capturas de `expected-differences.txt` difieren y las 35 restantes coinciden.
- [ ] **Rendimiento:** datos brutos y medianas de 10m, 100m y 1g; Rust ≤ legacy en tiempo con 1g, o BLOCKED con los datos.
- [ ] **Memoria del lector:** `scan` con 4,4 GB da `end=eof` y "Maximum resident set size" ≤ 65536 KiB.
- [ ] **Documentos nuevos:** los tres están escritos, con evidencia `path:línea` y sin afirmaciones sin comprobar.
- [ ] **Documentos actualizados:** F-02 y F-06 en `partial` con su evidencia; el resto de los documentos de la sección 6, también.
- [ ] **SBOM:** `docs/next/sbom/ostinato.spdx.json` está regenerado, cita `9c6ab43` y contiene los crates Rust.
- [ ] **Build y cargo:** ctest 40 de 40 en `msvc-release` y `linux-release`; cargo fmt, clippy y test limpios.
- [ ] **Alcance y entrega:**
  - [ ] ningún archivo fuera del alcance;
  - [ ] `git diff --check` limpio;
  - [ ] ningún dato personal ni ruta personal en los documentos, salvo la línea Worktree de este brief;
  - [ ] el informe trae los comandos exactos y sus resultados reales.

## Riesgos y rollback

**Riesgos:**
- **Ruido en el benchmark** por el fuzzing o por la caché de disco: se mide sin fuzzing, con una ejecución de calentamiento y la mediana de tres.
- **La memoria de las dos importaciones con 1 GB:** un stream por paquete, del orden de 1-3 GB por proceso. Hay 16 GB libres.
- **Documentos que afirman más de lo que el código hace:** toda afirmación lleva `path:línea`, y Opus revisa por muestreo.
- **Disco:** unos 1,1 GB en `out/corpus-large/` y 4,4 GB temporales en WSL.

**Rollback:** `git revert` del commit. Los archivos grandes están en `out/` o se borran.

## Rust y FFI

- Solo se añade el ejemplo `scan.rs`: sin cambios en las crates, el `Cargo.lock`, el bridge ni `unsafe`.
- `cargo clippy --all-targets` incluye el ejemplo.

## Desviaciones del plan (las aprueba el usuario con este brief)

1. **`compare` escribe la categoría de `errorKind()`** para los dos importadores, y no el texto en uno y el código en otro: así las líneas son uniformes y caben en una tabla.
2. **`findTool()` pasa a `tests/corpusdump.h`,** compartido por `tst_capturecorpus` y `captureimporttool`.
3. **El PCAP de la medida de memoria es de 4,4 GB** (más de 4 GiB, para cruzar los desplazamientos de 32 bits) y va en el ext4 de WSL, no en `out/corpus-large/`. Se mide el binario de `scan` directamente, no `cargo run`.
4. **El benchmark espera a que termine el fuzzing de OST-104** y descarta una ejecución de calentamiento.
5. **Se suman a esta tarea** el SBOM de referencia (desviación 5 de OST-106), `tests/corpus/README.md` (pendiente de OST-106) y, en el `README.md`, el número de tests y Python ≥ 3.11 con `cargo`.
6. **`FFI_CONTRACT` cita cxx 1.0.206,** la versión fijada en OST-101 (el plan decía 1.0.205).

## Aprobaciones

- **Revisión de Opus:** aprobada, tras una ronda de correcciones. Se hizo así:
  - comprobó por muestreo las referencias `path:línea` y los mensajes de error de los documentos;
  - repitió una medida de 1g (legacy 4493 ms, Rust 1789 ms) y la de `scan` con 4,4 GB en WSL (`end=eof`, 4044 KiB);
  - comprobó que el SBOM se reproduce (mismo SHA-256 que el versionado).

  Correcciones de la ronda:
  - las líneas de `common/pcapfileformat.cpp` en las filas F-01, F-02 y "External processes", que OST-106 había desplazado;
  - "no-op" en la skill, que no era cierto.

  Opus actualizó la condición 4 de la recomendación al cerrar el fuzzing largo (`95ad628`).

  Desviación de la implementación aceptada: los `static_assert` de los enums están en `rustcapturereader.cpp` (`OST_SAME_VALUE`), no en `capturetypes.h`, y `FFI_CONTRACT` lo dice.
- **Aprobación del usuario:** aprobada ("Sí, apruebo"), con sus desviaciones 1 a 6 y el uso de disco y CPU de la sección 4.
