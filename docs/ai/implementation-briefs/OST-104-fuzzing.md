# Brief de implementación — OST-104: fuzzing de `ost-capture` con cargo-fuzz (24 h de CPU)

- **Plan:** `docs/superpowers/plans/2026-12-10-ostinato-next-fase2-rust-capture.md`, tarea OST-104 (backlog CAP-013).
- **Riesgo (§34.7):** medio. No cambia código de producción, pero añade herramientas de desarrollo, una dependencia con licencia NCSA (solo para el fuzzing) y un workflow programado.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase2`, rama `worktree-next-fase2`, base `72cd3c9`.

## Objetivo

Dos targets de cargo-fuzz que leen entradas arbitrarias con `CaptureReader`. Ante cualquier invariante roto, entran en pánico, y ese pánico es un hallazgo.

Con esos targets:
- se hace una ejecución de 24 h de CPU en WSL;
- se escribe `docs/next/FUZZING_REPORT.md`;
- se añade un workflow diario que repite 10 minutos por target.

El criterio de aceptación es que no quede ningún pánico sin corregir.

## Comportamiento actual (evidencia)

- **La API que se fuzzea**, de `ost-capture` (`7a3a83b`): `CaptureReader::from_bytes(Vec<u8>, OpenOptions)`, `next_batch`, `counts` y `error`.
- **Límites:** `MAX_BATCH_PACKETS`, `MAX_BATCH_BYTES`, `MAX_BLOCK_BYTES`, `MAX_INTERFACES` y `MAX_INTERFACE_NAME_BYTES`, en `rust/crates/ost-capture/src/model.rs`.
- **Recortes de un lote:** `max_packets` se recorta a `1..=MAX_BATCH_PACKETS`, y `max_bytes` a `[max_packet_bytes, MAX_BATCH_BYTES]` (`reader.rs`, `next_batch`).
- **Un lote `More` siempre trae al menos un paquete:** `fill` solo devuelve `More` con `packets.len() >= max_packets`, o con un paquete pendiente y el lote no vacío.
- **El workspace excluye `fuzz`:** `rust/Cargo.toml:5` (`exclude = ["fuzz"]`). Por eso el crate de fuzzing tiene su propio `[workspace]` y su propio `Cargo.lock`, y ni los lints ni `cargo deny` del workspace se le aplican.
- **El toolchain del repo es 1.100.1** (`rust-toolchain.toml`). El fuzzing necesita nightly, por `-Zsanitizer=address`, y se elige con `cargo +nightly-2026-12-09`.
- **WSL ya tiene todo lo necesario,** comprobado el 2026-12-10:
  - `nightly-2026-12-09` (`rustc 1.102.0-nightly (3839a756d 2026-12-08)`) y `cargo-fuzz 0.13.2`, ya instalados: no hay que instalar nada;
  - `clang` 18.1.3 y `g++` 13.3.0;
  - 12 CPU, 19 GiB de RAM y 950 GB libres.
- **Lo que se descargará** (crates.io): `libfuzzer-sys` 0.4.13, con licencia `(MIT OR Apache-2.0) AND NCSA` porque incluye las fuentes de libFuzzer de LLVM. Depende de `arbitrary ^1` (1.5.0, MIT OR Apache-2.0) y de `cc` para compilar.
- **El `unsafe` de `simd-adler32` no se alcanza al leer gzip:**
  - el gzip de `flate2` usa deflate en crudo: `DeflateDecoder` → `Decompress::new(false)` (`flate2-1.1.11/src/gz/bufread.rs:249`, `src/deflate/bufread.rs:181`);
  - en ese formato, miniz_oxide no calcula adler32 (`miniz_oxide-0.9.1/src/inflate/stream.rs:201-204`, `TINFL_FLAG_IGNORE_ADLER32`).
- **Acciones de la CI ya fijadas por SHA, que se reutilizan:**
  - `actions/checkout@3d3c42e5aac5ba805825da76410c181273ba90b1` (v7.0.1);
  - `actions/cache/restore` y `actions/cache/save@55cc8345863c7cc4c66a329aec7e433d2d1c52a9` (v6.1.0);
  - `actions/upload-artifact@cf430e030ddbb5b0abf93d22962f4752f3646cd9` (v7.0.2), en `linux.yml:111`.

## Alcance permitido

**Crear:**
- `rust/fuzz/Cargo.toml` y `rust/fuzz/Cargo.lock`;
- `rust/fuzz/src/lib.rs`, con el comprobador común;
- `rust/fuzz/fuzz_targets/read_capture.rs` y `read_gzip.rs`;
- `.github/workflows/fuzz.yml`;
- `docs/next/FUZZING_REPORT.md`.

**Modificar:**
- `.gitignore`: `/rust/fuzz/target/`, `/rust/fuzz/corpus/`, `/rust/fuzz/artifacts/` y `/rust/fuzz/coverage/`;
- `docs/next/DEPENDENCIES.md`: filas de build tools;
- `docs/next/README.md`: una fila del índice para `FUZZING_REPORT.md`.

**Solo si hay un hallazgo**, en el ciclo de corrección:
- `rust/crates/ost-capture/src/*`;
- `rust/crates/ost-capture/tests/fuzz_regressions.rs`;
- `rust/crates/ost-capture/tests/fuzz-regressions/<id>.bin`.

## Fuera de alcance

- La API y el comportamiento de `ost-capture`, salvo para corregir un hallazgo.
- El corpus de `tests/corpus/` y su generador.
- `ost-ffi`, CMake y C++.
- Un diccionario de libFuzzer y la cobertura con `cargo fuzz coverage`.
- **La ejecución larga.** Es de Opus; ver "Ejecución larga" más abajo.
- **Más instalaciones:** ninguna, y nada de `sudo`. La única red es la de cargo, para el grafo de `libfuzzer-sys`.

## Diseño

### `rust/fuzz/Cargo.toml`

- `[package]`:
  - `name = "ost-capture-fuzz"`, `version = "0.0.0"`, `edition = "2024"`, `publish = false` y `license = "GPL-3.0-or-later"`;
  - `[package.metadata] cargo-fuzz = true`.
- `[dependencies]`:
  - `libfuzzer-sys = "=0.4.13"`;
  - `ost-capture = { path = "../crates/ost-capture" }`;
  - `flate2 = { version = "=1.1.11", default-features = false, features = ["rust_backend"] }`, la misma de `ost-capture`.
- `[workspace] members = ["."]`.
- Un `[[bin]]` por target, con `path = "fuzz_targets/<t>.rs"` y `test = false`, `doc = false` y `bench = false`.
- `Cargo.lock` se versiona.
- Todos los `.rs` llevan la cabecera GPL del repo como comentario `//`.

### Comprobador común (`rust/fuzz/src/lib.rs`)

```rust
pub const OPTIONS: OpenOptions = OpenOptions { max_packet_bytes: 65_536, max_decompressed_bytes: 8 << 20 };
/// Reads `bytes` twice, with batches (1, 0) and (65_536, u32::MAX), checks the
/// invariants of every batch and that both readings give the same result.
/// Panics on any violation.
pub fn check(bytes: &[u8], options: OpenOptions);
```

Con `max_packet_bytes` en 65 536, `PacketTooLarge` y el recorte de `max_bytes` se alcanzan con entradas de 1 MiB como mucho.

**Invariantes de cada lote**, con `assert!` y un mensaje que nombre el invariante:
1. **Límites del lote:**
   - `packets.len() <= max_packets` recortado;
   - `data.len() <= max_bytes` recortado, con el recorte de `next_batch`: `max_bytes.max(max_packet_bytes).min(MAX_BATCH_BYTES)`.
2. **Los paquetes cubren `data` exactamente:**
   - el `data_offset` de cada paquete es la suma de los `captured_len` anteriores del lote;
   - la suma total es `data.len()`;
   - cada `captured_len <= max_packet_bytes`.
3. **Numeración:** `packet_index` sigue la cuenta global (0, 1, 2…, sin saltos entre lotes).
4. **Tiempo:** si hay `timestamp`, `nanos < 1_000_000_000`.
5. **Interfaces anunciadas:** el `(section_index, interface_id)` de cada paquete ya se anunció en `new_interfaces` de ese lote o de uno anterior.
6. **Interfaces nuevas:** `interface_id` crece desde 0 en cada sección. Como mucho hay `MAX_INTERFACES` en total, y cada `name.len() <= 3 * MAX_INTERFACE_NAME_BYTES`, porque `from_utf8_lossy` cambia cada byte no válido por un U+FFFD de 3 bytes.
7. **Progreso:** `BatchEnd::More` implica `!packets.is_empty()`. Esto garantiza que la lectura termina.
8. **Finales pegajosos:**
   - tras `Failed(e)`, dos llamadas más devuelven `Failed` con un error igual, y `data`, `packets` y `new_interfaces` vacíos; además `error() == Some(&e)`;
   - tras `Eof`, dos llamadas más devuelven `Eof` vacío, y `error() == None`.
9. **Cuentas:** al final, `counts().packets` es el número de paquetes entregados y `counts().interfaces` el de interfaces anunciadas.

**Invariante diferencial:** las dos lecturas dan:
- las mismas interfaces;
- los mismos `PacketMeta`, salvo `data_offset`;
- la misma concatenación de datos;
- el mismo `BatchEnd` final.

### Targets

- **`read_capture`:** `fuzz_target!(|data: &[u8]| check(data, OPTIONS));`.
- **`read_gzip`:**
  - si `data` empieza por `1f 8b`, se pasa tal cual;
  - si no, se pasa `gzip(data)`, comprimido con `flate2::write::GzEncoder` y `Compression::fast()`;
  - y en los dos casos se llama a `check(.., OPTIONS)`.

  Así se fuzzean tanto el decodificador con gzip corrupto como el lector detrás de gzip.

### Semillas

Las capturas de primer nivel de `tests/corpus/` (`*.pcap`, `*.pcapng` y `*.gz`, sin los `.expect`) se copian así:
- las que no son `.gz`, a `rust/fuzz/corpus/read_capture/`;
- todas, a `rust/fuzz/corpus/read_gzip/`.

Las dos carpetas están ignoradas por git.

### Opciones de libFuzzer

Comunes: `-max_len=1048576 -rss_limit_mb=2048 -timeout=30`.

### Ejecución larga (la hace Opus, después de la revisión del arnés)

- **Dónde:** en una copia en el ext4 de WSL, `~/ost-fuzz`, con rsync de `rust/` y `tests/corpus/`. El worktree está en `/mnt/d` y su I/O es lento para el corpus.
- **Cómo:** los dos targets a la vez, cada uno con `-fork=2 -max_total_time=21600`. Son 2 × 2 procesos × 6 h = 24 h de CPU, en 4 de los 12 núcleos.
- **Un fallo para la ejecución** (`-ignore_crashes` queda en 0). Entonces:
  - `cargo fuzz tmin`;
  - la entrada mínima va a `rust/crates/ost-capture/tests/fuzz-regressions/<id>.bin`;
  - un test de `tests/fuzz_regressions.rs` comprueba que esa entrada da un error y no un pánico;
  - la corrección vuelve al implementer (FAIL), y se repite 1 h del target afectado.
- **Después,** Opus completa la sección "Long run" del informe con los datos brutos de los logs.

### `.github/workflows/fuzz.yml`

- **Disparadores:** `schedule` diario (`cron: '23 4 * * *'`) y `workflow_dispatch`.
- **Entorno:** `ubuntu-24.04`, `permissions: contents: read`, `timeout-minutes: 45` y `concurrency` como en `rust.yml`.
- **Pasos:**
  1. checkout fijado, con `persist-credentials: false`;
  2. `rustup toolchain install nightly-2026-12-09 --profile minimal`;
  3. restaurar de la caché `~/.cargo/bin/cargo-fuzz`, con la clave `cargo-fuzz-0.13.2-${{ runner.os }}`; si no está, `cargo +nightly-2026-12-09 install cargo-fuzz --version 0.13.2 --locked`, y guardarlo;
  4. `cargo +nightly-2026-12-09 fetch --locked --manifest-path rust/fuzz/Cargo.toml`, que falla si el lock no está al día;
  5. copiar las semillas;
  6. un paso por target: `cargo +nightly-2026-12-09 fuzz run <t> --fuzz-dir rust/fuzz -- -max_total_time=600 <opciones comunes>`;
  7. `if: failure()`: subir `rust/fuzz/artifacts/` con `upload-artifact` fijado.
- **Desde la raíz del repo:** si `cargo fuzz` no acepta `--fuzz-dir`, el paso hace `working-directory: rust`, y el informe lo anota.
- **Sin secretos.**

### `docs/next/FUZZING_REPORT.md` (en inglés, como el resto de `docs/next/`)

Secciones:
- alcance;
- toolchain: nightly, cargo-fuzz y libfuzzer-sys;
- commit del lector fuzzeado;
- targets e invariantes;
- opciones y semillas;
- ejecuciones cortas, con los datos del implementer;
- "Long run": la deja Opus con "pending";
- hallazgos;
- cómo reproducirlo.

En `docs/next/README.md`, una fila con el mismo formato que las demás.

### `docs/next/DEPENDENCIES.md` (sección "Build tools")

Una fila para cada uno:
- nightly-2026-12-09;
- cargo-fuzz 0.13.2;
- `libfuzzer-sys` 0.4.13, con `(MIT OR Apache-2.0) AND NCSA`;
- `arbitrary` 1.5.0;
- y las demás crates de `rust/fuzz/Cargo.lock`, con las licencias de `cargo metadata --locked`.

Todas son "not distributed, fuzzing only". La fila de `simd-adler32` cambia su nota: no se alcanza al leer gzip, con la evidencia de arriba.

## Tests

1. **Rojo:** con `Cargo.toml` y los targets vacíos, `cargo +nightly-2026-12-09 fuzz build` falla porque `check` no existe. Guarda la salida.
2. **Verde con las semillas:** `cargo +nightly-2026-12-09 fuzz run <t> -- -runs=0` lee una vez cada semilla, sin pánicos, para cada target. libFuzzer da una línea `INFO: ... Done N runs` (o `-runs=0` con las semillas cargadas), y el informe incluye cuántas leyó.
3. **Prueba corta:** 60 s por target (`-max_total_time=60` y las opciones comunes) sin hallazgos. Anota la última línea de estado, con `cov`, `ft`, `corp` y `exec/s`.
4. **`cargo test` del workspace** sigue igual, porque `ost-capture` no cambia: `cargo test --manifest-path rust/Cargo.toml --workspace --locked` en ok.

Opus añade un **control negativo** en la revisión: con el lector roto a propósito en una copia, el fuzzer tiene que encontrar un pánico.

## Comandos (WSL, con `bash -l`, desde el worktree)

```bash
export CARGO_TARGET_DIR=out/cargo/linux            # solo para el workspace
cargo +nightly-2026-12-09 fuzz build --fuzz-dir rust/fuzz        # o: cd rust && cargo +nightly-2026-12-09 fuzz build
cargo +nightly-2026-12-09 fuzz run read_capture --fuzz-dir rust/fuzz -- -runs=0
cargo +nightly-2026-12-09 fuzz run read_gzip    --fuzz-dir rust/fuzz -- -runs=0
cargo +nightly-2026-12-09 fuzz run read_capture --fuzz-dir rust/fuzz -- -max_total_time=60 -max_len=1048576 -rss_limit_mb=2048 -timeout=30
cargo +nightly-2026-12-09 fuzz run read_gzip    --fuzz-dir rust/fuzz -- -max_total_time=60 -max_len=1048576 -rss_limit_mb=2048 -timeout=30
cargo +nightly-2026-12-09 fetch --locked --manifest-path rust/fuzz/Cargo.toml
cargo +nightly-2026-12-09 metadata --locked --format-version 1 --manifest-path rust/fuzz/Cargo.toml   # licencias
cargo test --manifest-path rust/Cargo.toml --workspace --locked
python3 -c "import yaml,sys; yaml.safe_load(open('.github/workflows/fuzz.yml'))"
```

Si `cargo fuzz` no acepta `--fuzz-dir`, se ejecuta desde `rust/`.

El `target/` del fuzzing queda en `rust/fuzz/target/`, que está ignorado.

## Criterios de aceptación

- [ ] El rojo está registrado.
- [ ] `-runs=0` pasa con todas las semillas en los dos targets, y la prueba de 60 s no da hallazgos en ninguno. El informe da las salidas reales.
- [ ] `rust/fuzz/Cargo.lock` está versionado, y `cargo fetch --locked` sale con 0.
- [ ] Cada crate nueva y su licencia aparecen en `DEPENDENCIES.md`.
- [ ] `fuzz.yml` carga como YAML, sus acciones están fijadas por SHA, tiene `permissions: contents: read` y no usa secretos.
- [ ] `cargo test` del workspace sigue en ok, y `ost-capture` no cambia (`git diff --stat rust/crates` vacío).
- [ ] `git diff --check` limpio; nada fuera del alcance; sin datos personales ni rutas de usuario; ni `corpus/`, ni `artifacts/`, ni `target/` de `rust/fuzz` en git.
- [ ] Tras la ejecución larga, ya con Opus: 24 h de CPU sin pánicos sin corregir, y el informe con `cov`, `ft`, el corpus, las horas de CPU y la memoria máxima.

## Riesgos y rollback

- **`libfuzzer-sys` no compila con `clang` o `g++` de WSL:** BLOCKED con la salida. No se instala nada.
- **El fuzzer encuentra un pánico en las semillas:** es un hallazgo. Va al ciclo de corrección, con su test de regresión.
- **Un invariante de este brief es falso para el lector actual** (por ejemplo, el 6 con los nombres): BLOCKED con la entrada mínima. No se relaja el invariante sin Opus.
- **El workflow diario gasta minutos de Actions:** el repo es público, así que son gratis. Es un job de unos 25 minutos al día.
- **Rollback:** revertir el commit. Borrar `rust/fuzz/target/` y `~/ost-fuzz` no afecta al repo.

## Rust y FFI

- **Crates y versiones:** `libfuzzer-sys =0.4.13`, `flate2 =1.1.11` y `ost-capture` por ruta, con un `rust/fuzz/Cargo.lock` propio.
- **Licencias nuevas:** NCSA, solo en una herramienta de desarrollo que no se distribuye. `rust/deny.toml` no cambia.
- **Superficie del bridge:** ninguna.
- **`unsafe`:** ninguno propio. La macro `fuzz_target!` es de `libfuzzer-sys`.
- **Límites:**
  - entradas de 1 MiB como mucho;
  - `max_packet_bytes` de 65 536 y 8 MiB de datos descomprimidos;
  - 2 GiB de RSS y 30 s por entrada.
- **Comandos:** los de arriba.
- **Builds:** no hace falta CMake, porque C++ no cambia.

## Desviaciones del plan (las aprueba el usuario con este brief)

1. **No hay que instalar nada:** el nightly y cargo-fuzz ya están en WSL.
2. **Las entradas de regresión** van a `rust/crates/ost-capture/tests/fuzz-regressions/`, no a `tests/corpus/fuzz/`, para no tocar el corpus generado ni sus 44 archivos.
3. **Dos commits:**
   - el arnés, la CI y el informe con las ejecuciones cortas, tras la revisión;
   - el informe con la ejecución larga, al terminarla.

   La ejecución larga la hace Opus en `~/ost-fuzz`, no en el worktree.
4. **Invariantes y opciones:** hay más invariantes que en el plan (el diferencial, el de progreso, el de interfaces y el de cuentas), y `max_packet_bytes` es de 65 536 en los dos targets.
5. **`simd-adler32`:** no se alcanza al leer gzip, con la evidencia de arriba. El riesgo que el plan dejaba al fuzzing no existe en esta ruta.

## Aprobaciones

- Revisión de Opus: aprobada.
- Aprobación del usuario: aprobada el 2026-12-10 ("Sí, apruebo"). Cubre:
  - la descarga de `libfuzzer-sys` 0.4.13, `arbitrary` 1.5.0 y `cc`;
  - las 24 h de CPU en WSL;
  - el workflow `fuzz.yml`;
  - las desviaciones 1 a 5.
