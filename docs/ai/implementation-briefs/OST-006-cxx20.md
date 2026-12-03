# Brief de implementación — OST-006: C++20

- **Plan:** Ostinato Next Plan Maestro, Fase 1, Tarea 6 (§9).
- **Riesgo (§34.7):** medio. Cambia el estándar de todo el build, aunque sin dependencias nuevas, sin descargas y sin cambios de comportamiento.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `4dec910`.

## Objetivo
Todo el proyecto se compila en C++20 (`/std:c++20` con MSVC 14.51):
- sin errores;
- sin avisos nuevos en el código del proyecto respecto a la línea base en C++17;
- con `ctest --preset msvc-release` en 18/18.

## Comportamiento actual (evidencia del scout, verificada por Opus)
- **El estándar se fija en un único sitio:**
  - `CMakeLists.txt:7` `set(CMAKE_CXX_STANDARD 17)` y `:8` `set(CMAKE_CXX_STANDARD_REQUIRED ON)`.
  - Ningún subdirectorio ni preset lo sobrescribe (`extra/`, `launcher/`, `tests/`, `client/`, `common/`, `server/` y `rpc/` sin `CXX_STANDARD`, `cxx_std_` ni `/std:`).
  - `CMakeLists.txt:17` ya pone `/permissive- /Zc:__cplusplus /utf-8` con MSVC.
- **Única construcción afectada que se ha encontrado:** `client/streamstatswindow.cpp:52-53`, `connect(model, &QAbstractItemModel::modelReset, [=]() { streamStats->resizeColumnsToContents(); });`, en el constructor.
  - `[=]` captura `this` de forma implícita, lo que está deprecado en C++20 (GCC y Clang avisan).
  - Además, la conexión no tiene objeto de contexto.
- **Sin coincidencias:**
  - en todo `client/`, `common/`, `server/`, `rpc/`, `extra/` y `tests/`: literales `u8""`, `char8_t`, `u8string`, bibliotecas retiradas (`result_of`, `unary_function`, `bind1st`, `auto_ptr`, `std::iterator<`, `is_pod`, `random_shuffle`, `rel_ops`, etc.), especificaciones `throw()`, `volatile` con `++`/`+=`, palabras clave nuevas usadas como identificadores (incluidos los 34 `.proto`), y `Tipo{...}` de clases con constructor;
  - combinaciones de enums distintos como `Qt::CTRL + Qt::Key_X`.
- **Operadores de comparación propios, todos miembros `const` que devuelven `bool`:**
  - `common/uint128.h:42-43`;
  - `server/pcapsession.h:44-46`, solo con `Q_OS_UNIX`, así que no se compila en Windows;
  - `server/device.cpp:424`, libre.
- **Qué no se puede saber sin compilar:**
  - los avisos reales de MSVC con `/std:c++20`;
  - el código que genera protoc 3.21.12;
  - los headers de Qt 6.8.3.

## Comportamiento deseado
1. En `CMakeLists.txt:7`, `set(CMAKE_CXX_STANDARD 20)`. La línea 8 se queda igual.
2. En `client/streamstatswindow.cpp:52-53`, `connect(model, &QAbstractItemModel::modelReset, this, [this]() { streamStats->resizeColumnsToContents(); });`. Dos cambios:
   - captura explícita de `this`;
   - `this` como objeto de contexto, para que la conexión se rompa si la ventana se destruye antes que el modelo.

   Hoy el modelo y la ventana son hijos del mismo dock y el modelo se crea antes (`client/portstatswindow.cpp:343-345`), así que el comportamiento observable es el mismo.
3. Cualquier error o aviso nuevo que aparezca en el código del proyecto se corrige con el cambio mínimo y **sin cambiar el comportamiento**. Ni una línea más de lo necesario.

## Alcance permitido
- `CMakeLists.txt`, solo la línea 7.
- `client/streamstatswindow.cpp`.
- Los archivos `.cpp`/`.h` de `client/`, `common/`, `server/`, `rpc/` y `tests/` en los que el build en C++20 dé un error o un aviso nuevo, cada uno con su cita del compilador en el informe.

## Fuera de alcance
- `extra/qhexedit2`, `extra/modeltest` y el código generado por protoc (`*.pb.cc`/`*.pb.h`). Si dan errores o avisos nuevos, **no se tocan**: se anotan en el informe. Si un error bloquea el build, se para y se devuelve BLOCKED.
- **Suprimir avisos de forma global** (`/wd`, `#pragma warning` en archivos compartidos, `add_compile_options`). No se hace sin la aprobación de Opus.
- `CMAKE_CXX_EXTENSIONS` y cualquier otro flag del compilador.
- Los `.pro`/`.pri` de qmake (`options.pri:1` tiene `-std=c++11`): los retira OST-011.
- **Adoptar funciones de C++20** (`<=>`, `std::span`, `concepts`, `ranges`, designated initializers): esta tarea solo cambia el estándar.
- Las versiones de Qt (6.8.3) y de protobuf (3.21.12), `vcpkg.json` y `CMakePresets.json`.
- El build de Linux (OST-009). Anotar como riesgo `server/pcapsession.h:34-46` (`ThreadId`, constructor implícito desde `pthread_t` y `operator==` miembro), que solo compila en GCC/Clang.
- Los cambios locales del About que viven en el árbol de `main`: no existen en este worktree, y no se crean ni se copian.

## Interfaces y compatibilidad
- **C++/Qt/API:** sin cambios de API.
- **Protobuf:** sin cambios. libprotobuf de vcpkg sigue compilado aparte; MSVC mantiene la ABI entre `/std:c++17` y `/std:c++20` con el mismo toolset.
- **Sesiones, PCAP y protocolo de cable:** sin cambios.
- **Windows:** MSVC 14.51, Qt 6.8.3, preset `msvc-release`.
- **Linux:** no se compila en esta tarea (OST-009).
- **Compatibilidad hacia atrás:** total. Los binarios se comportan igual.

## Dependencias y licencia
- Dependencia nueva o cambiada: ninguna.
- Aprobación: no hace falta.

## Tests
Un cambio de estándar no tiene un test unitario propio que falle antes y pase después. La regresión es el build completo más los 18 tests existentes, y la verificación de que el compilador recibe de verdad `/std:c++20`.

Todos los comandos se ejecutan desde el worktree, en la developer shell (el mensaje de `vswhere` que aparece es inofensivo):

```powershell
& 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\Tools\Launch-VsDevShell.ps1' -Arch amd64 -HostArch amd64 -SkipAutomaticLocation
```

1. **Línea base en C++17, antes de tocar nada.** Build limpio, con el log en el scratchpad (fuera del repo):
   `cmake --build --preset msvc-release --clean-first *> <scratchpad>\ost006\build-cxx17.log`.
   Extraer los avisos con `Select-String 'warning C|error C|error LNK|FAILED'` a `<scratchpad>\ost006\warn-cxx17.txt`.
2. **Cambio del estándar.** Solo `CMakeLists.txt:7`. Build limpio a `build-cxx20.log` y avisos a `warn-cxx20.txt`.
3. **Comprobar que el estándar llega al compilador.** `ninja -C out/build/msvc-release -t commands ostinato` debe contener `-std:c++20` o `/std:c++20`. Lo mismo para `drone`. Pegar una línea de cada uno en el informe.
4. **Comparar** `warn-cxx17.txt` con `warn-cxx20.txt`, normalizando la ruta y el número de línea. Clasificar cada aviso o error nuevo:
   - código del proyecto (se corrige);
   - `extra/`, protoc o headers de Qt o protobuf (solo se anota).
5. **Correcciones.** Las dos del apartado "Comportamiento deseado", más las mínimas que salgan del paso 4. Rebuild incremental y repetir el paso 4 hasta que no quede ningún aviso nuevo en el código del proyecto.
6. **Regresión.** `ctest --preset msvc-release --timeout 60` con 18/18. Pegar la salida completa del resumen.
7. **Linter** de `qt-cpp-review` sobre los archivos `.cpp`/`.h` cambiados:

   ```powershell
   python "C:/Users/JESHU/.claude/plugins/cache/claude-plugins-official/qt-development-skills/1.7.3/skills/qt-cpp-review/references/lint-scripts/qt_review_lint.py" <archivos>
   ```

   No debe dar hallazgos nuevos en las líneas cambiadas.
8. **Higiene:**
   - `git diff --check` limpio;
   - LF en todos los archivos tocados (contar CR con `tr -cd '\r' < f | wc -c`, que debe dar 0);
   - ASCII en el código.

- Windows: los pasos 1 a 8.
- Linux: no se ejecuta (OST-009).
- Fixtures: ninguno. Sin red.

## Criterios de aceptación
- [ ] `CMakeLists.txt:7` es `set(CMAKE_CXX_STANDARD 20)` y el compilador recibe `/std:c++20` (o `-std:c++20`), con evidencia del paso 3.
- [ ] Build completo de Release sin `error C`, `error LNK` ni `FAILED`.
- [ ] Ningún aviso nuevo de C++20 en el código del proyecto. Los de `extra/`, protoc o headers de terceros, si los hay, quedan listados en el informe con su texto exacto.
- [ ] `client/streamstatswindow.cpp` usa `this` como contexto y `[this]` como captura.
- [ ] `ctest --preset msvc-release` 18/18, con la salida real en el informe.
- [ ] Ningún archivo fuera del alcance, ninguna supresión global de avisos y ninguna función nueva de C++20.
- [ ] El informe incluye los comandos exactos, los recuentos de avisos en C++17 y en C++20 y la lista de cada aviso nuevo con su clasificación.
- [ ] Sin commit: lo hace Opus tras el PASS.

## Riesgos y rollback
- **Riesgo: errores en headers de Qt o en el código de protoc con C++20.** Es poco probable, porque Qt 6.8 y protobuf 3.21 admiten C++20. Si aparecen, BLOCKED con la cita exacta y sin parchear código de terceros.
- **Riesgo: avisos de deprecación de C++20 en el código del proyecto que el scout no encontró por grep.** Se corrigen uno a uno, sin cambiar el comportamiento.
- **Riesgo: comportamiento distinto en tiempo de ejecución.** No se espera, porque no hay cambios semánticos de C++20 en las construcciones usadas. Lo cubren los 18 tests.
- **Rollback:** `git checkout -- CMakeLists.txt client/streamstatswindow.cpp <otros archivos tocados>` y rebuild. El build vuelve a C++17 al recompilar.

## Aprobaciones
- **Revisión de Opus: PASS en la ronda 1.**
  - Diff: `CMakeLists.txt:7` y `client/streamstatswindow.cpp:52-53`, 3 líneas.
  - `ninja -t commands`: `-std:c++20` en los 175 `cl.exe` de `ostinato`, en los 100 de `drone` y en `qhexedit2` y los tests. Las dos líneas sin estándar son `cmcldeps RC` de los `.rc`.
  - Build: los avisos son los mismos 5 que en C++17 (C4273, 2 x C4068 y C4805, todos preexistentes) y el build incremental queda sin trabajo pendiente.
  - ctest: 18/18, ejecutado por Opus.
  - `qt-cpp-review`: el lint no da nada en las líneas cambiadas, y los 6 agentes no dan nada por encima de 60.
  - Sin desviaciones.
- Aprobación del usuario: no hace falta. El riesgo es medio y la tarea no toca dependencias, descargas, `sudo`, red real, push ni release. El usuario pidió la tarea con "Sí, OST-006".
