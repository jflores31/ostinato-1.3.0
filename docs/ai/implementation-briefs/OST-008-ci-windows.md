# Brief de implementación — OST-008: CI de Windows en GitHub Actions

- **Plan:** Ostinato Next Plan Maestro, Fase 1, Tarea 8 (§8, §32.4: gates G2 y G3 en la CI).
- **Riesgo (§34.7):** medio. No cambia el producto, pero añade descargas en la CI y su ejecución exige un push. Sin dependencias nuevas del proyecto.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `8c924fe`.

## Objetivo
Cada push y cada pull request a `main` ejecutan en GitHub Actions, sobre `windows-2022`:
- el configure con un preset propio, `ci-windows`;
- el build de Release;
- `ctest`, con los 18 tests en verde.

Qt 6.12.1 y el Npcap SDK 1.17 se descargan con hashes SHA-256 fijados en el repo. Las acciones de GitHub van fijadas por SHA de commit.

## Comportamiento actual (evidencia del scout y de Opus)
- **No hay CI.** `.github/` solo tiene archivos de upstream (`CODE_OF_CONDUCT.md`, `CONTRIBUTING.md`, `FUNDING.yml`) y no existe `workflows/`. `CLAUDE.md:153` dice que `.github/` es de upstream.
- **Presets:**
  - `CMakePresets.json:5-21` `msvc-base`: Ninja, `toolchainFile` `$env{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake`, triplet `x64-windows-static-md`, `VCPKG_INSTALLED_DIR ${sourceDir}/vcpkg_installed`, `CMAKE_PREFIX_PATH C:/Qt/6.12.1/msvc2022_64` (`:17`) y `NPCAP_SDK_DIR D:/SDK/npcap-sdk` (`:18`).
  - `msvc-release` hereda de `msvc-base` (`:28-33`). Hay presets de build y de test con `outputOnFailure` (`:35-42`).
- **vcpkg:**
  - `vcpkg.json` fija protobuf 3.21.12, port-version 4.
  - `vcpkg-configuration.json` usa un registro git con baseline `1460b31b08c42cc2e9ac2c79f45ec8707e2675e2`, así que el runner necesita acceso a github.com.
- **Configure:**
  - `CMakeLists.txt:1` pide CMake 3.25.
  - `CMakeLists.txt:10` `find_package(Qt6 6.12 REQUIRED COMPONENTS Core Gui Widgets Network Xml Svg Qml Test)`.
  - `server/CMakeLists.txt:7-12` busca `pcap.h` en `Include/` y `wpcap.lib`/`Packet.lib` en `Lib/x64/` con `REQUIRED`.
  - No se usan Python, `execute_process` ni Qt Tools (Designer, UiTools, Linguist).
  - `qt6_generate_deploy_script` (`CMakeLists.txt:53-67`) solo actúa en `cmake --install`. windeployqt está en qtbase (`Qt6CoreTools`).
- **Salida:** `qt_standard_project_setup()` (`CMakeLists.txt:14`) fija `CMAKE_RUNTIME_OUTPUT_DIRECTORY` en Windows (`Qt6CoreMacros.cmake:3751-3752`). Los ejecutables, `themes/` y `fonts/` quedan juntos en el directorio de build; lo confirma `out/build/msvc-release/`.
- **Tests:**
  - `tests/CMakeLists.txt:4-12` `ost_add_test`: `add_test` sin `WORKING_DIRECTORY`, con `ENVIRONMENT_MODIFICATION PATH=path_list_prepend:${QT6_INSTALL_PREFIX}/bin`. ctest pone las DLL de Qt en el `PATH` él solo.
  - Los tests con widgets fijan `QT_QPA_PLATFORM=offscreen` en su `main()`.
  - Ningún test usa red, sockets, procesos ni el registro (`tst_thememanager` usa un ini temporal).
  - `tst_droneparams` (`tests/CMakeLists.txt:106-112`) enlaza `npcap`, que tiene `/DELAYLOAD:wpcap.dll /DELAYLOAD:Packet.dll` (`server/CMakeLists.txt:14-19`), y no llama a pcap salvo con `-v`, que ningún test pasa. Debería arrancar sin el runtime de Npcap. Se comprueba en el run real.
- **Runner `windows-2022`** (README de `actions/runner-images`, imagen 20261123): VS Enterprise 2022 17.14 (MSVC 14.44), Windows SDK 10.0.26100, CMake 3.31.6, Ninja 1.13.2, 7-Zip 26.06, Python 3.12, PowerShell 7 y vcpkg en `C:\vcpkg` (`VCPKG_INSTALLATION_ROOT`).
  - Se elige `windows-2022` y no `windows-2025`, porque esta última etiqueta está cambiando de imagen (VS 2026 y después 2027; aviso de `actions/runner-images` #15373).
  - El kit `msvc2022_64` de Qt está compilado con MSVC 2022.
- **Qt:** aqtinstall 3.3.0 (la última versión publicada) no instala Qt 6.11 ni posteriores, y `jurplel/install-qt-action` 4.5.0 depende de él. El usuario eligió un **script propio con hashes**.
  - `download.qt.io` sirve `.sha1` y `.sha256` junto a cada archivo, sin redirección. Los SHA-1 coinciden con los de la instalación local verificada (`install-qt6121.log`).
  - Archivos de `.../qt6_6121/qt6_6121_msvc2022_64/qt.qt6.6121.win64_msvc2022_64/` que hacen falta (Core, Gui, Widgets, Network, Xml, Test y windeployqt en qtbase; Svg en qtsvg; Qml en qtdeclarative):

    | Módulo | Archivo | Bytes | SHA-256 |
    |---|---|---|---|
    | qtbase | `6.12.1-0-202611180427qtbase-Windows-Windows_11_24H2-MSVC2022-Windows-Windows_11_24H2-X86_64.7z` | 40457937 | `7e96dac9569f350c4e328be9f4a53ed18175ebfeec3e997cdd16832582ceb71e` |
    | qtsvg | `6.12.1-0-202611180427qtsvg-Windows-Windows_11_24H2-MSVC2022-Windows-Windows_11_24H2-X86_64.7z` | 690396 | `a45551f4e5876ad1b2cd8d969967f78f5040f3c31cf9991892a3da130b8ee739` |
    | qtdeclarative | `6.12.1-0-202611180427qtdeclarative-Windows-Windows_11_24H2-MSVC2022-Windows-Windows_11_24H2-X86_64.7z` | 199640564 | `00e0c3b59893fdb19379a50d695a795ba0264c5038c99b6f291f5b42752ebbe1` |

- **Npcap SDK 1.17:** `https://npcap.com/dist/npcap-sdk-1.17.zip`, 399920 bytes, SHA-256 `ab7e1a6cb8d07427e0071ec11be380bd9d2bb19ae6ab3f5ede0698c301638258`.
  - npcap.com no publica checksums. Opus descargó el zip una vez, con la aprobación del usuario.
  - `diff -r` contra `D:\SDK\npcap-sdk` no da ninguna diferencia, así que es el mismo SDK que usa el build local.
- **Acciones,** con la última versión y su SHA (`gh api repos/<acción>/commits/<tag>`); las tres usan `node24`:
  - `actions/checkout` v7.0.1 `3d3c42e5aac5ba805825da76410c181273ba90b1`;
  - `actions/cache` v6.1.0 `55cc8345863c7cc4c66a329aec7e433d2d1c52a9`;
  - `actions/upload-artifact` v7.0.2 `cf430e030ddbb5b0abf93d22962f4752f3646cd9`.

  No se usa `ilammy/msvc-dev-cmd`: su última versión es de 2024 y usa node20. El entorno de MSVC se carga con `vswhere` y `Enter-VsDevShell`, que vienen con Visual Studio.

## Comportamiento deseado
1. **`CMakePresets.json`:** se añade, sin tocar los presets existentes:
   - un configure preset `ci-windows`:
     - `inherits: "msvc-release"`;
     - `displayName` "CI (GitHub Actions) x64 Release";
     - `description`: Qt y el Npcap SDK salen de las variables de entorno `QT_ROOT_DIR` y `NPCAP_SDK_DIR`;
     - `cacheVariables` `CMAKE_PREFIX_PATH: "$env{QT_ROOT_DIR}"` y `NPCAP_SDK_DIR: "$env{NPCAP_SDK_DIR}"`;
   - un build preset `ci-windows`;
   - un test preset `ci-windows` con `"output": { "outputOnFailure": true }` y `"execution": { "noTestsAction": "error", "timeout": 120 }`.

   El `binaryDir` heredado da `out/build/ci-windows`.
2. **`.github/scripts/enter-vsdevshell.ps1`** (se ejecuta con dot-source):
   - busca Visual Studio con `& "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`;
   - falla con un mensaje claro si no lo encuentra;
   - importa `Common7\Tools\Microsoft.VisualStudio.DevShell.dll` y llama a `Enter-VsDevShell -VsInstallPath <ruta> -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64'`;
   - comprueba que `cl` está en el `PATH`;
   - comprueba que `VCPKG_ROOT` existe y contiene `scripts\buildsystems\vcpkg.cmake`, y escribe la ruta con `Write-Host`. Si no, falla con un mensaje que nombra el componente `Microsoft.VisualStudio.Component.Vcpkg`.

   Se usa el vcpkg que trae Visual Studio, como en local: `vsdevcmd\ext\vcpkg.bat` llama a `VC\vcpkg\vcpkg-init.cmd`, que fija `VCPKG_ROOT` aunque ya tuviera valor. Comprobado en local con las Build Tools 2026. El runner `windows-2022` tiene ese componente (`Microsoft.VisualStudio.Component.Vcpkg 17.14.36510.44`, según el README de la imagen). Ese vcpkg es de solo lectura (`vcpkg-bundle.json`: `"readonly": true`) y compila en `<VCPKG_INSTALLED_DIR>\vcpkg\blds`, es decir, en `vcpkg_installed/vcpkg/blds` dentro del workspace.
3. **`.github/scripts/install-qt.ps1`**, con el parámetro obligatorio `-Root`:
   - `$ErrorActionPreference = 'Stop'`, `Set-StrictMode -Version Latest` y `$ProgressPreference = 'SilentlyContinue'`;
   - la URL base y la tabla de los 3 archivos con su SHA-256, fijadas en el script. La URL base exacta es `https://download.qt.io/online/qtsdkrepository/windows_x86/desktop/qt6_6121/qt6_6121_msvc2022_64/qt.qt6.6121.win64_msvc2022_64/`: es **`windows_x86`**, el nombre histórico del host Windows, porque `windows_x64` da 404;
   - destino `<Root>\6.12.1\msvc2022_64`; si ya existe, falla sin sobrescribir;
   - descarga cada archivo a una carpeta temporal nueva y vacía (`Invoke-WebRequest -MaximumRetryCount 3 -RetryIntervalSec 10`);
   - calcula el SHA-256 con `Get-FileHash` y, si no coincide, falla con el nombre del archivo, el hash esperado y el obtenido, **antes de extraer nada**;
   - extrae con `7z x -y -o<destino>`, comprobando `$LASTEXITCODE`;
   - escribe `bin\qt.conf` con `[Paths]` y `Prefix=..`, en ASCII y LF, como la instalación local;
   - comprueba que existen `lib\cmake\Qt6\Qt6Config.cmake`, `bin\Qt6Core.dll` y `plugins\platforms\qoffscreen.dll`;
   - borra la carpeta temporal.
4. **`.github/scripts/install-npcap-sdk.ps1`**, con el parámetro obligatorio `-Destination`:
   - el mismo patrón: URL y SHA-256 fijados, carpeta temporal, verificación antes de extraer y fallo claro;
   - `Expand-Archive` al destino;
   - comprueba que existen `Include\pcap.h`, `Lib\x64\wpcap.lib` y `Lib\x64\Packet.lib`.
5. **`.github/workflows/windows.yml`:**
   - **`name: Windows`.**
   - **Disparadores:**
     - `push` a cualquier rama;
     - `pull_request` hacia `main`;
     - `workflow_dispatch`;
     - en `push` y `pull_request`, `paths-ignore: ['**/*.md', 'docs/**']`.
   - **Permisos y concurrencia:**
     - `permissions: contents: read`;
     - `concurrency` con `group: ${{ github.workflow }}-${{ github.ref }}` y `cancel-in-progress: true`.
   - **Job `build-test`:** `runs-on: windows-2022`, `timeout-minutes: 90` y `defaults.run.shell: pwsh`.
   - **Pasos:**
     1. Checkout con `persist-credentials: false`.
     2. Variables en `$env:GITHUB_ENV`, con `/` en las rutas que van a CMake:
        - `QT_ROOT_DIR` = `<RUNNER_TEMP>/Qt/6.12.1/msvc2022_64`;
        - `NPCAP_SDK_DIR` = `<RUNNER_TEMP>/npcap-sdk`;
        - `VCPKG_BINARY_SOURCES` = `clear;files,<RUNNER_TEMP>\vcpkg-bincache,readwrite`, y se crea esa carpeta.
     3. `actions/cache/restore` (mismo SHA que `actions/cache`) de `${{ runner.temp }}/Qt`, con clave `qt-6.12.1-msvc2022_64-${{ hashFiles('.github/scripts/install-qt.ps1') }}`.
     4. Si no hubo acierto (`steps.<id>.outputs.cache-hit != 'true'`), dos pasos seguidos:
        - `install-qt.ps1 -Root "$env:RUNNER_TEMP\Qt"`;
        - `actions/cache/save` de la misma ruta, con `key: ${{ steps.<id>.outputs.cache-primary-key }}` y la misma condición.

        Así Qt queda en caché aunque después fallen el build o los tests.
     5. `install-npcap-sdk.ps1 -Destination $env:NPCAP_SDK_DIR`.
     6. `actions/cache/restore` de `${{ runner.temp }}/vcpkg-bincache`, con clave `vcpkg-x64-windows-static-md-${{ hashFiles('vcpkg.json', 'vcpkg-configuration.json') }}` y `restore-keys: vcpkg-x64-windows-static-md-`.
     7. Configure: dot-source de `enter-vsdevshell.ps1` y `cmake --preset ci-windows`. Justo después, si no hubo acierto exacto (`cache-hit != 'true'` del paso 6), `actions/cache/save` de la caché binaria con `key: ${{ steps.<id>.outputs.cache-primary-key }}`.
        - Va inmediatamente después del configure, que es cuando vcpkg compila protobuf.
        - Sin `always()`: si el configure falla, no se guarda una caché vacía con la clave definitiva.
     8. Build: dot-source de `enter-vsdevshell.ps1` y `cmake --build --preset ci-windows`.
     9. Test: `ctest --preset ci-windows`.
     10. Con `if: failure()`, `actions/upload-artifact` de `out/build/ci-windows/Testing/Temporary/LastTest.log`, `out/build/ci-windows/vcpkg-manifest-install.log` y `vcpkg_installed/vcpkg/blds/**/*.log`, con `if-no-files-found: ignore` y `retention-days: 7`.
   - **Acciones** con `uses: <acción>@<SHA completo> # vX.Y.Z`, con los SHA de arriba.
   - **Sin secretos,** sin `pull_request_target` y sin escritura en el repo.
6. **Documentación** (solo estas líneas, en inglés como el resto):
   - `CLAUDE.md`, sección "Build, test, package": un párrafo corto. Dice qué hace `.github/workflows/windows.yml` (configure, build y ctest en `windows-2022` con el preset `ci-windows`) y de dónde salen Qt y el Npcap SDK (los scripts de `.github/scripts/`, con SHA-256 fijados; caché de Qt y de los binarios de vcpkg). Ronda 3: una frase más, que diga que vcpkg es el de Visual Studio, como en local (`Enter-VsDevShell` fija `VCPKG_ROOT`), y que sus logs de compilación quedan en `vcpkg_installed/vcpkg/blds`.
   - `CLAUDE.md:153`: se reescribe la línea de los Gotchas para decir que `CONTRIBUTING.md`, `CODE_OF_CONDUCT.md` y `FUNDING.yml` son de upstream, y que `workflows/` y `scripts/` son de este repo.
   - `CLAUDE.md`, "Project structure": la línea `.github/workflows/, .github/scripts/  Windows CI (GitHub Actions) and its download scripts`.
   - `README.md:42`: "13 Qt Test executables" pasa a "18 Qt Test executables run by CTest, locally and in GitHub Actions on Windows". Hoy hay 18 `ost_add_test`.

## Alcance permitido
- Crear `.github/workflows/windows.yml`, `.github/scripts/enter-vsdevshell.ps1`, `.github/scripts/install-qt.ps1` y `.github/scripts/install-npcap-sdk.ps1`.
- `CMakePresets.json`: solo los tres presets nuevos.
- `CLAUDE.md` y `README.md`: solo las líneas del punto 6.
- **Cabeceras:** los scripts y el workflow empiezan con un comentario de 2 a 4 líneas sobre qué hacen, como `packaging/make_release.py`. No llevan el bloque GPL de los fuentes C++.
- Codificación: ASCII y LF en todos los archivos tocados.

## Fuera de alcance
- **Push y ejecución del workflow:** el push lo hace Opus solo con la aprobación explícita del usuario.
- Los presets existentes (`msvc-base`, `msvc-debug`, `msvc-release`), `vcpkg.json`, `vcpkg-configuration.json` y los `CMakeLists.txt`.
- Build de Debug, `cmake --install`, empaquetado, releases, artefactos binarios, firma y SBOM (Tarea 10).
- Linux, sanitizers y Clang (Tarea 9). La plantilla de PR y los badges del README (Tarea 10).
- `install-qt-action`, aqtinstall, `ilammy/msvc-dev-cmd` y cualquier acción de terceros que no esté en la lista.
- **Descargas locales.** El implementer no descarga Qt ni el Npcap SDK: los scripts de descarga se prueban en el run real. Para probar el preset en local se usan el Qt de `C:\Qt\6.12.1\msvc2022_64` y el SDK ya verificado de `D:\SDK\npcap-sdk`.
- Instalar herramientas (actionlint, PSScriptAnalyzer, PyYAML): no se instala nada.
- El checkout de `main` y sus cambios locales del About.

## Interfaces y compatibilidad
- **C++/Qt/API:** sin cambios.
- **CMake:**
  - presets nuevos que heredan de `msvc-release`;
  - `ci-windows` necesita las variables de entorno `QT_ROOT_DIR` y `NPCAP_SDK_DIR`, más un entorno de MSVC x64 con el vcpkg de Visual Studio (`VCPKG_ROOT`, que fija `Enter-VsDevShell`).
- **Protobuf:** sin cambios, 3.21.12 desde vcpkg con el mismo baseline.
- **Windows:**
  - en la CI, MSVC 14.44 (VS 2022 17.14);
  - en local, MSVC 14.51.

  Es un segundo compilador: si la CI encuentra un error que en local no aparece, se reporta, no se esconde.
- **Linux:** no aplica (Tarea 9).
- **Compatibilidad hacia atrás:** total. El build local no cambia.

## Dependencias y licencia
- **Dependencias del proyecto:** ninguna nueva.
- **En la CI se descargan:**
  - Qt 6.12.1, con licencia LGPL-3.0 y otras, desde download.qt.io;
  - el Npcap SDK 1.17 desde npcap.com.

  Las dos son las mismas que usa el build local, y ninguna se redistribuye: la CI no publica binarios.
- **Acciones de GitHub:** de la organización `actions` (MIT).
- **Aprobación:**
  - la tarea, el método de instalación de Qt y la descarga local del SDK están aprobados por el usuario;
  - el push, no.

## Tests
No hay test unitario: la tarea añade infraestructura. La verificación es el preset en local más el run real.

Comandos desde el worktree, en PowerShell 7 si está disponible (`pwsh`); si no, en Windows PowerShell 5.1, anotándolo.
1. **Sintaxis de los scripts:** `[System.Management.Automation.Language.Parser]::ParseFile(<script>, [ref]$null, [ref]$errores)` sin errores, en los tres `.ps1`.
2. **`enter-vsdevshell.ps1` en local:** en un proceso nuevo, dot-source del script y después `Get-Command cl` y `cl 2>&1 | Select-Object -First 1`. Debe encontrar las VS Build Tools 2026 de este PC con `vswhere -products *`. Pegar la salida.
3. **Preset en local:**
   - `$env:QT_ROOT_DIR = 'C:/Qt/6.12.1/msvc2022_64'`, `$env:NPCAP_SDK_DIR = 'D:/SDK/npcap-sdk'`, y `VCPKG_ROOT` el de la developer shell (`<VS>\VC\vcpkg`, como `.claude/skills/ostinato-build-windows/scripts/devshell.ps1`).
   - Dot-source de `.github/scripts/enter-vsdevshell.ps1`.
   - `cmake --preset ci-windows *> <scratchpad>\ost008\configure.log`.
   - `cmake --build --preset ci-windows *> <scratchpad>\ost008\build.log`: build completo y nuevo en `out/build/ci-windows`, sin `error C`, `error LNK` ni `FAILED`, con los 5 avisos de la línea base.
   - `ctest --preset ci-windows *> <scratchpad>\ost008\ctest.log`: 18/18.
4. **Workflow:** comprobar a mano, y pegar en el informe:
   - las 3 líneas `uses:` con su SHA completo;
   - que no hay `${{ }}` dentro de scripts de `run:` con datos que controle un tercero (títulos de PR, nombres de rama);
   - que la clave de caché de Qt incluye el hash del script.

   Si `python -I -c "import yaml"` funciona, cargar el YAML con `yaml.safe_load`. Si no, decirlo.
5. **Higiene:**
   - `git diff --check` limpio;
   - LF y ASCII en todos los archivos tocados (`tr -cd '\r' < f | wc -c` debe dar 0, y `grep -nP '[^\x00-\x7F]'` vacío);
   - `git status --short`: solo los 4 archivos nuevos y los 3 modificados.
6. **Run real:** lo hace Opus después del commit y del push aprobado (`gh run watch`). No forma parte del trabajo del implementer.

- Windows: los pasos 1 a 5.
- Linux: no aplica.
- Fixtures: ninguno. Sin red en local, salvo lo que vcpkg ya tenga en caché.

## Criterios de aceptación
- [ ] `ci-windows` (configure, build y test) existe, hereda de `msvc-release` y toma Qt y el Npcap SDK de `QT_ROOT_DIR` y `NPCAP_SDK_DIR`.
- [ ] En local: configure, build completo en `out/build/ci-windows` sin errores y con los 5 avisos de la línea base, y `ctest --preset ci-windows` 18/18, con salidas reales.
- [ ] `enter-vsdevshell.ps1` funciona en local, con la evidencia del paso 2.
- [ ] Los scripts de descarga fijan URL y SHA-256 (los 3 de Qt y el del SDK, idénticos a la tabla del brief) y verifican antes de extraer. No se ejecutaron en local.
- [ ] El workflow cumple el punto 5: acciones por SHA, `contents: read`, sin secretos, cachés con las claves indicadas, `windows-2022` y artefactos de logs solo si falla.
- [ ] La documentación cambia solo en las líneas del punto 6.
- [ ] Ningún archivo fuera del alcance. ASCII y LF.
- [ ] El informe incluye los comandos exactos, las salidas reales y lo que no se ejecutó.
- [ ] Sin commit ni push: los hace Opus.

## Riesgos y rollback
- **El runner no tiene lo que dice su README** (7z, vswhere, el componente vcpkg de VS). El run falla en el paso correspondiente con un mensaje claro. Se corrige en otra ronda.
- **Errores de MSVC 14.44 que MSVC 14.51 no da** (C++20, `/permissive-`). Se reportan, y se corrigen en una ronda aparte, sin cambiar el comportamiento.
- **`tst_droneparams` no arranca sin el runtime de Npcap.** Lo dirá el run. La corrección (delay-load o separar el test) sería otra ronda.
- **Qt retira o cambia los archivos de `download.qt.io`.** La descarga falla con un 404 o por el hash, nunca en silencio. Se actualiza la tabla.
- **El primer run tarda** (protobuf se compila con vcpkg y Qt ocupa unos 241 MB). Las cachés lo amortizan; el límite es de 90 minutos.
- **Caché envenenada:** las cachés de un PR desde un fork no se comparten con `main`, y Qt se verifica por hash antes de guardarlo en caché.
- **Rollback:**
  - antes del commit: borrar `.github/workflows/` y `.github/scripts/`, y `git restore CMakePresets.json CLAUDE.md README.md`;
  - después: `git revert <commit>`;
  - si ya se hizo push: `git revert` y push, o desactivar el workflow en GitHub (`gh workflow disable Windows`).

## Aprobaciones
- **Revisión de Opus, ronda 1: FAIL.**
  - `install-qt.ps1:13` usaba la URL base `.../qtsdkrepository/windows_x64/...`. Con `curl` da 404, tanto en el `.sha256` como en el archivo. La correcta es `windows_x86`: `.sha256` con HTTP 200 y el archivo con un 302 a un mirror. El brief la abreviaba con `...`; ya está escrita entera en el punto 3.
  - Las cachés pasan a `actions/cache/restore` y `actions/cache/save` (puntos 5.3, 5.4 y 5.7). Con `actions/cache`, el guardado solo ocurre si todo el job termina bien, y cada reintento tras un fallo volvería a descargar Qt y a compilar protobuf.
  - El resto pasa la revisión:
    - preset `ci-windows` en local: configure, build de 374 pasos con los 5 avisos de la línea base, ctest 18/18;
    - hashes y SHA idénticos a los del brief;
    - `enter-vsdevshell.ps1` con `try`/`finally` para `$ErrorActionPreference`;
    - comprobaciones de `$LASTEXITCODE` en los `run:`;
    - documentación conforme al punto 6.
- **Revisión de Opus, ronda 2: FAIL.**
  - Las dos correcciones de la ronda 1 están bien:
    - URL `windows_x86`;
    - `restore`/`save` con los ids `restore-qt` y `restore-vcpkg`, las condiciones `cache-hit != 'true'` y `cache-primary-key`;
    - el guardado de vcpkg justo después del configure y sin `always()`.
  - Hallazgo nuevo, que la ronda 1 no detectó:
    - `Enter-VsDevShell` sobrescribe `VCPKG_ROOT` con el vcpkg de VS. Comprobado en local: con `VCPKG_ROOT=C:\vcpkg-ci-test`, tras el script vale `...\BuildTools\VC\vcpkg`. El runner tiene el componente, así que la línea `VCPKG_ROOT=$env:VCPKG_INSTALLATION_ROOT` no tenía efecto.
    - "Upload logs" apuntaba a `${{ env.VCPKG_ROOT }}/buildtrees` = `C:\vcpkg\buildtrees`. Esa carpeta no es la que usa el vcpkg de VS, y está en otra unidad que el workspace (`D:\a\...`). `upload-artifact` calcula la raíz común de las rutas y exige que cada archivo cuelgue de ella; con C: y D: no hay raíz común, el paso falla y no se sube ningún log, ni `LastTest.log`.
  - Corrección (puntos 2, 5.2 y 5.10): quitar `VCPKG_ROOT` de `GITHUB_ENV`, subir `vcpkg_installed/vcpkg/blds/**/*.log` y comprobar `VCPKG_ROOT` en `enter-vsdevshell.ps1`.
- **Revisión de Opus, ronda 3: PASS.**
  - `windows.yml`:
    - sin `VCPKG_ROOT` en `GITHUB_ENV`;
    - "Upload logs" sube `vcpkg_installed/vcpkg/blds/**/*.log`, y las tres rutas cuelgan del workspace.
  - `enter-vsdevshell.ps1` comprueba `VCPKG_ROOT` dentro del `try`, con un mensaje que nombra `Microsoft.VisualStudio.Component.Vcpkg`. En local, con `VCPKG_ROOT=C:\no-existe`, el script imprime `vcpkg: ...\BuildTools\VC\vcpkg` y no lanza excepción. El parser no da errores.
  - `cmake --preset ci-windows` en local: exit 0 (`configure-r3.log`).
  - Desde la ronda 1 no cambió nada de C++ ni de CMake, así que siguen valiendo el build y el ctest 18/18 de entonces.
  - `CLAUDE.md`: la frase nueva es ASCII. Los bytes no ASCII que tiene el archivo son de antes.
  - Nit corregido por Opus al cerrar, solo en un comentario: la línea 4 de `windows.yml` decía "the one of Visual Studio" y ahora dice "the one bundled with Visual Studio".
- **Aprobación del usuario:**
  - tarea: "Sí, OST-008";
  - método de Qt: "Script propio con hashes (Recomendado)";
  - descarga local única del Npcap SDK para fijar su hash: "Sí, descárgalo (Recomendado)".
- **Push de la rama** para ejecutar el workflow: aprobado por el usuario ("Sí, haz push"). `33a34e5` subido a `origin/worktree-next-fase1`.
- **Run real 47300416794 (push, `windows-2022`): verde en 17m49s.** Del log del run:
  - los 3 archivos de Qt y el Npcap SDK con `SHA-256 OK`;
  - `Cache not found` en las dos cachés, y después `Cache saved` de Qt y de vcpkg;
  - `vcpkg: C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\vcpkg`, compilador `MSVC 19.44.35230.0`, protobuf compilado por vcpkg en unos 9 minutos;
  - build con los mismos 5 avisos de la línea base (C4273 x2, C4068 x2, C4805), sin errores;
  - `100% tests passed, 0 tests failed out of 18`, `tst_droneparams` incluido (sin el runtime de Npcap);
  - sin `##[warning]` ni `##[error]`, y sin artefacto de logs (no hubo fallo).
