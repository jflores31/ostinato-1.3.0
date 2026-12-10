# Brief de implementación — OST-009: build de Linux (WSL) y CI de Linux

- **Plan:** Ostinato Next Plan Maestro, Fase 1, Tarea 9 (§8, §16.1 paso 4; grupo B punto 14: GCC, Clang y ASan/UBSan).
- **Riesgo (§34.7):** alto. Plataforma nueva; toca el CMake que comparte Windows; necesita `sudo` en WSL (lo ejecuta el usuario), una descarga de Qt para Linux (~188 MB) y un push.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `90235a9`.

## Objetivo
1. El proyecto configura, compila y pasa `ctest` en Ubuntu 24.04 (WSL y `ubuntu-24.04` de GitHub Actions) con:
   - GCC 13, Release;
   - Clang 18, Release;
   - GCC 13, Debug con `-fsanitize=address,undefined`.
2. Windows no cambia: `msvc-release` configura, compila con los mismos 5 avisos y pasa `ctest` 18/18.
3. `.github/workflows/linux.yml` ejecuta las tres configuraciones en cada push y en cada pull request a `main`.

## Comportamiento actual (evidencia del scout y de Opus)
- **Configure, primer fallo:** `CMakeLists.txt:11` `find_package(protobuf CONFIG REQUIRED)`. En Windows lo resuelve vcpkg. Ubuntu instala protobuf 3.21.12 con `libprotobuf-dev`; que traiga `protobuf-config.cmake` no está verificado. `FindProtobuf` de CMake sí da `protobuf::libprotobuf`, `protobuf::protoc` y `protobuf_generate(TARGET ... LANGUAGE ... IMPORT_DIRS ... PROTOC_OUT_DIR ...)`, que es lo que usan `common/CMakeLists.txt:119-121`, `:261-263` y `rpc/CMakeLists.txt:18`.
- **Npcap sin guarda:** `server/CMakeLists.txt:3-19`:
  - `find_path`/`find_library` `REQUIRED` en `NPCAP_SDK_DIR` (`:6-12`);
  - target INTERFACE `npcap` con `HAVE_REMOTE WPCAP`, `delayimp` y `/DELAYLOAD` (`:14-19`).

  Lo enlazan `drone` (`server/CMakeLists.txt:63`) y `tst_droneparams` (`tests/CMakeLists.txt:112`). `drone` enlaza además `iphlpapi` (`:64`).
- **Linux en drone:**
  - todas las fuentes ya están en `server/CMakeLists.txt:24-54`, con guardas internas `Q_OS_LINUX`/`Q_OS_WIN32`/`Q_OS_BSD4`;
  - `linuxport.cpp:35-37` y `linuxhostdevice.cpp:29` incluyen `netlink/route/*.h` (libnl-3 y libnl-route-3);
  - `linuxport.cpp:55-61` usa `IFLA_STATS64` (contadores de 64 bits) solo con `HAVE_IFLA_STATS64`, que hoy nadie define.

  El `server/drone.pro` de upstream (en `8c924fe^`) enlazaba `-lpcap -lnl-3 -lnl-route-3`, con `INCLUDEPATH /usr/include/libnl3`, y definía `HAVE_IFLA_STATS64` si `/usr/include/linux/if_link.h` contiene `IFLA_STATS64`.
- **Salida del build:** `qt_standard_project_setup()` (`CMakeLists.txt:14`) fija `CMAKE_RUNTIME_OUTPUT_DIRECTORY` **solo en Windows** (`Qt6CoreMacros.cmake:3744-3753`). En Linux queda vacía, y entonces:
  - `client/CMakeLists.txt:97` (`font_dir`) y `client/themes/CMakeLists.txt:9` (`theme_dir`) pasan a `/fonts` y `/themes`;
  - los ejecutables quedan repartidos por subdirectorios;
  - `tst_thememanager.cpp:185-186` busca `themes/` junto al ejecutable y fallaría.
- **Recursos `.rc`** en las fuentes, sin guarda: `client/CMakeLists.txt:65` (`ostinato.rc`) y `server/CMakeLists.txt:53` (`drone.rc`). Las definiciones `WIN32_LEAN_AND_MEAN NTDDI_VERSION _WIN32_WINNT` (`server/CMakeLists.txt:57-58`) no hacen nada en Linux.
- **Ya protegido:** `if(MSVC)` en `CMakeLists.txt:16-19`; `if(WIN32)` con launchers, instalación y windeployqt en `CMakeLists.txt:39-71`.
- **Presets:** `msvc-base` (`CMakePresets.json:5-21`) lleva la condición `hostSystemName == Windows`, el toolchain de vcpkg, `CMAKE_CXX_COMPILER cl` y las rutas de Windows. Un preset de Linux no puede heredar de él.
- **Tests:**
  - `tst_timestamp.cpp:88, 103, 118` hacen `QSKIP("Windows only")` en Linux: 3 casos saltados, que no cuentan como pasados;
  - `linuxDurations` (`:124-135`) sí corre en Linux;
  - los tests con widgets fijan `QT_QPA_PLATFORM=offscreen` y necesitan `plugins/platforms/libqoffscreen.so`.
- **Debug:** `CMakeLists.txt:22-24` compila `extra/modeltest` solo en Debug, y el cliente lo instancia (`client/CMakeLists.txt:69-87`). No se ha compilado desde el port (riesgo de OST-011); el preset con sanitizers es Debug, así que lo compilará por primera vez.
- **Construcciones dudosas para GCC/Clang** (sin confirmar; lo dirá la compilación):
  - `server/pcapsession.h:51-54`, `qHash(const ThreadId&)` de un argumento. Qt 6 lo admite (`HasQHashSingleArgOverload`), quizá con un aviso;
  - `common/uint128.h:33`, `UInt128(int)` implícito;
  - `std::sort` sin `<algorithm>` en `client/streamstatsmodel.cpp:320`, `client/xtableview.h:84` y `server/abstractport.cpp:256, 519`.
- **WSL** (Opus, 2026-12-04):
  - Ubuntu 24.04.4, kernel 6.6 WSL2, 12 CPU, 19 GB de RAM y 954 GB libres;
  - sin gcc, clang, cmake, ninja, pkg-config ni 7z (solo `python3`, `curl` y `git`);
  - `sudo` pide contraseña;
  - componentes `main universe restricted multiverse`, con listas de apt de febrero de 2026, así que hace falta `apt update`;
  - candidatos: `libprotobuf-dev 3.21.12-8.2ubuntu0.2` y `cmake 3.28.3`;
  - el árbol del worktree está en LF (`.gitattributes`: `* text=auto eol=lf`).
- **Qt 6.12.1 para Linux:** `https://download.qt.io/online/qtsdkrepository/linux_x64/desktop/qt6_6121/qt6_6121/qt.qt6.6121.linux_gcc_64/`.
  - El directorio no es `qt6_6121_linux_gcc_64` (la ruta de Windows sí lleva el kit).
  - `Updates.xml` extrae los módulos en `@TargetDir@/6.12.1/gcc_64` y la ICU en `@TargetDir@/6.12.1/gcc_64/lib`.
  - Compilado en RHEL 9.6 (glibc 2.34), así que vale para Ubuntu 24.04 (glibc 2.39).
  - Archivos necesarios (prefijo `6.12.1-0-202611180427`, sufijo `.7z`); los SHA-256 son los `.sha256` de download.qt.io:

    | Módulo | Archivo | Bytes | SHA-256 |
    |---|---|---|---|
    | qtbase | `6.12.1-0-202611180427qtbase-Linux-RHEL_9_6-GCC-Linux-RHEL_9_6-X86_64.7z` | 23837142 | `4d788ab11c38af56f0d6fead23cf6e133e5fb9c8c31ffe41bfc1df2a21c1dc39` |
    | qtsvg | `6.12.1-0-202611180427qtsvg-Linux-RHEL_9_6-GCC-Linux-RHEL_9_6-X86_64.7z` | 298062 | `7f1be015cf4adb403e671410931605da3ec4d446cd18407fdac16199dab2e75e` |
    | qtdeclarative | `6.12.1-0-202611180427qtdeclarative-Linux-RHEL_9_6-GCC-Linux-RHEL_9_6-X86_64.7z` | 153992494 | `f1099a9debf5c610ea4d59504dda85b62536febc62e68f47e47cb65c870f08d5` |
    | ICU (va en `lib/`) | `6.12.1-0-202611180427icu-linux-Rhel8.6-x86_64.7z` | 9660661 | `5e2f2e0016e4c3264a2eb38073e65f4a39b7aea8d48424e205551b3ac44c5937` |

## Comportamiento deseado
1. **`CMakeLists.txt`:**
   - Protobuf: en `WIN32`, `find_package(protobuf CONFIG REQUIRED)` como hoy; en el resto, `find_package(Protobuf 3.21 REQUIRED)` en modo módulo. Un comentario dice por qué (Ubuntu no trae la configuración CMake de protobuf, o no se cuenta con ella).
   - Justo después de `qt_standard_project_setup()`: si `CMAKE_RUNTIME_OUTPUT_DIRECTORY` está vacía, se fija a `${CMAKE_BINARY_DIR}`, con un comentario. Así los ejecutables, `themes/` y `fonts/` quedan juntos, como en Windows, donde Qt ya la fija al mismo directorio.
2. **`server/CMakeLists.txt`:**
   - Un target INTERFACE `ostpcap`, que sustituye a `npcap`:
     - en `WIN32`, el bloque Npcap de hoy, sin cambios de contenido (`NPCAP_SDK_DIR`, `HAVE_REMOTE WPCAP`, `delayimp`, `/DELAYLOAD`);
     - en el resto, libpcap con `pkg_check_modules(... REQUIRED IMPORTED_TARGET libpcap)`.
   - En Linux (`CMAKE_SYSTEM_NAME STREQUAL "Linux"`):
     - `pkg_check_modules(LIBNL REQUIRED IMPORTED_TARGET libnl-3.0 libnl-route-3.0)`, enlazado a `drone`;
     - `HAVE_IFLA_STATS64` si compila un fragmento con `IFLA_STATS64` y `struct rtnl_link_stats64` de `<linux/if_link.h>` (`check_cxx_source_compiles`). Es lo mismo que hacía upstream con `grep`.
   - Solo en `WIN32`: `drone.rc` (con `target_sources`), las definiciones `WIN32_LEAN_AND_MEAN NTDDI_VERSION _WIN32_WINNT` e `iphlpapi`.
3. **`client/CMakeLists.txt`:** `ostinato.rc` solo en `WIN32` (`target_sources`).
4. **`tests/CMakeLists.txt`:**
   - `tst_droneparams` enlaza `ostpcap` en lugar de `npcap`;
   - el comentario de la línea 2 dice que el `PATH` es para las DLL de Windows.
5. **Código C++:** solo los cambios mínimos que pidan los errores de GCC 13 o Clang 18, sin cambiar el comportamiento. Cada uno, con su error en el informe. Un aviso nuevo no se corrige: se anota.
6. **`CMakePresets.json`**, sin tocar los presets existentes:
   - `linux-base` (oculto): Ninja, `binaryDir` `${sourceDir}/out/build/${presetName}`, `CMAKE_PREFIX_PATH` `$env{HOME}/Qt/6.12.1/gcc_64` y `condition` `hostSystemName == Linux`;
   - `linux-release`: `CMAKE_CXX_COMPILER g++`, Release;
   - `linux-clang-release`: `CMAKE_CXX_COMPILER clang++`, Release;
   - `linux-asan`: `g++`, Debug, con `CMAKE_CXX_FLAGS` y `CMAKE_EXE_LINKER_FLAGS` `-fsanitize=address,undefined -fno-omit-frame-pointer`;
   - build presets con el mismo nombre;
   - test presets con `outputOnFailure`, `noTestsAction: error` y `timeout` 120 (300 en `linux-asan`). `linux-asan` lleva además `environment`: `ASAN_OPTIONS=detect_leaks=0` y `UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1`.
7. **`.github/scripts/install-qt-linux.sh`** (bash, `set -euo pipefail`; se ejecuta con `bash <script> <raíz>`):
   - instala los 4 archivos de la tabla en `<raíz>/6.12.1/gcc_64`, con la ICU en `.../gcc_64/lib`;
   - se niega a sobrescribir un destino que ya exista;
   - exige `7z` y `curl`;
   - descarga a un directorio temporal (`mktemp -d`, borrado con `trap`), con `curl -fL --retry 3`;
   - verifica **todos** los SHA-256 (`sha256sum -c`) antes de extraer nada;
   - extrae con `7z x -y -o<destino>`;
   - al final comprueba que existen `lib/cmake/Qt6/Qt6Config.cmake`, `lib/libQt6Core.so.6` y `plugins/platforms/libqoffscreen.so`;
   - empieza con un comentario de 2 a 4 líneas, como `install-qt.ps1`.
8. **`.github/workflows/linux.yml`:**
   - `name: Linux`; los mismos disparadores, `permissions`, `concurrency` y `paths-ignore` que `windows.yml`;
   - job `build-test` en `ubuntu-24.04`, `timeout-minutes: 90`, `strategy.fail-fast: false` y `matrix.preset: [linux-release, linux-clang-release, linux-asan]`;
   - pasos:
     1. checkout con el mismo SHA que en Windows y `persist-credentials: false`;
     2. `sudo apt-get update` e instalación `--no-install-recommends` de los paquetes de la sección "Dependencias";
     3. `actions/cache/restore` (mismo SHA) de `~/Qt`, con clave `qt-6.12.1-linux_gcc_64-${{ hashFiles('.github/scripts/install-qt-linux.sh') }}` e `id: restore-qt`;
     4. si no hubo acierto, `bash .github/scripts/install-qt-linux.sh "$HOME/Qt"`, y después `actions/cache/save` con `cache-primary-key`, solo cuando `matrix.preset == 'linux-release'` (un único job guarda la caché);
     5. `cmake --preset ${{ matrix.preset }}`, `cmake --build --preset ${{ matrix.preset }}` y `ctest --preset ${{ matrix.preset }}`;
     6. con `if: failure()`, `actions/upload-artifact` (mismo SHA) de `out/build/${{ matrix.preset }}/Testing/Temporary/LastTest.log`, con nombre `linux-logs-${{ matrix.preset }}`, `if-no-files-found: ignore` y `retention-days: 7`;
   - el nombre del preset solo sale de la matriz fija, nunca de datos de un tercero.
9. **Documentación** (en inglés, solo esto):
   - `CLAUDE.md`, "Build, test, package": un párrafo "**Linux:**" con los presets, el script de Qt (instala en `~/Qt/6.12.1/gcc_64`), la lista de `apt` y que la CI de Linux es `linux.yml` con las tres configuraciones;
   - `CLAUDE.md`, "Project structure": la línea de `.github/` dice "Windows and Linux CI";
   - `README.md:42`: "... in GitHub Actions on Windows and Linux".

## Dependencias
Paquetes de Ubuntu 24.04, los mismos en WSL y en la CI:
`build-essential cmake ninja-build pkg-config clang protobuf-compiler libprotobuf-dev libpcap-dev libnl-3-dev libnl-route-3-dev libgl1-mesa-dev libegl-dev libxkbcommon-dev libfontconfig1 libfreetype6 libdbus-1-3 libglib2.0-0t64 p7zip-full`

- Las bibliotecas de ejecución (fontconfig, freetype, dbus, glib, EGL, xkbcommon) las necesitan las bibliotecas de Qt y el plugin offscreen. Si al ejecutar falta alguna, se añade y se informa, con la salida de `ldd`.
- Licencias: libpcap (BSD), libnl (LGPL-2.1) y protobuf (BSD) son compatibles con GPL-3.0. Qt (LGPL-3.0) igual que en Windows. Nada se redistribuye.

## Alcance permitido
- `CMakeLists.txt`, `server/CMakeLists.txt`, `client/CMakeLists.txt`, `tests/CMakeLists.txt` y `CMakePresets.json` (solo lo del punto 6).
- Fuentes C++: solo las correcciones mínimas del punto 5.
- Crear `.github/scripts/install-qt-linux.sh` y `.github/workflows/linux.yml`.
- `CLAUDE.md` y `README.md`: solo lo del punto 9.
- ASCII y LF en todo lo tocado; los scripts y el workflow empiezan con un comentario de 2 a 4 líneas.

## Fuera de alcance
- `cmake --install` y empaquetado en Linux, `.desktop`, iconos y `make_release.py`.
- Ejecutar drone con capacidades de red (`CAP_NET_RAW`) o generar tráfico: prohibido sin la aprobación del usuario.
- Corregir lo que encuentren los sanitizers: **se para y se informa** con la traza. Opus decide si va en otra ronda o en otra tarea.
- `HAVE_IFLA_STATS64` en tiempo de ejecución (sin tráfico ni interfaces reales).
- Otros cambios en los presets de Windows, en `vcpkg.json` o en `windows.yml`.
- Push, commit y `sudo`: el push y el commit los hace Opus; el `sudo` lo ejecuta el usuario.

## Interfaces y compatibilidad
- **C++/Qt/API:** sin cambios de comportamiento.
- **CMake:** el target `npcap` se renombra a `ostpcap`; Windows conserva el mismo contenido. `CMAKE_RUNTIME_OUTPUT_DIRECTORY` no cambia en Windows (Qt ya la fija a `CMAKE_BINARY_DIR`).
- **Protobuf:** 3.21.12 en los dos sistemas (vcpkg en Windows, apt en Linux). La capa RPC usa `cc_generic_services`, que la 3.21 conserva.
- **Windows:** después de los cambios, `cmake --preset msvc-release --fresh`, el build y `ctest` deben dar lo mismo que antes.

## Tests
No hay test nuevo: la tarea es portabilidad del build. Se verifica con:
1. **Qt en WSL:** `bash .github/scripts/install-qt-linux.sh "$HOME/Qt"`, con la salida (4 `OK` de `sha256sum` y las 3 comprobaciones). Solo después de que el usuario apruebe la descarga y haya instalado los paquetes.
2. **WSL**, desde `/mnt/d/Proyectos/ostinato-1.3.0/.claude/worktrees/next-fase1`, para cada preset (`linux-release`, `linux-clang-release`, `linux-asan`):
   - `cmake --preset <p>`, `cmake --build --preset <p>` y `ctest --preset <p>`, con la salida en `<scratchpad>/ost009/<p>-{configure,build,ctest}.log`;
   - en el informe: errores y avisos del compilador (recuento y los primeros de cada tipo), el resumen de ctest y los `QSKIP`.
3. **`ldd`** de `out/build/linux-release/tst_thememanager` y de `drone`: sin `not found`.
4. **Windows:** desde la developer shell, `cmake --preset msvc-release --fresh`, `cmake --build --preset msvc-release` (los mismos 5 avisos) y `ctest --preset msvc-release --timeout 60` (18/18).
5. **Workflow:**
   - las líneas `uses:` con su SHA completo;
   - ningún `${{ }}` con datos de un tercero dentro de `run:`;
   - la clave de caché con el hash del script.

   `python3 -I -c "import yaml"` en WSL: si existe, `yaml.safe_load` del workflow; si no, se dice.
6. **Higiene:**
   - `git diff --check`;
   - 0 CR y 0 bytes > 127 en lo tocado;
   - `bash -n` del script;
   - `git status --short` con solo los archivos del alcance.

## Criterios de aceptación
- [ ] Los tres presets de Linux configuran, compilan y pasan `ctest` en WSL (18 tests; los `QSKIP` de Windows de `tst_timestamp` se listan), con salidas reales.
- [ ] `linux-asan` sin informes de ASan ni de UBSan; o, si los hay, el implementer paró e informó con la traza.
- [ ] Windows: `msvc-release` sin cambios (5 avisos, 18/18).
- [ ] El script de Qt verifica los 4 SHA-256 antes de extraer, y se probó en WSL.
- [ ] `linux.yml`: acciones por SHA, `contents: read`, sin secretos, la matriz de 3 y la caché de Qt guardada por un solo job.
- [ ] Solo los archivos del alcance; ASCII y LF.
- [ ] Sin commit ni push.

## Riesgos y rollback
- **Errores de GCC/Clang en código que MSVC acepta:** se corrigen con el cambio mínimo, y el informe los lista.
- **`extra/modeltest` no compila (Debug):** se informa. Si es trivial, se corrige; si no, Opus decide (por ejemplo, `QAbstractItemModelTester`).
- **Hallazgos de ASan/UBSan en código antiguo** (lecturas no alineadas en los parsers de protocolos, por ejemplo): se para y se informa.
- **Faltan bibliotecas de ejecución de Qt:** `ldd` lo dice; se añaden a la lista de `apt`.
- **Compilar en `/mnt/d` desde WSL es lento** (9P): se acepta.
- **Rollback:**
  - antes del commit: `git restore` de los archivos modificados, y borrar `install-qt-linux.sh` y `linux.yml`;
  - después: `git revert`.

## Aprobaciones
- Tarea: "OST-009 Linux".
- Usuario, 2026-12-04: "Hecho y aprobado".
  - apt: el usuario ejecutó en WSL la instalación de la lista de "Dependencias". `/var/log/apt/history.log` la registra (inicio 04:40:28, fin 04:40:44). Quedan instalados GCC 13.3.0, Clang 18.1.3, CMake 3.28.3, Ninja 1.11.1, protoc 3.21.12 y pkg-config 1.8.1.
  - Descarga de Qt 6.12.1 para Linux (~188 MB, a `~/Qt` en WSL): aprobada.
- Push: el usuario lo aprobó ("Sí, haz push"). Opus subió `6dfbddb` (con `90235a9`) a `worktree-next-fase1`.
- **Run real de Linux 47313797950** (`ubuntu-24.04`), en verde en 6m23s. Comprobado por Opus en el log:
  - los 3 jobs con `Cache not found`; cada uno descargó Qt con 4 `.7z: OK` de `sha256sum`;
  - solo `linux-release` guardó la caché (`Cache saved with key: qt-6.12.1-linux_gcc_64-2a97954c...`);
  - compiladores `GNU 13.3.0` (release y asan) y `Clang 18.1.3`;
  - `Found Protobuf ... "3.21.12"`, `Found libpcap, version 1.10.4` y `HAVE_IFLA_STATS64 - Success`;
  - `100% tests passed, 0 tests failed out of 18` en los tres jobs: release 4m40s, asan 5m54s, clang 6m20s;
  - sin `AddressSanitizer`, `runtime error`, `##[warning]` ni `##[error]`.
- **Run de Windows 47313797873**, en el mismo push: en verde en 7m13s. Fue el primero con las dos cachés restauradas (Qt y vcpkg). Dio los 5 avisos de la línea base y 18/18.
- Revisión de Opus, 2026-12-04, ronda 1: **PASS**.
  - Diff revisado: 9 archivos (142 inserciones, 33 borrados) y los 2 nuevos; todo dentro del alcance. Dos correcciones de C++ que pidió GCC:
    - `server/linuxport.cpp`: `QElapsedTimer` en lugar de `QTime::start()`/`elapsed()`, que Qt 6 eliminó;
    - `extra/modeltest/modeltest.cpp`: `Qt::BackgroundRole`/`Qt::ForegroundRole`, con los mismos valores (8 y 9) que los roles eliminados en Qt 6.
  - Logs comprobados por Opus:
    - ctest 18/18 en `linux-release`, `linux-clang-release`, `linux-asan` y `msvc-release` (también tras un build limpio);
    - los 18 `asan-tst_*.out`, sin `runtime error`, `AddressSanitizer` ni `SUMMARY:`;
    - `tst_timestamp` con 14 pasados y 3 `QSKIP` de Windows;
    - los únicos `error:` de los builds de Linux son los de la primera pasada (QTime, modeltest);
    - MSVC con los mismos 5 avisos (C4805, 2 x C4068, 2 x C4273).
  - Higiene, comprobada por Opus: `git diff --check` limpio; 0 CR y 0 bytes > 127 en lo tocado. `qt_review_lint.py` no da nada en las líneas cambiadas.
  - Corrección de Opus al cerrar: el comentario de protobuf de `CMakeLists.txt`. `dpkg -L libprotobuf-dev` muestra que Ubuntu solo instala `protobuf.pc` y `protobuf-lite.pc`, sin configuración CMake. Después, `cmake --preset linux-release` sigue dando `configure exit: 0`.
  - Nit sin corregir: la barra de progreso de `curl` en los logs de la CI.
  - Riesgos abiertos:
    - el primer run de `linux.yml` valida `apt-get`, la caché de `~/Qt`, el CMake del runner y ASan en el kernel del runner (`vm.mmap_rnd_bits`);
    - `msvc-debug` sin compilar, así que `extra/modeltest` con MSVC no está comprobado;
    - 41 avisos únicos de GCC/Clang sin corregir (`%d` con `qsizetype`, APIs obsoletas): candidatos a una tarea de limpieza.
