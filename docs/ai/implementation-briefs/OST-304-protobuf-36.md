# Brief de implementación — OST-304: protobuf 36.2 con vcpkg en Windows y en Linux

- **Plan:** `docs/superpowers/plans/2026-12-17-ostinato-next-fase-s3-protobuf-rpc.md`, tarea OST-304.
- **Riesgo (§34.7):** alto. Cambia la dependencia que lee y escribe las sesiones y el RPC, añade Abseil y utf8-range, y cambia el build de Linux y su CI.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase-s3`, rama `worktree-next-fase-s3`, base `f67b0a5` (OST-302).

## Objetivo
Ostinato compila con protobuf **7.36.2** (protobuf 36.2) de vcpkg en Windows y en Linux. Los mensajes generados, los stubs de `OstService` (con `cc_generic_services`), las sesiones y el RPC siguen igual. `tst_compatfixtures` pasa **sin regenerar ningún fixture**.

## Comportamiento actual (evidencia del scout y de Opus)
- **`CMakeLists.txt:11-18`:** en Windows, `find_package(protobuf CONFIG REQUIRED)`; en Linux, `find_package(Protobuf 3.21 REQUIRED)` (FindProtobuf, protobuf de apt).
- **Generación:** `common/CMakeLists.txt:117-124` y `:274-276` usan `protobuf_generate(... IMPORT_DIRS ... PROTOC_OUT_DIR ...)`. La función existe también en el modo CONFIG (`share/protobuf/protobuf-config.cmake:10`).
- **Enlace:** `ostproto` (`common/CMakeLists.txt:124`) y `pbrpc` (`rpc/CMakeLists.txt:19`) enlazan `protobuf::libprotobuf` como PUBLIC.
- **vcpkg:**
  - `vcpkg.json` hace override de `protobuf` 3.21.12#4;
  - `vcpkg-configuration.json` usa el registro git `https://github.com/microsoft/vcpkg`, con el baseline `1460b31…` (protobuf 6.33.4);
  - hoy se instalan dos triplets: `x64-windows` (host, de donde sale `protoc`) y `x64-windows-static-md`.
- **Presets** (`CMakePresets.json`):
  - `msvc-base` (`:6-21`) usa el toolchain de vcpkg, `VCPKG_TARGET_TRIPLET=x64-windows-static-md` y `VCPKG_INSTALLED_DIR=${sourceDir}/vcpkg_installed`;
  - `linux-base` (`:44-54`) no usa vcpkg.
- **C++20** (`CMakeLists.txt:7`). El port 7.36.2#1 corrige un error de enlace de C++20 (`fixed_address_empty_string`, commit `214e365` del registro).
- **Usos de la API que pueden romperse:**
  - typedefs: `using ::google::protobuf::uint8;` en `client/devicegroupmodel.cpp:219` y `client/streammodel.cpp:237`;
  - getters de descriptor (desde v30 devuelven `absl::string_view`) usados como `std::string`, con `.c_str()` o con `QString::fromStdString`: `common/pythonfileformat.cpp:93-109, 133-135, 158, 190, 203, 354, 472-474, 518`, `rpc/pbrpcchannel.cpp:180, 192, 204-205, 250-252, 380-381, 473-475`, `rpc/rpcconn.cpp:198-199, 421-423, 440-442`, `rpc/pbhelper.h:128-129`, `client/portgroup.cpp:325`;
  - `ByteSize()`: `common/nativefileformat.cpp:179, 291-292`, `rpc/pbrpcchannel.cpp:238`, `rpc/rpcconn.cpp:188, 268`;
  - `SerializeWithCachedSizesToArray`: `client/devicegroupmodel.cpp:240`, `client/streammodel.cpp:258`;
  - `Message::Reflection` como tipo anidado: `rpc/pbhelper.h:37, 124-125`;
  - `<google/protobuf/stubs/common.h>` y `ShutdownProtobufLibrary()`: `client/main.cpp:40, 136`, `server/drone_main.cpp:28, 169`;
  - Zero-copy: `rpc/pbqtio.h`, `rpc/pbrpcchannel.cpp:46, 101, 256`, `rpc/rpcconn.cpp:100, 103, 204, 278, 408`;
  - servicios genéricos: `rpc/pbrpccontroller.h:32, 65`, `rpc/pbrpcchannel.h:42, 132-136`, `rpc/rpcserver.h:43`, `server/myservice.*`, y unos 60 `NewCallback` en `client/portgroup.cpp`.

  En v36.2 siguen existiendo `service.h` (`Service`, `RpcController`, `RpcChannel`), `NewCallback` (`stubs/callback.h`) y `cc_generic_services` (Opus, en las fuentes de la etiqueta v36.2).
- **`DebugString()`:**
  - va a logs (`qDebug`) en `rpc/pbrpcchannel.cpp`, `rpc/rpcconn.cpp`, `client/portgroup.cpp:381` y `common/nativefileformat.cpp:151, 197, 425`;
  - va a textos de error que ve el usuario en `common/nativefileformat.cpp:230, 363-393`, `common/ossnfileformat.cpp:76` y `common/ostmfileformat.cpp:75`;
  - `rpc/rpctoken.h:138-155` hace una copia con el token tachado;
  - `tests/tst_rpctoken.cpp:136, 140` compara dos `DebugString()` del mismo proceso, no un texto fijo.
- **CI:**
  - `linux.yml:48-53` instala `protobuf-compiler libprotobuf-dev` de apt; la matriz tiene 3 presets y no hay caché de vcpkg;
  - `windows.yml:88-107` ya guarda la caché de binarios de vcpkg con la clave `hashFiles('vcpkg.json', 'vcpkg-configuration.json')`: **no cambia**.
- **SBOM:** `packaging/make_sbom.py:259-285` lee todos los `share/*/vcpkg.spdx.json` del triplet, sin lista fija. Abseil y utf8-range entrarán solos. `docs/next/sbom/ostinato.spdx.json` es la copia de referencia.
- **Licencias:** `docs/next/DEPENDENCIES.md:94` dice que el aviso BSD-3-Clause de protobuf **no se distribuye**. QuickJS-NG instala su licencia como `LICENSE-QuickJS-NG.txt` (`CMakeLists.txt:64-65`).
- **Baseline nuevo** (Opus, en la caché local del registro): `36aa8379e1e96109233eab8bf22024ca5588cfba`, del 2026-12-11. Es el último commit antes de `3955a02` ("[protobuf] Update to 37.0"). Trae protobuf 7.36.2#1, abseil 20260107.1#4, utf8-range 7.36.2#0, vcpkg-cmake 2026-11-09 y vcpkg-cmake-config 2026-07-21.
- **Advisories:** ninguno conocido afecta a protobuf C++ 36.2. CVE-2022-1941 se corrigió en 3.21.6 y CVE-2024-2410 (JSON) en 4.25. CVE-2026-0994 es solo de Python. Ostinato no usa JSON de protobuf.
- **Herramientas:**
  - el vcpkg de Visual Studio es la versión de herramienta 2026-07-27;
  - en WSL, vcpkg está clonado en `~/vcpkg` (`e2ed80c`), con la herramienta 2026-11-30. `zip` y `unzip` (paquetes de Ubuntu, sin `sudo`) están en `~/.local/opt/zipunzip/usr/bin`, que `s3-build-linux.sh` pone en el `PATH`. En la CI vienen con el runner.

## Comportamiento deseado
- **Las dos plataformas** usan el mismo protobuf de vcpkg (override 7.36.2#1, baseline `36aa837…`), encontrado con `find_package(protobuf CONFIG REQUIRED)`.
- **El build falla** si la versión no es la fijada.
- **El código** solo cambia lo que no compila, con el cambio mínimo y sin cambiar el comportamiento.
- **La distribución de Windows** lleva los avisos de protobuf, Abseil y utf8-range, y ninguna DLL nueva.

## Alcance permitido
- **Build:**
  - `vcpkg.json`: override `{"name": "protobuf", "version": "7.36.2", "port-version": 1}`;
  - `vcpkg-configuration.json`: baseline `36aa8379e1e96109233eab8bf22024ca5588cfba`;
  - `CMakeLists.txt:11-18`: `find_package(protobuf CONFIG REQUIRED)` en las dos plataformas, y después `if(NOT protobuf_VERSION VERSION_EQUAL 7.36.2) message(FATAL_ERROR ...)`. Si la config de protobuf da la versión con otro esquema (por ejemplo `36.2`), compara con lo que dé y dilo en el informe.
- **Licencias:** en el bloque de instalación de Windows (`CMakeLists.txt:63-65`), instalar `${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/{protobuf,abseil,utf8-range}/copyright` como `LICENSE-protobuf.txt`, `LICENSE-abseil.txt` y `LICENSE-utf8-range.txt`.
- **`CMakePresets.json`:**
  - `msvc-base`: `VCPKG_HOST_TRIPLET` = `x64-windows-static-md`. Así protobuf y Abseil se compilan una vez, no dos, y `protoc` sale del mismo triplet;
  - `linux-base`: `"toolchainFile": "$env{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake"`, `VCPKG_TARGET_TRIPLET=x64-linux` y `VCPKG_HOST_TRIPLET=x64-linux`;
  - **sin `VCPKG_INSTALLED_DIR` en Linux:** cada build de Linux tiene su `vcpkg_installed` dentro de su carpeta de build, y nunca toca el `${sourceDir}/vcpkg_installed` de Windows. El worktree se comparte por `/mnt/d`, y la base de datos de vcpkg de las dos plataformas no debe ser la misma.
- **Código:** solo lo que no compile o lo que pide la regla de `DebugString()`:
  - getter de descriptor (`absl::string_view`): `std::string(x->name())` donde haga falta un `std::string` o `.c_str()`; `QString::fromUtf8(sv.data(), qsizetype(sv.size()))` donde haga falta un `QString`;
  - typedefs que ya no existan: `using uint8 = std::uint8_t;` (con `<cstdint>`) en lugar de `using ::google::protobuf::uint8;`;
  - `ByteSize()` si ya no existe: `int(...ByteSizeLong())`, con los mismos límites y comprobaciones de hoy;
  - cualquier otro error: el cambio más pequeño que compile y haga lo mismo. Cada uno va al informe con el error del compilador.
- **Regla de `DebugString()`:** primero comprueba si el `DebugString()` de 36.2 da otro texto que `TextFormat::PrintToString()` (por ejemplo, un prefijo), con un test temporal o con `tst_rpctoken`.
  - Si lo da: los textos de error que ve el usuario (`nativefileformat.cpp:230, 363-393`, `ossnfileformat.cpp:76`, `ostmfileformat.cpp:75`) pasan a `TextFormat::PrintToString`, para que no cambien. Los logs (`qDebug`) y `rpctoken.h` se quedan como están.
  - Si no lo da: nada.
  - En los dos casos, el informe lo cuenta.
- **Medidas (G5):** en `tests/captureimporttool.cpp`, un subcomando `bench-session <streams> <runs>`.
  - Construye una sesión con 1 port group, 1 puerto y `<streams>` streams HexDump de 60 a 1514 bytes.
  - La guarda con `OssnFileFormat` en un `QTemporaryDir`.
  - La abre `<runs>` veces, y escribe `save_ms=<n>`, `open_ms=<n>` por cada apertura y `file_bytes=<n>`.
  - Va en el mismo commit. Se añade **antes** de cambiar protobuf, para medir con 3.21.12 y después con 36.2.
- **CI:**
  - `.github/workflows/linux.yml`: fuera `protobuf-compiler` y `libprotobuf-dev`; `VCPKG_ROOT` desde `$VCPKG_INSTALLATION_ROOT` (por `$GITHUB_ENV`);
  - caché de binarios de vcpkg como en `windows.yml`: `VCPKG_BINARY_SOURCES=clear;files,<runner.temp>/vcpkg-bincache,readwrite`, restore y save con el mismo `actions/cache` fijado por SHA que ya usa el workflow, clave `vcpkg-x64-linux-${{ hashFiles('vcpkg.json', 'vcpkg-configuration.json') }}` y `restore-keys: vcpkg-x64-linux-`;
  - `windows.yml` no cambia.
- **SBOM:** `packaging/make_sbom.py` solo si no saca Abseil o utf8-range, o si falla. Regenerar `docs/next/sbom/ostinato.spdx.json` como se hizo la última vez (OST-106: mismas etiquetas de versión y de commit que la copia actual). En el diff solo deben cambiar los paquetes de vcpkg y los tres archivos de licencia nuevos.
- **Documentos:**
  - `CLAUDE.md`: el comentario de `cmake --preset msvc-release`, la nota de vcpkg de la CI, la sección de Linux (paquetes de apt sin protobuf, más `zip unzip`, vcpkg con `VCPKG_ROOT`), la fila de protobuf de la tabla de toolchain y el gotcha "protobuf stays at 3.21.12";
  - `README.md:47, 63, 74`;
  - `.claude/skills/ostinato-build-windows/SKILL.md:83` (la fila de la tabla de fallos de protobuf);
  - `docs/next/DEPENDENCIES.md`: la versión de protoc (`:50`); la lista de apt (`:79`, con su referencia corregida a `linux.yml`); la fila de protobuf de `:94`, que pasa a resuelta; filas de Abseil (Apache-2.0) y utf8-range;
  - `docs/next/ADR-0002-stack.md:13, 35-36` (protobuf 36.2 adoptado en OST-304);
  - `docs/next/SOURCE_PROVENANCE.md:65`.
  - `IMPORT_COMPATIBILITY_REPORT.md:206` es un informe con fecha: no cambia.

## Fuera de alcance
- Los `.proto`: ni un campo, ni una opción.
- El RPC (OST-301 y OST-303a), las sesiones y los formatos: no cambian su comportamiento.
- Regenerar `tests/compat/`: si un fixture no pasa, BLOCKED y me lo dices. No se toca.
- protobuf 7.37.0, Editions, el despacho por descriptor.
- Cambiar los `qDebug` con `DebugString()`.
- Los demás huecos de licencias de `DEPENDENCIES.md` (Qt, qhexedit2, MSVC...).

## Interfaces y compatibilidad
- **C++/Qt/API:** sin cambios públicos. `OstProto::*` y `OstService` se generan igual.
- **Protobuf:** de 3.21.12 a 7.36.2, el mismo esquema proto2.
- **Sesiones y PCAP:** `tst_compatfixtures` (122 casos) sin regenerar; `git status tests/compat` limpio al final.
- **Windows:** `msvc-release` y `msvc-debug`. La primera configuración compila Abseil y protobuf con vcpkg y tarda; ejecútala en segundo plano.
- **Linux (WSL):** `linux-release`, `linux-clang-release` y `linux-asan` con `VCPKG_ROOT=$HOME/vcpkg`.
- **Compatibilidad hacia atrás:** un drone o una GUI de 1.3.0 hablan con los nuevos porque los marcos son los mismos (`rpcFramesReencodeIdentical`).

## Dependencias y licencia
- **Cambia:** protobuf, de 3.21.12#4 a 7.36.2#1 (BSD-3-Clause).
- **Nuevas:** Abseil 20260107.1#4 (Apache-2.0) y utf8-range 7.36.2 (licencia según su `copyright`, en el informe), las dos estáticas.
- **Origen:** el registro git de vcpkg en el baseline `36aa837…`; las fuentes las baja vcpkg de GitHub.
- **Aprobación:** el usuario aprobó el plan de S3 con "Sí, apruebo" (puntos 2 y 3: la dependencia, el baseline nuevo, vcpkg en WSL y la CI de Linux con vcpkg). Este brief se le enseña antes de empezar (punto 5).

## Tests
- **Rojo:** con `vcpkg.json`, `vcpkg-configuration.json`, `CMakeLists.txt` y los presets cambiados, el build de `msvc-release` falla. La lista exacta de errores (archivo:línea y mensaje) va al informe.
  - Si el vcpkg de Visual Studio no puede con el baseline (error de la herramienta, no del código), para y avísame: no cambies de vcpkg por tu cuenta.
- **Unitarios:** ningún test nuevo, salvo el temporal de `DebugString()`, que no se commitea.
- **Regresión:** ctest **44/44** en `msvc-release`, `msvc-debug`, `linux-release`, `linux-clang-release` y `linux-asan`:
  - `tst_compatfixtures` con `Totals: 122 passed, 0 failed` en las cinco;
  - sin avisos nuevos del compilador en el código del repo (compara con los logs de la línea base, `out/baseline-*` y `out/ost302e-*`);
  - en `linux-asan`, sin `runtime error` ni `ERROR: AddressSanitizer`.
- **Windows:** `s3-build-win.ps1 -Preset msvc-release` y `-Preset msvc-debug`.
- **Linux:** `s3-build-linux.sh <preset>`, que ya exporta `VCPKG_ROOT=$HOME/vcpkg`. `~/vcpkg/vcpkg version` ya funciona (2026-11-30).
- **Medidas (G5):** en `msvc-release`, `captureimporttool bench-session 10000 3`, antes (3.21.12) y después (36.2). También el tamaño de `ostinato.exe` y de `drone.exe` antes y después, y la mediana de cada medida.
- **Distribución:**
  - `cmake --install out/build/msvc-release --prefix out/release-dist/s3-check` (carpeta nueva);
  - `powershell -NoProfile -File .claude/skills/ostinato-build-windows/scripts/dist-test.ps1` con la distribución de `s3-check`, con código 0 (mira cómo recibe la carpeta);
  - `dumpbin /dependents` de `bin/ostinato.exe` y `bin/drone.exe` sin DLL nuevas frente a la línea base;
  - `LICENSE-protobuf.txt`, `LICENSE-abseil.txt` y `LICENSE-utf8-range.txt` junto a `COPYING`;
  - `python packaging/make_sbom.py out/release-dist/s3-check 1.3.0-custom.dev <commit> out/release-dist/s3.spdx.json --qt-prefix C:/Qt/6.12.1/msvc2022_64 --vcpkg-installed vcpkg_installed/x64-windows-static-md` con código 0, y protobuf `7.36.2#1`, abseil y utf8-range en el JSON.
- **CI:** el YAML se valida en el push, que necesita aprobación. Antes de eso, el informe muestra el diff de `linux.yml` y dice qué no se pudo probar.

## Criterios de aceptación
- [ ] Rojo documentado; verde 44/44 en las cinco configuraciones; `tst_compatfixtures` 122/122 sin regenerar.
- [ ] `git status tests/compat` sin cambios; `git diff` sin `.proto`.
- [ ] El `FATAL_ERROR` de versión probado una vez a mano (con otra versión pedida en la comprobación, sin dejarlo así) y su salida en el informe.
- [ ] Sin DLL nuevas; los tres avisos instalados; SBOM con los tres paquetes.
- [ ] Medidas de G5, antes y después, con los datos brutos y las medianas.
- [ ] Documentos al día. Ninguna ruta personal en los archivos.
- [ ] No se modificó ningún archivo fuera del alcance.
- [ ] Comandos de test exactos y resultados reales en el informe.

## Riesgos y rollback
- **36.2 rompe la compilación en más sitios de los vistos:** cambios mecánicos, con cada error en el informe.
- **La serialización da otros bytes:** `tst_compatfixtures` lo detecta. BLOCKED: no regeneres; avísame con los casos que fallan y lo que dice `MessageDifferencer`.
- **El vcpkg de Visual Studio es viejo para el baseline:** BLOCKED y avísame.
- **El vcpkg del runner `windows-2022`** solo se ve en la CI tras el push.
- **`linux-asan` y `linux-clang-release` con bibliotecas de vcpkg compiladas con GCC y sin instrumentar:** si hay falsos positivos de ASan en código de protobuf o de Abseil, BLOCKED con el log; no añadas supresiones.
- **El primer build de vcpkg es largo** (Abseil y protobuf, en Windows y en Linux): se ejecuta en segundo plano, y luego tira de la caché de binarios.
- **Rollback:** revertir el commit. `vcpkg_installed/` y `out/` están en `.gitignore`; vcpkg reinstala 3.21.12 con el baseline viejo.

## Aprobaciones
- Revisión de Opus: pendiente.
- Aprobación del usuario: aprobada ("Sí, apruebo", 2026-12-17), con las tres decisiones nuevas: los avisos de licencia, `VCPKG_HOST_TRIPLET` y `bench-session`.
