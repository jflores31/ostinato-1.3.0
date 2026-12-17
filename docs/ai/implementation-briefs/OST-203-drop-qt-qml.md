# Brief de implementación — OST-203: retirar QJSEngine y Qt Qml

- **Plan:** `docs/superpowers/plans/2026-12-16-ostinato-next-fase-s2-quickjs.md`, tarea OST-203
- **Riesgo (§34.7):** medio — quita un módulo de Qt del build, del deploy y de la CI; ningún cambio de comportamiento
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase-s2`, rama `worktree-next-fase-s2`, base `39442df` (OST-202)

## Objetivo

Nadie enlaza ya Qt Qml: `Qt6Qml.dll` sale de la distribución, la CI deja de descargar `qtdeclarative` y los documentos dicen que los userscripts corren en QuickJS-NG con límites.

## Comportamiento actual (evidencia de Opus, `git grep`)

- `CMakeLists.txt:10`: `find_package(Qt6 6.12 REQUIRED COMPONENTS Core Gui Widgets Network Xml Svg Qml Test)`.
- `CMakeLists.txt:70-72`: el comentario dice que ostinato enlaza Qt Qml solo por `QJSEngine`; `:85` `DEPLOY_TOOL_OPTIONS --no-quick-import --no-opengl-sw`, `:87` `--skip-plugin-types qmltooling,generic`.
- `common/CMakeLists.txt:128`, `server/CMakeLists.txt:70` y `client/CMakeLists.txt:90`: `Qt6::Qml`. Desde OST-202 (`39442df`) ningún archivo de código usa `QJSEngine`/`QJSValue` (`git grep` en `common/`, `client/`, `server/`, `rpc/`).
- `.github/scripts/install-qt.ps1:2,19` y `.github/scripts/install-qt-linux.sh:3,19`: descargan el archivo `qtdeclarative` (con su SHA-256).
- Documentos:
  - `README.md:47` ("User scripts run on QJSEngine");
  - `CLAUDE.md:178` (el gotcha de windeployqt con Qt Qml);
  - `.claude/skills/ostinato-build-windows/SKILL.md:87` (la fila de problemas "distribution with Qt Quick...");
  - `docs/next/ADR-0002-stack.md:25`, `:35`;
  - `docs/next/FINDINGS-1.3.0.md:27` (F-15, `partial`);
  - `docs/next/SECURITY_MODEL.md:35`, `:55`;
  - `docs/next/DEPENDENCIES.md:14` (Qt con `Qml`).

## Comportamiento deseado

1. **Build:** fuera `Qml` de `find_package` y `Qt6::Qml` de los tres `target_link_libraries`. Nada más del código cambia.
2. **Deploy** (`CMakeLists.txt`): el comentario de `:67-72` dice que ostinato es una aplicación Qt Widgets sin Qt Quick, OpenGL de reserva, compiladores de shaders ni plugins táctiles. `DEPLOY_TOOL_OPTIONS` queda `--no-opengl-sw --no-system-d3d-compiler --no-system-dxc-compiler --skip-plugin-types generic` (fuera `--no-quick-import` y `qmltooling`).
3. **CI:** en los dos scripts de instalación de Qt, fuera la entrada de `qtdeclarative` (nombre y hash) y su mención en el comentario de cabecera. Lo demás igual.
4. **Documentos** (en inglés, como los demás; cambios mínimos, sin reescribir secciones):
   - `README.md:47`: los userscripts corren en QuickJS-NG 0.18.0, con 1 s, 64 MiB y 256 KiB de pila por entrada; un script que agota un límite al enviar queda desactivado hasta que se edite. `README.md:68` no cambia (describe lo que se instaló a mano en este PC).
   - `CLAUDE.md`:
     - el gotcha de `:178`: windeployqt sin OpenGL de reserva ni compiladores de shaders; sin mención de Qt Qml;
     - la tabla de toolchain: una fila de QuickJS-NG 0.18.0, descargado por CMake (`cmake/OstQuickJS.cmake`, SHA-256 fijado);
     - en "Key architecture notes", una nota corta **User scripts**: QuickJS-NG en `common/userscript.cpp`; un runtime y un contexto por hilo; 1 s, 64 MiB y 256 KiB por entrada; una entrada anidada comparte el plazo; una parada por límite al enviar desactiva el script hasta que cambie el programa; sin `quickjs-libc`;
     - `CLAUDE.md:82` no cambia.
   - `SKILL.md:87`: fuera la fila (ya no aplica).
   - `docs/next/ADR-0002-stack.md`: la fila `:25` pasa a "QuickJS-NG 0.18.0 with a sandbox | since S2 (OST-202 `39442df`, OST-203)", con la evidencia `cmake/OstQuickJS.cmake`, `common/userscript.cpp`; en `:35` "QJSEngine instead of QuickJS-NG for now" pasa a decir que S2 lo sustituyó. `:36` y `:45` quedan como historia.
   - `docs/next/FINDINGS-1.3.0.md` F-15: `fixed`; evidencia: QuickJS-NG con los límites (`common/userscript.cpp`, constantes `kScriptTimeLimitMs`, `kScriptMemoryLimit`, `kScriptStackLimit`), tests `tst_userscript` de OST-202; commits `39442df` y el de esta tarea (`this commit`).
   - `docs/next/SECURITY_MODEL.md`: la fila `:35` describe los límites, la falta de acceso a archivos, red y procesos (sin `quickjs-libc`), que `Atomics.wait` no puede bloquear (`can_block` a false), y lo que queda: cada entrada tiene 1 s, así que una sesión con muchos scripts colgados tarda 1 s por cada uno antes de desactivarlos; estado "S2: done". La fila `:55` (SEC-004): "QuickJS-NG with time, memory and stack limits (OST-202)", estado done.
   - `docs/next/DEPENDENCIES.md:14`: fuera `Qml` de los módulos de Qt.

## Alcance permitido

`CMakeLists.txt`, `common/CMakeLists.txt`, `server/CMakeLists.txt`, `client/CMakeLists.txt`, `.github/scripts/install-qt.ps1`, `.github/scripts/install-qt-linux.sh`, `README.md`, `CLAUDE.md`, `.claude/skills/ostinato-build-windows/SKILL.md`, `docs/next/ADR-0002-stack.md`, `docs/next/FINDINGS-1.3.0.md`, `docs/next/SECURITY_MODEL.md`, `docs/next/DEPENDENCIES.md`.

## Fuera de alcance

- Código C++ y tests (el comentario de `tests/tst_userscript.cpp:172` es historia).
- `docs/next/sbom/ostinato.spdx.json` (instantánea de un build anterior), `docs/next/REPOSITORY_DIFF.md`, `docs/next/ARCHITECTURE.md`, los planes y los briefs anteriores.
- Los workflows de `.github/workflows/` (salvo que un paso nombre `qtdeclarative`; si es así, anótalo y no lo toques).
- Desinstalar nada de `C:\Qt\6.12.1` o de `~/Qt` en WSL.

## Interfaces y compatibilidad

- C++/Qt/API: ninguna.
- Protobuf, sesiones y PCAP: sin cambios.
- Windows: la distribución pierde `bin/Qt6Qml.dll` y nada más.
- Linux: el build ya no busca Qt6Qml.
- Compatibilidad hacia atrás: completa.

## Dependencias y licencia

- Se retira Qt Qml (qtdeclarative); ninguna nueva. Aprobación del usuario: punto 4 del plan ("Sí, apruebo", 2026-12-17).

## Tests y verificación

1. `git grep -n "QJSEngine\|QJSValue\|Qt6::Qml\|QtQml\|qmltooling\|no-quick-import\|qtdeclarative"`: solo menciones históricas en documentos (lista cada una en el informe).
2. Builds y `ctest` completos en las cinco configuraciones (`msvc-release`, `msvc-debug`, `linux-release`, `linux-clang-release`, `linux-asan`): 43 de 43. CMake reconfigura solo al cambiar `CMakeLists.txt`.
3. `dumpbin /dependents out\build\msvc-release\ostinato.exe` y `drone.exe`: sin `Qt6Qml.dll`.
4. Distribución:
   - `cmake --install out/build/msvc-release --prefix out/release-dist/s2-check` (carpeta nueva);
   - la lista de archivos de `s2-check` (`packaging/make_sbom.py`, función `dist_files`) comparada con la de `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase2b\out\release-dist\1.3.0-custom.2` (solo lectura): se espera que falte solo `bin/Qt6Qml.dll` y sobre solo `LICENSE-QuickJS-NG.txt`; cualquier otra diferencia va al informe;
   - `powershell -NoProfile -File .claude/skills/ostinato-build-windows/scripts/dist-test.ps1` con el parámetro de carpeta que el script acepte (léelo), sobre `s2-check`: verde;
   - `python packaging/make_sbom.py out/release-dist/s2-check 1.3.0-custom.dev <HEAD> out/release-dist/s2-check.spdx.json --qt-prefix C:/Qt/6.12.1/msvc2022_64 --vcpkg-installed vcpkg_installed/x64-windows-static-md`: código 0, con QuickJS-NG 0.18.0 y sin `qtdeclarative` en el JSON.
5. Los scripts de la CI no se ejecutan (descargarían Qt): `bash -n .github/scripts/install-qt-linux.sh` y el parseo de PowerShell (`[System.Management.Automation.Language.Parser]::ParseFile(...)`) de `install-qt.ps1` sin errores. La CI los prueba tras el push, que necesita aprobación.

## Criterios de aceptación

- [ ] Ningún `Qt6::Qml` ni `Qml` en el build; `ostinato.exe` y `drone.exe` no dependen de `Qt6Qml.dll`.
- [ ] Cinco configuraciones con 43 de 43.
- [ ] Distribución: solo `bin/Qt6Qml.dll` menos y `LICENSE-QuickJS-NG.txt` más que 1.3.0-custom.2; `dist-test.ps1` y `make_sbom.py` en verde.
- [ ] Documentos actualizados como dice "Comportamiento deseado", en inglés, LF y sin rutas personales.
- [ ] No se modificó ningún archivo fuera del alcance; sin commit.
- [ ] Comandos exactos y resultados reales en el informe.

## Riesgos y rollback

- Un módulo de Qt que necesitaba Qml sin que se viera: falla el configure o el build; se vuelve a poner `Qml` y se anota.
- Quitar `qtdeclarative` de la CI rompe algo que localmente no se ve (aquí sigue instalado): lo dice la CI del PR; rollback, revertir los dos scripts.
- Rollback total: `git revert` del commit de esta tarea.

## Aprobaciones

- Revisión de Opus: pendiente.
- Aprobación del usuario: no hace falta para el brief (riesgo medio); el retiro de Qt Qml está aprobado en el plan (punto 4).
