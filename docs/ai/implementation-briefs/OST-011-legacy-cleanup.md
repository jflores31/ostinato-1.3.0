# Brief de implementación — OST-011: retirar qmake, Travis y restos sin uso

- **Plan:** Ostinato Next Plan Maestro, Fase 1, Tarea 11 (§22.2). Se adelanta a petición del usuario, antes de OST-008, y el alcance se amplía al duplicado `.agents/` y a `.vimrc`.
- **Riesgo (§34.7):** bajo. Solo se borran archivos que ningún build usa y se cambian comentarios. Sin dependencias, sin descargas y sin cambios de comportamiento.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `5ba6842`.

## Objetivo
Retirar del repo los archivos que ya no usa nada:
- los proyectos de qmake;
- el arnés de pruebas antiguo `test/`;
- la CI de Travis;
- la copia duplicada de la skill `bash-defensive-patterns` en `.agents/`;
- `.vimrc`.

Los comentarios que nombran esos archivos se actualizan. El build y `ctest --preset msvc-release` (18/18) siguen igual.

## Comportamiento actual (evidencia del scout, verificada por Opus)
- **Archivos versionados afectados** (`git ls-files`), 21 en total:
  - **qmake (15):**
    - `ost.pro`, `options.pri`, `install.pri`, `protobuf.pri`, `shared.pri`, `version.pri`;
    - `client/ostinato.pro`, `common/ostproto.pro`, `common/ostprotogui.pro`, `rpc/pbrpc.pro`, `server/drone.pro`;
    - `extra/extra.pro`, `extra/modeltest/modeltest.pro`, `extra/qhexedit2/qhexedit2.pro`;
    - `test/test.pro`.
  - **`extra/modeltest/target_wrapper.sh`:** lo genera qmake para `CONFIG += testcase` (`extra/modeltest/modeltest.pro:2`). Fija `LD_LIBRARY_PATH` y `QT_PLUGIN_PATH` a un build MXE de la máquina original. Llegó con el baseline `0b45670` y nada lo referencia.
  - **`test/main.cpp`:** el arnés CLI antiguo; con él desaparece la carpeta `test/`.
  - **`.travis.yml`:** CI de Travis con qmake (`.travis.yml:43`).
  - **`.agents/skills/bash-defensive-patterns/SKILL.md`** y **`references/details.md`:** `diff -r` contra `.claude/skills/bash-defensive-patterns/` no da diferencias. La copia de `.claude/` está versionada y se conserva.
  - **`.vimrc`:** nada lo referencia.
- **CMake no usa ninguno.**
  - Los `add_subdirectory` de `CMakeLists.txt:21-31` son `extra/qhexedit2`, `extra/modeltest` (solo Debug), `rpc`, `common`, `client`, `server` y `tests`. No hay `test`.
  - La versión la dan `project(ostinato VERSION 1.3.0 ...)` (`CMakeLists.txt:3`) y `OSTINATO_REVISION` (`CMakeLists.txt:5`) a través de `common/version.cpp.in`, no `version.pri`.
  - `tests/CMakeLists.txt` usa su propio `tests/linkstubs.cpp`, no `test/main.cpp`.
  - `CMakePresets.json`, `vcpkg.json`, `packaging/make_release.py` y `.claude/skills/ostinato-build-windows/` no nombran ninguno de estos archivos.
- **Comentarios que nombran archivos que se borran:**
  - `client/CMakeLists.txt:1` `# Ostinato GUI client (mirrors client/ostinato.pro).`
  - `common/CMakeLists.txt:1` `... (replaces version.pri).`
  - `common/CMakeLists.txt:6-7` `(mirrors common/ostproto.pro)` y `(mirrors common/ostprotogui.pro)`.
  - `rpc/CMakeLists.txt:1` `(mirrors rpc/pbrpc.pro)`.
  - `server/CMakeLists.txt:1` `(mirrors server/drone.pro)`.
  - `extra/modeltest/CMakeLists.txt:1` `(mirrors extra/modeltest/modeltest.pro)`.
  - `tests/linkstubs.cpp:2-3` `Mirrors the "dummy stuff" in test/main.cpp: ...`.
- **Menciones que siguen siendo ciertas y no se tocan:**
  - `README.md:38`: "instead of Qt 5 / MinGW / qmake", comparación histórica.
  - `docs/ai/REVIEW_CHECKLIST.md:14`: "sin QtScript ni qmake nuevos", regla vigente.
  - Briefs anteriores, `.claude/orchestrator-log.md` y `docs/superpowers/plans/`, que son históricos.
- **`skills-lock.json:4-8`** nombra la skill, sin ruta a `.agents/`. Como las dos copias son idénticas, `computedHash` vale para la de `.claude/`.
- **CLAUDE.md** y la skill de build no mencionan ninguno de estos archivos. No hace falta actualizar documentación.

## Comportamiento deseado
1. `git rm` de los 21 archivos de la lista anterior, sin ninguno más.
2. Comentarios sin referencias a archivos borrados. Solo cambian estas líneas, con el texto exacto que sigue:
   - `client/CMakeLists.txt:1` → `# Ostinato GUI client.`
   - `common/CMakeLists.txt:1` → `# Version strings shared by client, drone and tests.`
   - `common/CMakeLists.txt:6-9`: se reescribe el comentario y se reajusta el salto de línea:
     ```cmake
     # Protocol library (ostproto) and protocol GUI library (ostprotogui).
     # Generated *.pb.h/*.pb.cc land in this directory's binary dir, which is
     # exported as a PUBLIC include path so that '#include "protocol.pb.h"'
     # keeps working everywhere.
     ```
   - `rpc/CMakeLists.txt:1` → `# Protobuf RPC layer. Uses protobuf generic services.`
   - `server/CMakeLists.txt:1` → `# Drone traffic agent.`
   - `extra/modeltest/CMakeLists.txt:1` → `# Debug-only model checker linked into the client.`
   - `tests/linkstubs.cpp:1-3`, que pasan a dos líneas:
     ```cpp
     // Link-time stubs for unit tests that pull in libostproto: client and
     // drone provide the real implementations of these hooks.
     ```

## Alcance permitido
- `git rm` de los 21 archivos listados.
- Las líneas de comentario indicadas en `client/CMakeLists.txt`, `common/CMakeLists.txt`, `rpc/CMakeLists.txt`, `server/CMakeLists.txt`, `extra/modeltest/CMakeLists.txt` y `tests/linkstubs.cpp`.

## Fuera de alcance
- `.gitignore`: el bloque "QMake generated files" (`.gitignore:18-21`) es inofensivo, y `Makefile*` también cubre otros generadores.
- `extra/modeltest/tst_modeltest.cpp`: tampoco se compila (ni CMake ni `modeltest.pro` lo usan), pero no entra en lo que aprobó el usuario. Se anota en el informe.
- El resto de `extra/`, `skills-lock.json`, `.claude/skills/` y `.github/` (que es de upstream).
- `README.md`, `CLAUDE.md`, `docs/ai/REVIEW_CHECKLIST.md`, briefs anteriores, `.claude/orchestrator-log.md` y `docs/superpowers/plans/`.
- `out/`, `vcpkg_installed/` y el checkout de `main`, con sus cambios locales del About.
- Cualquier cambio de código, flags, presets o dependencias.
- Commit y push: los hace Opus tras el PASS.

## Interfaces y compatibilidad
- **C++/Qt/API:** sin cambios. Los comentarios no afectan al código generado.
- **Protobuf:** sin cambios.
- **Sesiones, PCAP y protocolo de cable:** sin cambios.
- **Windows:** el build de CMake con el preset `msvc-release` no cambia.
- **Linux:** el build con qmake deja de existir. El de CMake para Linux llega en OST-009; hoy no hay ninguno que funcione.
- **Compatibilidad hacia atrás:** total para los binarios. Quien construyera con qmake tendrá que usar CMake, que es el único build soportado desde la migración (`docs/superpowers/plans/2026-11-20-ostinato-qt6-msvc.md`).

## Dependencias y licencia
- Dependencia nueva o cambiada: ninguna.
- Licencias: se borran archivos de build de upstream. Siguen sin cambios `COPYING`, `extra/qhexedit2/src/license.txt` y las cabeceras GPL.

## Tests
No hay test unitario: no cambia ningún comportamiento. La regresión es un configure desde cero, el build completo, los 18 tests y la búsqueda de referencias colgantes.

Todos los comandos se ejecutan desde el worktree. Los de build y test, en la developer shell (el mensaje de `vswhere` que aparece es inofensivo):

```powershell
& 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\Tools\Launch-VsDevShell.ps1' -Arch amd64 -HostArch amd64 -SkipAutomaticLocation
$env:PATH = 'C:\Qt\6.12.1\msvc2022_64\bin;' + $env:PATH
```

1. **Antes de tocar nada:** `git status --short` limpio y `git ls-files` de los 21 archivos, que deben existir todos.
2. **Borrado:** `git rm` de los 21 archivos, con rutas explícitas y sin comodines.
3. **Comentarios:** las 7 ediciones de "Comportamiento deseado".
4. **Configure desde cero:** `cmake --preset msvc-release --fresh *> <scratchpad>\ost011\configure.log`, sin errores.
5. **Build:** `cmake --build --preset msvc-release *> <scratchpad>\ost011\build.log`, sin `error C`, `error LNK` ni `FAILED`. Extraer los avisos con `Select-String 'warning C'`: deben ser solo los 5 de la línea base (C4273 x2 en `server/portmanager.cpp`, C4068 x2 en `common/nativefileformat.cpp`, C4805 en `client/streamconfigdialog.cpp`). Si el build es incremental y no recompila esos archivos, decirlo.
6. **Regresión:** `ctest --preset msvc-release --timeout 60` con 18/18. Pegar el resumen real.
7. **Referencias colgantes:**

   ```bash
   git grep -n -E '\.pro\b|\.pri\b|test/main\.cpp|target_wrapper|travis|\.agents/|vimrc'
   ```

   Solo pueden quedar coincidencias en `docs/ai/implementation-briefs/`, `.claude/orchestrator-log.md`, `docs/superpowers/plans/` y `.gitignore` (`.qmake.stash`). Cualquier otra se reporta.
8. **Higiene:**
   - `git diff --cached --check` limpio;
   - LF en los 6 archivos editados (`tr -cd '\r' < f | wc -c` debe dar 0);
   - `git status --short`: solo las 21 bajas (`D`) y las 6 modificaciones (`M`).

- Windows: los pasos 1 a 8.
- Linux/WSL: no se ejecuta. El paso 3 de la Tarea 11 del plan pide WSL, que todavía no está preparado (OST-009). Se anota como no verificado.
- Fixtures: ninguno. Sin red.

## Criterios de aceptación
- [ ] Los 21 archivos están borrados con `git rm`, y ninguno más.
- [ ] Las 7 ediciones de comentarios tienen el texto exacto del brief, y no cambia ninguna otra línea.
- [ ] El configure con `--fresh` y el build completo de Release terminan sin errores y con los mismos 5 avisos de la línea base.
- [ ] `ctest --preset msvc-release` da 18/18, con la salida real en el informe.
- [ ] `git grep` del paso 7 sin referencias fuera de los históricos permitidos.
- [ ] No se modificó ningún archivo fuera del alcance.
- [ ] El informe incluye los comandos exactos y sus resultados reales, más lo no ejecutado (Linux/WSL).
- [ ] Sin commit: lo hace Opus tras el PASS.

## Riesgos y rollback
- **Riesgo: algún script o herramienta usa un archivo borrado.** El scout no encontró ninguno con búsqueda textual (CMake, presets, vcpkg, packaging y skills), y el configure con `--fresh` más el build lo confirman.
- **Riesgo: una herramienta de autoskills regenera `.agents/`.** Si pasa, la copia vuelve a aparecer sin romper nada. La de `.claude/` es la que carga Claude Code.
- **Rollback:**
  - antes del commit: `git restore --staged --worktree --source=5ba6842 -- <archivos>`;
  - después del commit: `git revert <commit>`.

## Aprobaciones
- **Revisión de Opus: PASS en la ronda 1.**
  - Diff: las 21 bajas (1463 líneas) y las 7 ediciones de comentarios en 6 archivos (11 inserciones, 12 borrados), con el texto exacto del brief.
  - El configure con `--fresh` del implementer termina sin errores. El build y ctest de Opus: `ninja: no work to do` y `ctest --preset msvc-release --timeout 60` 18/18.
  - Los 4 avisos C4273/C4068 de la línea base no se recompilaron, porque el build fue incremental. Sus archivos no cambian, y el C4805 de `client/streamconfigdialog.cpp` sí se reprodujo.
  - El `git grep` de referencias solo da los tres históricos permitidos (`.claude/orchestrator-log.md:13`, `OST-006-cxx20.md:51` y `docs/superpowers/plans/2026-11-20-ostinato-qt6-msvc.md:64`).
  - `git diff --check` limpio y LF en los archivos editados. `test/` y `.agents/` ya no existen.
  - Sin desviaciones. Las ediciones quedaron sin stagear porque el implementer no usa `git add`; las añade Opus al commit.
- **Aprobación del usuario: dada.** El riesgo es bajo, pero el usuario pidió el borrado: "antes de continuar con el "OST-008" comitea y has push , y borra los archivos y carpetas que no sirven en el proyecto". A la pregunta de qué borrar respondió: "qmake, Travis y test/ (Recomendado),Temporales (Recomendado),Duplicado .agents/,.vimrc".
- El push de la rama aparte también está aprobado ("Rama aparte (Recomendado)"), pero va después del PASS y del commit, y no forma parte de este brief.
