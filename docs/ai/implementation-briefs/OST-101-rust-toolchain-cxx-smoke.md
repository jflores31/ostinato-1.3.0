# Brief de implementación — OST-101: toolchain Rust, workspace cargo y smoke de CXX con Corrosion

- **Plan:** `docs/superpowers/plans/2026-12-10-ostinato-next-fase2-rust-capture.md`, tarea OST-101.
- **Riesgo (§34.7):** alto. Rust pasa a ser requisito del build en Windows y Linux, entran dependencias nuevas y cambian los tres workflows de la CI.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase2`, rama `worktree-next-fase2`, base `aecfce9`.

## Objetivo

CMake compila el crate Rust `ost-ffi` (un staticlib) con Corrosion, genera su bridge CXX y lo enlaza en el test Qt `tst_rustffi`. Ese test pasa:
- en Windows, en Release y en Debug;
- en las tres configuraciones de Linux.

Además, `cargo fmt`, `clippy`, `cargo test` y `cargo deny` pasan, y la CI ejecuta todo esto.

## Comportamiento actual (evidencia del scout y de Opus)

**El repo hoy:**
- No hay Rust en el repo: ni `rust-toolchain.toml`, ni `rust/`, ni `cmake/`.
- El repo no usa `FetchContent`.
- `CMakeLists.txt:3` declara `LANGUAGES CXX`.
- Las opciones MSVC de directorio están en `:29-32`: `/permissive- /Zc:__cplusplus /utf-8`, `NOMINMAX` y `_CRT_SECURE_NO_WARNINGS`. Solo las reciben los targets que se crean después de esas líneas.
- Los subdirectorios se añaden en `:34-44`.
- **Runtime MSVC:** ningún archivo fija `CMAKE_MSVC_RUNTIME_LIBRARY`. Por eso se usa `/MD` en Release y `/MDd` en Debug, salvo en los launchers (`launcher/CMakeLists.txt:15`). El triplet de vcpkg es `x64-windows-static-md` (`CMakePresets.json:15`).
- `drone` enlaza `ostproto` y no `ostprotogui` (`server/CMakeLists.txt:63-71`).
- **Tests:** la función `ost_add_test()` está en `tests/CMakeLists.txt:4-12`. Hay 36 tests, y el archivo acaba en `:298`.
- **CI:**
  - `windows.yml` es un solo job en `windows-2022`, con los pasos en `:34-111`.
  - `linux.yml` es una matriz de tres presets (`:30-33`). La caché de Qt solo se guarda desde `linux-release` (`:66`).
  - Las acciones están fijadas por SHA: checkout `3d3c42e5aac5ba805825da76410c181273ba90b1`, cache `55cc8345863c7cc4c66a329aec7e433d2d1c52a9` y upload-artifact `cf430e030ddbb5b0abf93d22962f4752f3646cd9`.
- `.gitattributes:2` (`* text=auto eol=lf`) ya cubre `.rs`, `.toml` y `Cargo.lock`.
- `.gitignore:43` ignora `out/`, pero no `rust/target/`.
- `docs/ai/TASK_BRIEF_TEMPLATE.md:57` y `docs/ai/REVIEW_CHECKLIST.md:58` anuncian la sección de Rust de la Fase 2.

**Corrosion 0.6.1** (leído en su tarball, el mismo que fija este brief):
- Pone el target de cargo en `<build>/cargo/<carpeta>_<5 hex del SHA-1 de la ruta del manifiesto>` (`cmake/Corrosion.cmake:775-786`) y lo pasa a cargo con `--target-dir` (`:898`).
- **Por qué el plan A no sirve:** cxx-build solo copia sus headers a `<target>/cxxbridge/` como "debugging convenience" (`cxx-build-1.0.206/src/lib.rs:150-178`). El plan A del plan, que incluía los headers desde ahí, no da una ruta estable.
- **`corrosion_add_cxxbridge(<target> CRATE <crate> FILES lib.rs)`** (`Corrosion.cmake:1734-1784`, `:1876-1960`):
  - crea una biblioteca STATIC `<target>`, compilada con los flags del directorio desde el que se llama;
  - genera el header en `<build>/corrosion_generated/cxxbridge/<target>/include/<target>/lib.h` y genera también `rust/cxx.h`;
  - usa el `cxxbridge` de la versión exacta de `cxx` si lo encuentra en `PATH` o en `~/.cargo/bin` (`:1824-1846`); si no, lo compila en el build con `cargo install cxxbridge-cmd --version X --locked` (`:1849-1875`).
- **Debug MSVC:** Corrosion documenta `corrosion_set_env_vars(<crate> "CFLAGS=-MDd" "CXXFLAGS=-MDd")` para el C++ que compila el crate `cc`; aquí es `cxx.cc`, del crate `cxx`. Está en `doc/src/common_issues.md:45-58` y lo usa su test `test/cxxbridge/cxxbridge_rust2cpp/CMakeLists.txt:13-16`.
- `FindRust` quita `msvcrt`/`msvcrtd` de las bibliotecas nativas (`cmake/FindRust.cmake:202-205`).

## Comportamiento deseado

- `cmake --preset <cualquiera>` descarga Corrosion 0.6.1, con el hash comprobado, y usa la toolchain de `rust-toolchain.toml`.
- El build compila `ost-ffi` con cargo `--locked` y genera el bridge con `cxxbridge` 1.0.206 en el target STATIC `ostcapture_ffi`.
- `tst_rustffi` enlaza `ostcapture_ffi` y comprueba tres cosas: la versión, un `Vec` de structs compartidas dentro de una struct compartida, y un `Result` que en C++ llega como `rust::Error`.
- `ostinato.exe` y `drone.exe` no cambian: nada más enlaza el crate en esta tarea.

## Alcance permitido

**Crear:**
- `rust-toolchain.toml`
- `rust/Cargo.toml`, `rust/Cargo.lock`, `rust/deny.toml` y `rust/clippy.toml`
- `rust/crates/ost-ffi/Cargo.toml` y `rust/crates/ost-ffi/src/lib.rs`
- `cmake/OstRust.cmake`
- `tests/tst_rustffi.cpp`
- `.github/workflows/rust.yml` y `.github/scripts/install-cargo-deny.sh`

**Modificar:**
- `CMakeLists.txt`: solo el `include` y su comentario.
- `tests/CMakeLists.txt`: solo un bloque al final.
- `.github/workflows/windows.yml` y `.github/workflows/linux.yml`.
- `.gitignore`: la línea `/rust/target/`.
- `docs/ai/TASK_BRIEF_TEMPLATE.md` y `docs/ai/REVIEW_CHECKLIST.md`: la nota de `:57` y `:58` se sustituye por la sección.
- `.claude/agents/ostinato-implementer.md`: reglas de Rust en "Repo-specific rules".
- `docs/next/DEPENDENCIES.md`: filas nuevas y la línea `Status`.

## Fuera de alcance

- `common/`, `client/`, `server/` y `ostprotogui`: el crate no se enlaza en la aplicación hasta OST-105.
- El contrato v1 del bridge de captura (OST-105), el crate `ost-capture`, `pcap-parser` y `flate2` (OST-103).
- `CMakePresets.json`, `packaging/`, las reglas de instalación y el SBOM (OST-105).
- `README.md`, `CLAUDE.md` y la skill `ostinato-build-windows` (OST-107).
- `.gitattributes`, que ya está cubierto.
- **No instales nada.** Opus ya instaló todo:
  - en Windows y en WSL: Rust 1.100.1 con rustfmt y clippy, `cxxbridge-cmd` 1.0.206 y cargo-deny 0.22.3;
  - solo en Windows: cargo-about 0.9.3;
  - solo en WSL: `nightly-2026-12-09` y cargo-fuzz 0.13.2.

  La única red que se usa es la que hacen cargo y FetchContent al descargar las versiones fijadas aquí.

## Diseño

### `rust-toolchain.toml`, en la raíz
```toml
[toolchain]
channel = "1.100.1"
components = ["rustfmt", "clippy"]
profile = "minimal"
```

### `rust/Cargo.toml`, el workspace
- **`[workspace]`:** `resolver = "3"`, `members = ["crates/ost-ffi"]` y `exclude = ["fuzz"]`.
- **`[workspace.package]`:**
  - `version = "0.1.0"`, `edition = "2024"`, `rust-version = "1.88"`;
  - `license = "GPL-3.0-or-later"`, `publish = false`;
  - `repository = "https://github.com/jflores31/ostinato-1.3.0"`.
- **`[workspace.dependencies]`:** `cxx = "=1.0.206"`.
- **`[workspace.lints.rust]`:** `unsafe_code = "deny"`.
- **`[workspace.lints.clippy]`:** `unwrap_used`, `expect_used`, `indexing_slicing`, `arithmetic_side_effects` y `panic`, todos `"deny"`.
- **Perfiles:** `[profile.dev]` y `[profile.release]` con `panic = "unwind"`. Comenta que `catch_unwind` (OST-105) no funciona con `abort`.

### `rust/clippy.toml`
`allow-unwrap-in-tests`, `allow-expect-in-tests`, `allow-indexing-slicing-in-tests` y `allow-panic-in-tests`, los cuatro a `true`. Si clippy 0.1.100 avisa de que no conoce una clave, quítala y dilo en el informe.

### `rust/deny.toml`
Parte de la plantilla de `cargo deny init` de la 0.22.3, para tener el esquema correcto, y deja solo esto:
- **`[graph]`:** `targets = ["x86_64-pc-windows-msvc", "x86_64-unknown-linux-gnu"]`.
- **`[advisories]`:** `yanked = "deny"`, sin `ignore`.
- **`[licenses]`:**
  - `allow = ["MIT", "Apache-2.0", "Zlib", "Unicode-3.0"]`: exactamente esas cuatro;
  - `confidence-threshold = 0.93`;
  - los crates privados del workspace se ignoran (`private = { ignore = true }`).
- **`[bans]`:** `multiple-versions = "warn"` y `wildcards = "deny"`.
- **`[sources]`:** `unknown-registry = "deny"` y `unknown-git = "deny"`; solo crates.io.

### `rust/crates/ost-ffi`
- **`Cargo.toml`:**
  - `name = "ost-ffi"`;
  - `version`, `edition`, `rust-version`, `license`, `publish` y `repository` con `.workspace = true`;
  - `[lib] crate-type = ["staticlib"]` y `doctest = false`;
  - `[dependencies] cxx.workspace = true`;
  - `[lints] workspace = true`.
- **Sin `build.rs`:** el lado C++ del bridge lo genera `corrosion_add_cxxbridge`.
- **`src/lib.rs`** lleva la cabecera GPL del repo como comentario `//`, copiada de `client/richtexticon.h:1-17`, y además:
  ```rust
  /// Version of the bridge contract; C++ checks it before using the reader (OST-105).
  pub const CAPTURE_FFI_VERSION: u32 = 1;

  #[cxx::bridge(namespace = "ostinato::capture")]
  mod ffi {
      // Smoke types of OST-101: OST-105 replaces them with the capture contract.
      struct SmokeItem { index: u32, value: u64 }
      struct SmokeBatch { items: Vec<SmokeItem>, data: Vec<u8> }

      extern "Rust" {
          fn ffi_version() -> u32;
          fn smoke_batch(count: u32) -> SmokeBatch;
          fn smoke_checked(fail: bool) -> Result<u32>;
      }
  }
  ```
- **Semántica:**
  - `ffi_version()` devuelve `CAPTURE_FFI_VERSION`.
  - `smoke_batch(count)`: con `n = min(count, 1024)`, genera `items[i] = { index: i, value: 3·i }` y `data[i] = i mod 256`, para i en 0..n. Sin `unwrap`, sin indexar y sin aritmética que el lint rechace: usa `saturating_mul` o una conversión comprobada.
  - `smoke_checked(fail)`: si `fail` es `false`, devuelve `Ok(42)`; si es `true`, devuelve un `Err` cuyo `Display` es `smoke failure`.
- **Si `unsafe_code = "deny"` rechaza el código que genera `#[cxx::bridge]`:** pon `#[allow(unsafe_code)]` solo en `mod ffi`, con un comentario que diga por qué. No se relaja nada más.
- **Tests unitarios** en el mismo archivo (`#[cfg(test)]`):
  - `ffi_version_is_one`;
  - `smoke_batch_fills_items_and_data`, con `count = 3`;
  - `smoke_batch_clamps_to_1024`, con `count = 100_000`;
  - `smoke_checked_reports_error`.

### `cmake/OstRust.cmake`
Sigue este orden:
1. `include(FetchContent)`.
2. Lee la línea `channel` de `${PROJECT_SOURCE_DIR}/rust-toolchain.toml` con `file(STRINGS ... REGEX)`. Si no la encuentra, `FATAL_ERROR`.
3. Ponla en una variable **normal**: `set(Rust_TOOLCHAIN "<canal>")`. FindRust la pasa a la caché (`FindRust.cmake:216-218`), y así un cambio en `rust-toolchain.toml` no queda tapado por una caché vieja.
4. Declara Corrosion y hazlo disponible:
   ```cmake
   FetchContent_Declare(Corrosion
       URL https://github.com/corrosion-rs/corrosion/archive/refs/tags/v0.6.1.tar.gz
       URL_HASH SHA256=e9e95b1ee2bad52681f347993fb1a5af5cce458c5ce8a2636c9e476e4babf8e3
       DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
   FetchContent_MakeAvailable(Corrosion)
   ```
5. `corrosion_import_crate(MANIFEST_PATH "${PROJECT_SOURCE_DIR}/rust/Cargo.toml" CRATES ost-ffi CRATE_TYPES staticlib LOCKED)`.
6. `corrosion_add_cxxbridge(ostcapture_ffi CRATE ost_ffi FILES lib.rs)`.
7. `if(MSVC AND CMAKE_BUILD_TYPE STREQUAL "Debug")`: `corrosion_set_env_vars(ost_ffi "CFLAGS=-MDd" "CXXFLAGS=-MDd")`. Los presets son de una sola configuración (Ninja).

Notas:
- **Comentarios:** cada bloque lleva un comentario corto en inglés que diga por qué es así: la ruta estable del header, el runtime de Debug y el canal leído del archivo.
- **Nombre del target del crate:** el CMake target del crate se supone `ost_ffi`, el nombre de la lib. Si Corrosion le da otro nombre, ajusta `CRATE` y `corrosion_set_env_vars`, y dilo en el informe.

### `CMakeLists.txt`
Entre el `endif()` de `:32` y `add_subdirectory(extra/qhexedit2)`:
```cmake
# Rust (rust/): Corrosion and the CXX bridge target ostcapture_ffi. After the
# MSVC options above, so the bridge's C++ gets /permissive- /utf-8 and NOMINMAX.
include(cmake/OstRust.cmake)
```

### `tests/CMakeLists.txt` (al final) y `tests/tst_rustffi.cpp`
```cmake
# Rust: smoke test of the CXX bridge of rust/crates/ost-ffi (cmake/OstRust.cmake)
ost_add_test(tst_rustffi LIBS ostcapture_ffi)
```

`tst_rustffi.cpp` lleva la cabecera GPL, `QTEST_GUILESS_MAIN` y `#include "ostcapture_ffi/lib.h"` y `"rust/cxx.h"`. Sus funciones de test:
- **`versionIsOne`:** `QCOMPARE(ostinato::capture::ffi_version(), 1u)`.
- **`vecOfSharedStructsCrossesBridge`:** con `smoke_batch(3)`, comprueba:
  - `items.size() == 3`;
  - `items[2].index == 2` y `items[2].value == 6`;
  - `data.size() == 3` y `data[1] == 1`.
- **`countIsClamped`:** `smoke_batch(100000).items.size() == 1024`.
- **`errorBecomesRustError`:** comprueba que `smoke_checked(false) == 42` y que `smoke_checked(true)` lanza `rust::Error` con `what()` que contiene `smoke failure`. Usa `try`/`catch`, con `QFAIL` si no lanza.

### CI
- **`windows.yml`, después de "Set environment" (`:39-46`):**
  - un paso "Install Rust toolchain": `rustup toolchain install`, que en la raíz lee `rust-toolchain.toml`, y después `rustc --version`;
  - un paso "Restore cargo cache" (`actions/cache/restore` con el SHA de arriba):
    - `id: restore-cargo`;
    - `path`: `~/.cargo/registry/index`, `~/.cargo/registry/cache` y `~/.cargo/git/db`;
    - `key: cargo-${{ runner.os }}-${{ hashFiles('rust/Cargo.lock') }}`.
  - **Después de "Build":** "Save cargo cache" si no hubo acierto, igual que la caché de Qt (`:59-64`).
- **`linux.yml`, después de "Install packages":**
  - los mismos dos pasos;
  - "Save cargo cache" solo con `matrix.preset == 'linux-release'`, como `:66`.
- **`cxxbridge-cmd` en la CI:** no se instala aparte. Corrosion lo compila con `--locked` cuando no lo encuentra (`Corrosion.cmake:1849-1875`).
- **`rust.yml` nuevo:**
  - `name: Rust`, en `push`, `pull_request` y `workflow_dispatch`, con `paths:` limitado a `rust/**`, `rust-toolchain.toml`, `.github/workflows/rust.yml` y `.github/scripts/install-cargo-deny.sh`;
  - `permissions: contents: read` y la misma `concurrency` que los otros dos workflows;
  - un job `checks` en `ubuntu-24.04` con `timeout-minutes: 30`;
  - **pasos:**
    1. checkout fijado, con `persist-credentials: false`;
    2. toolchain;
    3. caché de cargo;
    4. `cargo fmt --manifest-path rust/Cargo.toml --all -- --check`;
    5. `cargo clippy --manifest-path rust/Cargo.toml --workspace --all-targets --locked -- -D warnings`;
    6. `cargo test --manifest-path rust/Cargo.toml --workspace --locked`;
    7. `bash .github/scripts/install-cargo-deny.sh "$HOME/.local/bin"` y añadir ese directorio a `GITHUB_PATH`;
    8. `cargo deny --manifest-path rust/Cargo.toml check`; si no encuentra `rust/deny.toml` sola, pásaselo con `--config`;
    9. guardar la caché.
- **`.github/scripts/install-cargo-deny.sh <bindir>`:** sigue el estilo de `.github/scripts/install-qt-linux.sh`, con `set -euo pipefail`, uso, comprobación de herramientas, `mktemp` y `trap`.
  - Descarga `https://github.com/EmbarkStudios/cargo-deny/releases/download/0.22.3/cargo-deny-0.22.3-x86_64-unknown-linux-musl.tar.gz`.
  - Antes de extraer, comprueba con `sha256sum` el SHA-256 `f035cdae94653ba549241b4ef9e442b35649e9f7f5c1ee462381571763a9ff8c`. Opus lo verificó: coincide con el `.sha256` publicado y con el digest de GitHub (5 046 992 bytes).
  - Deja solo `cargo-deny` en `<bindir>`.

### Documentos
- **`docs/ai/TASK_BRIEF_TEMPLATE.md`:** sustituye la nota de `:57` por la sección `## Rust y FFI (si la tarea toca rust/, cmake/OstRust.cmake o el bridge)`, con estas líneas para rellenar:
  - crates y versiones fijadas con `=`, y el `Cargo.lock` revisado;
  - licencias nuevas, también las transitivas, y `cargo deny check`;
  - superficie del bridge: funciones, tipos compartidos, propiedad y errores (`Result` → `rust::Error`);
  - `unsafe`: dónde y por qué; por defecto, ninguno;
  - límites de memoria y de tamaño de lo que cruza el bridge;
  - comandos cargo con `CARGO_TARGET_DIR` por plataforma;
  - builds: Windows Debug y Release sin LNK2038 ni LNK4098, y las tres configuraciones de Linux.
- **`docs/ai/REVIEW_CHECKLIST.md`:** sustituye la nota de `:58` por `## Rust y CXX`, antes de `## Veredicto`, con casillas para:
  - versiones fijadas, `Cargo.lock` versionado y `--locked`;
  - fmt, clippy `-D warnings`, test y deny con salida real;
  - nada de `unsafe` nuevo, o justificado solo donde lo exige la macro de CXX;
  - nada de `unwrap`, `expect`, indexación ni aritmética sin comprobar fuera de los tests;
  - ningún pánico cruza el bridge: lo que puede fallar devuelve `Result`, y C++ captura `rust::Error`;
  - por el bridge no cruzan tipos Qt ni Protobuf, ni punteros crudos, y se hace una llamada por lote;
  - Windows Debug sin LNK2038 ni LNK4098, y `drone.exe` sin Rust;
  - `ecc:rust-review` ejecutada;
  - licencias de los crates en `DEPENDENCIES.md`.
- **`.claude/agents/ostinato-implementer.md`, en "Repo-specific rules":**
  - **Toolchain:** la de `rust-toolchain.toml`, con `%USERPROFILE%\.cargo\bin` (o `~/.cargo/bin`) en `PATH`.
  - **Órdenes cargo:** todas con `--manifest-path rust/Cargo.toml` y `--locked`, y con `CARGO_TARGET_DIR=out/cargo/windows` en Windows o `out/cargo/linux` en WSL. El worktree lo comparten los dos sistemas: nunca `rust/target`.
  - **Antes de informar de un cambio de Rust:** fmt `--check`, clippy `-D warnings`, test y deny.
  - **Fuera de los tests:** nada de `unsafe`, `unwrap`, `expect` ni indexación o aritmética sin comprobar.
- **`docs/next/DEPENDENCIES.md`** (en inglés, con el formato de cada tabla y la evidencia **[observed]**):
  - **Tabla de componentes:**
    - `cxx` (`cxx`, `cxxbridge-macro`, `cxxbridge-flags`) 1.0.206: direct, static (por ahora solo en `tst_rustffi`), MIT OR Apache-2.0, crates.io con el checksum en `rust/Cargo.lock`;
    - sus transitivas `foldhash` 0.2.0 (Zlib) y `link-cplusplus` 1.0.12 (MIT OR Apache-2.0);
    - Corrosion 0.6.1: build-only, MIT, con la URL y el SHA-256 de arriba.
  - **Tabla de build tools:**
    - Rust 1.100.1 (rustc, cargo, rustfmt y clippy, por rustup);
    - `cxxbridge-cmd` 1.0.206;
    - cargo-deny 0.22.3, con el SHA-256 del binario de la CI;
    - una fila "build-time crates of cxx (proc-macro and build scripts, not shipped)" con nombre, versión y licencia, sacados de `cargo metadata --locked` del lockfile real. Ahí aparece `unicode-ident`, con `(MIT OR Apache-2.0) AND Unicode-3.0`.
  - **La línea `Status`:** añade "Rust rows added in Phase 2 (OST-101), 2026-12-10".

## Interfaces y compatibilidad

- **C++ (lo usa OST-105):**
  - el target STATIC `ostcapture_ffi`, que crea Corrosion;
  - los headers `"ostcapture_ffi/lib.h"` y `"rust/cxx.h"`, con el namespace `ostinato::capture`;
  - `ffi_version()`, `smoke_batch(std::uint32_t)` y `smoke_checked(bool)`. La última lanza `rust::Error`.
- **Protobuf, sesiones y PCAP:** sin cambios.
- **Windows:** Rust 1.100.1 y `rustup` en `PATH` pasan a ser requisitos del build. Debug MSVC funciona con `-MDd` en `cc`.
- **Linux:** los mismos requisitos. `cc` usa el compilador C++ del sistema.
- **Compatibilidad hacia atrás:** `ostinato.exe` y `drone.exe` no enlazan nada de Rust en esta tarea.

## Dependencias y licencia

| Qué | Versión | Licencia | Origen | Notas |
|---|---|---|---|---|
| Rust (rustc, cargo, rustfmt, clippy) | 1.100.1 | MIT OR Apache-2.0 | rustup, static.rust-lang.org | build; ya instalado en Windows y WSL |
| Corrosion | 0.6.1 | MIT | tarball de GitHub, SHA-256 `e9e95b1e…babf8e3` (103 330 bytes, calculado por Opus) | build; FetchContent |
| `cxx` | **1.0.206** | MIT OR Apache-2.0 | crates.io | **cambio de pin**: el plan decía 1.0.205; la 1.0.206 (2026-12-10) solo trae "Fix dependency on yanked version of serde" |
| `foldhash`, `link-cplusplus` | 0.2.0, 1.0.12 | Zlib; MIT OR Apache-2.0 | crates.io | transitivas normales de `cxx` |
| crates de build de `cxx` | las del lockfile | MIT OR Apache-2.0; `codespan-reporting` Apache-2.0; `unicode-ident` (MIT OR Apache-2.0) AND **Unicode-3.0** | crates.io | no se distribuyen; Unicode-3.0 es permisiva y compatible con la GPL |
| `cxxbridge-cmd` | 1.0.206 | MIT OR Apache-2.0 | crates.io (`cargo install --locked`) | build; sustituye a `cxx-build`, que no se usa |
| cargo-deny | 0.22.3 | MIT OR Apache-2.0 | local: `cargo install --locked`; CI: binario musl con SHA-256 `f035cdae…c0d0` | build y CI |

La lista de licencias permitidas es exactamente MIT, Apache-2.0, Zlib y Unicode-3.0. Todo lo de esta tabla necesita la aprobación del usuario: el riesgo es alto y entran dependencias nuevas.

## Desviaciones del plan (las aprueba el usuario con este brief)

1. **`cxx` pasa de 1.0.205 a 1.0.206.** Es el parche que salió hoy.
2. **Se usa el plan B del plan: `corrosion_add_cxxbridge` con `cxxbridge-cmd`, en lugar de `cxx-build` en `build.rs`.** Con Corrosion, el target de cargo lleva un hash, y cxx-build solo deja sus headers ahí "por conveniencia".
   - El header pasa a ser `"ostcapture_ffi/lib.h"`, en lugar de `"ost-ffi/src/lib.rs.h"`.
   - `ostcapture_ffi` es un target STATIC, no INTERFACE.
   - El C++ del bridge se compila con los flags del proyecto.
3. **El smoke comprueba también un `Vec` de structs compartidas y `Result` → `rust::Error`.** Así se cierra el riesgo "CXX y `Vec<PacketMeta>`" del plan antes de OST-105.
4. **El `include` va después de las opciones MSVC (`:32`),** no justo tras `find_package`, para que el target del bridge las reciba.
5. **ctest pasa a 37 tests**, porque OST-102 se hizo antes.
6. **`.gitattributes` no cambia,** porque `:2` ya cubre los archivos de Rust.
7. **cargo-deny en la CI es el binario oficial con SHA-256 fijado**, como los scripts de Qt, en lugar de `cargo install` (unos 3 minutos) o de una acción más.
8. **Unicode-3.0 entra en la lista de licencias permitidas,** solo por `unicode-ident`, que se usa al compilar.

## Tests

- **Rojo:** registra `tst_rustffi` antes de que exista `ostcapture_ffi`. La configuración o el build deben fallar porque falta el target o el header. Guarda esa salida.
- **Qt Test:** `tests/tst_rustffi.cpp`, con 4 funciones.
- **Rust:** 4 tests unitarios en `ost-ffi`.
- **Regresión:** ctest completo, con 37 tests, en cinco builds: `msvc-release`, `msvc-debug`, `linux-release`, `linux-clang-release` y `linux-asan`.
- **Offline:** ningún test usa la red ni genera tráfico.

### Comandos

Windows, en una sola orden de PowerShell por build. `msvc-debug` se configura desde cero en el worktree: lánzalo en segundo plano.

```powershell
& 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\Tools\Launch-VsDevShell.ps1' -Arch amd64 -HostArch amd64 -SkipAutomaticLocation
$env:PATH = "C:\Qt\6.12.1\msvc2022_64\bin;$env:USERPROFILE\.cargo\bin;$env:PATH"
cmake --preset msvc-release; cmake --build --preset msvc-release; ctest --preset msvc-release
cmake --preset msvc-debug;   cmake --build --preset msvc-debug 2>&1 | Tee-Object out\msvc-debug-build.log; ctest --preset msvc-debug
Select-String -Path out\msvc-debug-build.log -Pattern 'LNK2038|LNK4098|warning'
$env:CARGO_TARGET_DIR = "out/cargo/windows"
cargo generate-lockfile --manifest-path rust/Cargo.toml        # solo la primera vez
cargo fmt --manifest-path rust/Cargo.toml --all -- --check
cargo clippy --manifest-path rust/Cargo.toml --workspace --all-targets --locked -- -D warnings
cargo test --manifest-path rust/Cargo.toml --workspace --locked
cargo deny --manifest-path rust/Cargo.toml check
cargo tree --manifest-path rust/Cargo.toml --locked -e normal,build --prefix none --format '{p} {l}'
```

WSL Ubuntu, en segundo plano por lo que tarda; `bash -lc` carga `~/.cargo/env`:

```bash
cd /mnt/d/Proyectos/ostinato-1.3.0/.claude/worktrees/next-fase2
export CARGO_TARGET_DIR=out/cargo/linux
for p in linux-release linux-clang-release linux-asan; do
  cmake --preset $p && cmake --build --preset $p && ctest --preset $p || break
done
cargo clippy --manifest-path rust/Cargo.toml --workspace --all-targets --locked -- -D warnings
cargo test --manifest-path rust/Cargo.toml --workspace --locked
cargo deny --manifest-path rust/Cargo.toml check
```

**Que la app no enlaza Rust:** busca `ost_ffi` en las líneas de enlace de `ostinato.exe` y `drone.exe` dentro de `out/build/msvc-release/build.ninja`. No debe aparecer.

**YAML:** si en WSL está disponible `python3 -c "import yaml"`, carga los tres workflows con `yaml.safe_load`. Si no está, dilo en el informe. La CI real se valida en el primer push, que necesita aprobación.

## Criterios de aceptación

- [ ] El rojo del test está registrado, con su salida.
- [ ] `msvc-release`: ctest con `100% tests passed, 0 tests failed out of 37`, y `tst_rustffi` en PASS.
- [ ] `msvc-debug`: 37 de 37, y el log del build sin `LNK2038` ni `LNK4098`.
- [ ] WSL: `linux-release`, `linux-clang-release` y `linux-asan`, cada uno con 37 de 37.
- [ ] En Windows, fmt sin salida, clippy sin avisos, `cargo test` con `test result: ok` y `cargo deny check` con `advisories ok, bans ok, licenses ok, sources ok`. En WSL, clippy, test y deny con el mismo resultado.
- [ ] `rust/Cargo.lock` contiene `cxx 1.0.206` y solo el grafo de `cxx`; el informe trae la lista de paquetes con su licencia.
- [ ] `ostinato.exe` y `drone.exe` no enlazan `ost_ffi`.
- [ ] Los tres workflows usan solo acciones fijadas por SHA, `permissions: contents: read` y `persist-credentials: false`.
- [ ] Sin avisos nuevos del compilador. Si el código generado por cxxbridge da alguno, el informe lo cita: no se edita el código generado, y solo se silencia en `ostcapture_ffi` con el número del aviso y el motivo.
- [ ] `git diff --check` limpio; ningún archivo fuera del alcance; sin datos personales ni rutas de usuario.
- [ ] Comandos exactos y resultados reales en el informe.

## Riesgos y rollback

- **El target del crate no se llama `ost_ffi`:** ajústalo e informa.
- **`unsafe_code = "deny"` choca con la macro:** `#[allow(unsafe_code)]` solo en `mod ffi`.
- **`LNK4098` en Debug:** dentro de `if(MSVC)`, `target_link_options(ostcapture_ffi INTERFACE "$<$<CONFIG:Debug>:/NODEFAULTLIB:msvcrt.lib>")`, y el informe lo explica. Un `LNK2038` es un FAIL: no se tapa.
- **El hash de Corrosion no coincide:** BLOCKED. No cambies el hash sin Opus.
- **La CI** no se puede validar hasta el push, que necesita aprobación.
- **Rollback:** revertir el commit de la tarea. Las herramientas se quitan con `rustup toolchain uninstall 1.100.1` y `cargo uninstall cxxbridge-cmd cargo-deny cargo-about cargo-fuzz`.

## Aprobaciones

- Revisión de Opus: aprobada.
- Aprobación del usuario: aprobada el 2026-12-10 ("Sí, apruebo"), con las desviaciones 1 a 8.
