# Brief de implementación — OST-035: aviso de las tramas que drone corta

- **Plan:** "Ostinato Next Plan Maestro", "Mejoras pendientes", punto D38 (visto en OST-026); tarea 35, propuesta el 2026-12-09 para cerrar la Fase 1.
- **Riesgo (§34.7):** bajo.
  - Añade un aviso en Logs al hacer Apply y dos métodos de consulta en `StreamBase`.
  - No cambia lo que se envía ni las tasas. No toca el `.proto`, el RPC ni el diálogo. En drone solo añade un `static_assert`.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `f7a545b` (ya en el PR #1).

## Objetivo
Antes de enviar a drone los streams de un puerto, el Apply avisa en Logs si alguno de los streams activos tiene tramas que drone cortará. El aviso dice cuántos son y que las tasas se siguen calculando con la longitud configurada.

## Decisiones del usuario (2026-12-09)
- Pidió la tarea: "Sí, OST-035".
- **Dónde avisar:** "En cada Apply (Recomendado)".
- **Tasas:** "Solo avisarlo (Recomendado)". Las tasas no cambian.
- **Prueba en vivo:** "Sí, sin tráfico (Recomendado)". La hace Opus.
- **Push:** "Sí, al PR #1 (Recomendado)", cuando pase la revisión.

## Comportamiento actual (evidencia del scout, verificada por Opus en `f7a545b`)
- **El corte:** drone construye cada paquete, sin FCS, en un buffer de `AbstractPort::kMaxPktSize` = 16384 bytes (`server/abstractport.h:122`, `:192`), con `frameValue(pktBuf_, sizeof(pktBuf_), …)` (`server/abstractport.cpp:386-389`, `:655-658`, `:762-763`).
  - `StreamBase::frameValue()` (`common/streambase.cpp:589-635`) usa `pktLen = frameLen(i) - kFcsSize` y `maxSize = qMin(pktLen, bufMaxSize)` (`:602`).
  - Por eso una trama de hasta **16388** bytes (FCS incluida) cabe entera, y una de 16389 o más sale cortada a 16384 bytes más la FCS, es decir, 16388.
  - Nada lo registra: ni `frameValue()`, ni sus llamadores, ni `appendToPacketList()`.
- **Las tasas** usan `frameLenAvg()` con la longitud configurada (`common/streambase.cpp:313-327`): en la GUI, `Port::recalculateAverageRates()` (`client/port.cpp:121`) y el diálogo; en drone, `server/abstractport.cpp:440`.
- **El preflight no llega:** su único llamador es el diálogo (`client/streamconfigdialog.cpp:1419`), y antes `checkFrameLengthInput()` rechaza todo lo que pasa de 16384 (`:1322-1339`, `client/streamconfigdialog.h:35-36`).
- **De dónde llegan:** la importación PCAP pone `frame_len = inclLen + 4`, hasta 262148 (`common/pcapfileformat.cpp:515`), sin aviso; también sesiones y otros clientes. En Fixed, `frameLen()` satura a 65535 (`common/streambase.cpp:234`).
- **El Apply:** `PortGroup::when_configApply()` (`client/portgroup.cpp:583`) envía todos los streams del puerto con `modifyStream` (`Port::getModifiedStreamsSinceLastSync()`, `client/port.cpp:453-467`), tras el `logInfo` "Modifying changed Streams". Solo lo dispara la acción Apply (`client/portswindow.cpp:601`).
- **Logs:** `logWarn(quint32 portGroupId, quint32 portId, QString message)` (`client/log.h`).
- **`frameLen()` por modo** (`common/streambase.cpp:227-275`):
  - Fixed: el valor saturado;
  - Increment y Decrement: entre el mínimo y el máximo, o el mínimo si es mayor que el máximo;
  - Random: igual;
  - IMIX: 64, 594 o 1518.

## Comportamiento deseado
1. **`common/streambase.h`**, junto a `kFcsSize`: `const int kMaxDronePktSize = 16384;`. Comentario: drone construye cada paquete, sin la FCS, en un buffer de este tamaño (`AbstractPort::kMaxPktSize`), y una trama más larga sale cortada.
2. **`quint16 StreamBase::largestFrameLen() const`:** la mayor longitud (FCS incluida) que puede dar `frameLen()`:
   - Fixed: `frameLen()`;
   - Increment, Decrement y Random: `qMax(frameLenMin(), frameLenMax())`;
   - IMIX: 1518.
3. **`bool StreamBase::framesCutByDrone() const`:** `largestFrameLen() - kFcsSize > kMaxDronePktSize`.
4. **`server/abstractport.cpp`:** `static_assert(AbstractPort::kMaxPktSize == kMaxDronePktSize, …)`, para que las dos constantes no se separen.
5. **`client/framecutwarning.h`** (nuevo, cabecera GPL del repo, todo `inline`):
   - `QString frameCutWarning(const QList<const StreamBase*> &streams)`;
   - cuenta los streams activos (`isEnabled()`) y, de ellos, los que tienen `framesCutByDrone()`;
   - si no hay ninguno cortado, devuelve una cadena vacía;
   - si hay alguno, devuelve, con `QObject::tr()`: `Enabled streams with frames longer than %1 bytes: %2 of %3. drone sends those frames cut to %1 bytes (FCS included); their rates are still computed with the configured length`, donde `%1` es `kMaxDronePktSize + kFcsSize` (16388), `%2` los cortados y `%3` los activos.
6. **`client/portgroup.cpp`, `when_configApply()`:** en el bloque de los streams, antes de enviar `modifyStream`, reúne los streams del puerto con `streamByIndex()` y, si el aviso no está vacío, `logWarn(id(), mPorts[portIndex]->id(), aviso)`.
   - Una vez por Apply y puerto.
   - No cambia nada de lo que se envía ni el orden de las llamadas.

## Alcance permitido
- `common/streambase.h` y `common/streambase.cpp`: la constante y los dos métodos.
- `server/abstractport.cpp`: solo el `static_assert`.
- `client/framecutwarning.h`, nuevo.
- `client/portgroup.cpp`: solo el aviso en `when_configApply()` y su `#include`.
- `tests/tst_framelen.cpp`. `tests/CMakeLists.txt` solo si hace falta (`tst_framelen` ya incluye `client`).
- La sección "Informe del implementer" de este brief.

## Fuera de alcance
- Lo que envía drone y el cálculo de las tasas (decisión del usuario: solo avisar).
- `preflightCheck()` y el diálogo de stream.
- El aviso al importar y la política de `frame_len` del importador (Fase 2, §12.2).
- Notas de drone en las respuestas del RPC.
- El `.proto`, el RPC, `README.md` y `docs/next`.
- D38 es el único punto: G35, G36, G43 y E42 no.
- El About (`client/mainwindow.cpp:439`, `:449`, `client/about.ui`): no se toca nunca.

## Interfaces y compatibilidad
- **Nuevas:** `kMaxDronePktSize`, `StreamBase::largestFrameLen()`, `StreamBase::framesCutByDrone()` y `frameCutWarning()`.
- Sin cambios de firma en lo que ya existe. Sin cambios en el cable ni en los archivos.

## Dependencias y licencia
Ninguna nueva. El archivo nuevo lleva la cabecera GPL del repo (como `client/themedlogo.h`).

## Tests (TDD: primero en rojo)
En `tests/tst_framelen.cpp`, con el helper `setLengths()` que ya existe (pasa por el proto para admitir valores de más de 65535):
- **`largestFrameLen`** (con `_data`):
  - Fixed 20000: 20000;
  - Fixed 70000: 65535;
  - Increment 64..20000: 20000;
  - Decrement 64..20000: 20000;
  - Random 100..17000: 17000;
  - Increment con mínimo 20000 y máximo 100: 20000;
  - IMIX: 1518.
- **`framesCutByDrone`** (con `_data`):
  - Fixed 16384, 16388: `false`; Fixed 16389 y 70000: `true`;
  - Increment 64..16388: `false`; Increment 64..16389: `true`;
  - Random 64..16389: `true`;
  - Decrement con mínimo 16389 y máximo 64: `true`;
  - IMIX: `false`.
- **`cutMatchesFrameValue`:** con un buffer de `kMaxDronePktSize` bytes:
  - Fixed 16388: `frameValue()` devuelve 16384 (`frameLen() - kFcsSize`) y `framesCutByDrone()` es `false`;
  - Fixed 16389: `frameValue()` devuelve 16384, menos que `frameLen() - kFcsSize` (16385), y `framesCutByDrone()` es `true`.
- **`frameCutWarning`:**
  - lista vacía: cadena vacía;
  - tres streams activos de 64, 1518 y 16388 bytes: cadena vacía;
  - A Fixed 20000 activo, B Fixed 64 activo, C Fixed 30000 desactivado: el aviso contiene `16388` y `1 of 2`;
  - solo streams cortados desactivados: cadena vacía.
- Los tests que ya existen pasan sin cambios.

### Rojo esperado
Los tests nuevos no compilan, porque los métodos, la constante y el helper no existen. El informe copia el error real del compilador.

## Criterios de aceptación
- [ ] El rojo real, en el informe.
- [ ] **Windows:** build sin avisos nuevos y `ctest --preset msvc-release` con 35/35. Opus repite el build y `ctest` en WSL (`linux-release`).
- [ ] **Linter:** `python <qt_review_lint.py>` sobre los archivos tocados, sin hallazgos nuevos en las líneas tocadas.
- [ ] `git diff --check` limpio. Solo cambian los archivos del alcance; nada del About.
- [ ] El informe trae los comandos exactos y su salida real.

## Riesgos y rollback
- **Un aviso en cada Apply** mientras haya streams cortados. Es lo que eligió el usuario: el Apply es justo cuando esos streams llegan a drone.
- **El aviso no cubre** a otro cliente que envíe streams directamente a drone: eso necesitaría notas de drone en la respuesta, fuera de alcance.
- **Rollback:** `git revert` del commit de la tarea.

## Aprobaciones
- Revisión de Opus: FAIL en la ronda 1, por un hueco del brief (la sesión también envía streams a drone), y PASS en la ronda 2 (2026-12-09).
- Usuario: riesgo bajo, sin dependencias ni red. Prueba en vivo aprobada ("Sí, sin tráfico (Recomendado)"); la hace Opus. Push al PR #1 aprobado ("Sí, al PR #1 (Recomendado)").

## Informe del implementer
**Resultado: implementado, a la espera de la revisión de Opus (no se declara aceptado).**

### Comportamiento
- `kMaxDronePktSize = 16384` junto a `kFcsSize` (`common/streambase.h`).
- `StreamBase::largestFrameLen()`: Fixed `frameLen()`; Increment, Decrement y Random `qMax(frameLenMin(), frameLenMax())`; IMIX 1518.
- `StreamBase::framesCutByDrone()`: `largestFrameLen() - kFcsSize > kMaxDronePktSize`.
- `static_assert(AbstractPort::kMaxPktSize == kMaxDronePktSize, ...)` en `server/abstractport.cpp`.
- `client/framecutwarning.h` (nuevo, cabecera GPL copiada de `client/framelencheck.h`): `inline QString frameCutWarning(const QList<const StreamBase*> &)`, con el texto del brief (`%1` = 16388, `%2` cortados, `%3` activos); cadena vacía si ninguno activo está cortado.
- `PortGroup::when_configApply()`: dentro del `if (streamConfigList->stream_size())`, antes del `logInfo` "Modifying changed Streams" y de `modifyStream`, reúne los streams con `numStreams()`/`streamByIndex()` y llama a `logWarn(id(), mPorts[portIndex]->id(), cutWarning)` si no está vacío. Lo que se envía y el orden de las llamadas no cambian.

### Archivos
`common/streambase.h`, `common/streambase.cpp`, `server/abstractport.cpp`, `client/framecutwarning.h` (nuevo), `client/portgroup.cpp`, `tests/tst_framelen.cpp`, y este informe. `tests/CMakeLists.txt` no cambió.

### Desviaciones y detalles
- `client/themedlogo.h` no existe en este worktree: la cabecera GPL se copió de `client/framelencheck.h` (idéntica).
- El aviso va dentro del `if (streamConfigList->stream_size())`, como pide el brief ("antes de enviar `modifyStream`"). Como `getModifiedStreamsSinceLastSync()` añade todos los streams del puerto (`client/port.cpp:453-467`), un Apply siempre avisa si el puerto tiene streams activos cortados. (Frase corregida en la ronda 2.)
- Bug de nombres evitado: en el test, el método de la clase se llama `frameCutWarning` y la función libre se llama con `::frameCutWarning`.

### Tests añadidos (`tests/tst_framelen.cpp`)
`largestFrameLen` (7 filas), `framesCutByDrone` (9 filas), `cutMatchesFrameValue` (2 filas: 16388 cabe, 16389 se corta; compara con `frameValue()` sobre un buffer de `kMaxDronePktSize`), `frameCutWarning` (vacía, tres streams que caben, A/B/C con `1 of 2` y `16388`, solo cortados desactivados).

### Comandos y resultados reales
- **Rojo:** `cmake --build --preset msvc-release --target tst_framelen` ->
  `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1\tests\tst_framelen.cpp(22): fatal error C1083: No se puede abrir el archivo incluir: 'framecutwarning.h': No such file or directory` (salida completa en `out\ost035-red.txt`).
- **Verde:** build de `tst_framelen` sin errores; `.\out\build\msvc-release\tst_framelen.exe -o 'out\ost035-fl.txt,txt'` -> `Totals: 66 passed, 0 failed, 0 skipped, 0 blacklisted, 9ms`.
- **Build completo:** `cmake --build --preset msvc-release *> out\ost035-full.txt` -> exit 0; `Select-String 'warning C|error'` -> 0 coincidencias.
- **ctest:** `ctest --preset msvc-release` -> `100% tests passed, 0 tests failed out of 35`.
- **Linter** (`qt_review_lint.py` sobre los 6 archivos de código): un hallazgo en una línea tocada, `common/streambase.cpp:335 DEP-7 qMin/qMax/qBound`, que es el `qMax(frameLenMin(), frameLenMax())` que fija el brief; el archivo ya usa `qMin`/`qMax` en otras líneas (533, 534, 545, 621, 637) con el mismo hallazgo. Sin hallazgos en `client/framecutwarning.h`, `server/abstractport.cpp` ni `tests/tst_framelen.cpp`; el resto de hallazgos son de líneas no tocadas.
- **`git diff --check`:** sin salida, código de salida 0.
- **`git status --short`:** ` M client/portgroup.cpp`, ` M common/streambase.cpp`, ` M common/streambase.h`, ` M server/abstractport.cpp`, ` M tests/tst_framelen.cpp`, `?? client/framecutwarning.h`, `?? docs/ai/implementation-briefs/OST-035-drone-frame-cut-warning.md`.

### No ejecutado
- Build y `ctest` en WSL (`linux-release`): lo hace Opus.
- Prueba en vivo del aviso en Logs (GUI/drone): no se arrancó la GUI ni drone; la hace Opus.

### Riesgos
- Un aviso en cada Apply con streams modificados mientras haya streams activos cortados (decisión del usuario).
- El aviso no cubre a otros clientes que hablen directo con drone.

## Revisión de Opus, ronda 1 (2026-12-09)
**Veredicto: FAIL**, por un hueco del brief, no de la implementación.

### Lo que está bien
- El diff hace lo que pedía el brief, sin tocar nada fuera del alcance.
- **Windows**, tras tocar `client/portgroup.cpp`, `common/streambase.cpp`, `server/abstractport.cpp` y `tests/tst_framelen.cpp`:
  - `cmake --build --preset msvc-release`: rc 0, 21 unidades, sin avisos;
  - `ctest --preset msvc-release`: `100% tests passed, 0 tests failed out of 35`;
  - `tst_framelen.exe`: `Totals: 66 passed, 0 failed, 0 skipped, 0 blacklisted`.
- **WSL** (`linux-release`): build rc 0 (70 unidades), `all warnings/errors: 0`; `ctest` sin display 35/35; `tst_framelen`: `Totals: 66 passed, 0 failed`.
- **Linter:** solo `common/streambase.cpp:335 DEP-7` (`qMax`). Se acepta: el archivo usa `qMin`/`qMax` en otras cinco líneas, y no cambia el resultado. Los `ENM-2` de `common/streambase.h` son de enums que no se tocan.
- `git diff --check`: limpio.

### El hueco
- Al abrir una sesión, la GUI envía los streams a drone por otra ruta, sin pasar por el Apply: `PortGroup::processStreamIdList()` (`client/portgroup.cpp`, contenido de `atConnectPortConfig_`) llama a `addStream`, `modifyStream` y `build` con los `OstProto::Stream` de la sesión.
- La opción que eligió el usuario decía que el aviso cubre "importaciones, sesiones y cualquier otro origen" antes de enviar los streams a drone. Con la ronda 1, una sesión con streams cortados se construye sin aviso hasta el siguiente Apply.
- Corrección del informe: un Apply siempre avisa si hay streams activos cortados, porque `getModifiedStreamsSinceLastSync()` añade todos los streams del puerto (`client/port.cpp:453-467`), no solo los modificados.

### Corrección pedida (ronda 2)
1. **`common/streambase.h/.cpp`:** la lógica pasa a dos funciones estáticas sobre el core, y los métodos de instancia las llaman con `*mCore`:
   - `static quint16 StreamBase::largestFrameLen(const OstProto::StreamCore &core)`: Fixed, `saturateToQuint16(core.frame_len())`; Increment, Decrement y Random, el mayor de `saturateToQuint16(core.frame_len_min())` y `saturateToQuint16(core.frame_len_max())`; IMIX, 1518; cualquier otro modo, 64 (lo que da `frameLen()`).
   - `static bool StreamBase::framesCutByDrone(const OstProto::StreamCore &core)`.
   - `largestFrameLen()` y `framesCutByDrone()` de instancia dan lo mismo que antes.
2. **`client/framecutwarning.h`:**
   - `QString frameCutWarningText(int cut, int enabled)`: el texto de hoy, o vacío si `cut` es 0.
   - `frameCutWarning(const QList<const StreamBase*> &)` cuenta y llama a `frameCutWarningText()`.
   - Nuevo `frameCutWarning(const google::protobuf::RepeatedPtrField<OstProto::Stream> &streams)`: cuenta con `core().is_enabled()` y `StreamBase::framesCutByDrone(core())`, y llama a `frameCutWarningText()`.
3. **`client/portgroup.cpp`, `processStreamIdList()`:** dentro de `if (newPortContent->streams_size())`, antes de `addStream`, `logWarn(id(), portId, aviso)` si `frameCutWarning(newPortContent->streams())` no está vacío. Nada más cambia.
4. **Tests nuevos en `tests/tst_framelen.cpp`:**
   - `largestFrameLen` y `framesCutByDrone` comprueban también la función estática con el core de cada fila (`QCOMPARE` de la estática y de la de instancia);
   - `frameCutWarningOfProtos`: con un `OstProto::StreamConfigList` de tres streams (Fixed 20000 activo, Fixed 64 activo, Fixed 30000 desactivado), el aviso contiene `16388` y `1 of 2`; sin streams, o solo con el de 30000 desactivado, cadena vacía.
   - Rojo esperado: no compila, porque las funciones nuevas no existen.

El alcance de archivos no cambia.

## Informe del implementer, ronda 2

**Resultado: la corrección pedida está aplicada, a la espera de la revisión de Opus (no se declara aceptado).**

### Cambios
- `common/streambase.h/.cpp`: `static quint16 StreamBase::largestFrameLen(const OstProto::StreamCore &)` y `static bool StreamBase::framesCutByDrone(const OstProto::StreamCore &)` (con `saturateToQuint16`; modo desconocido = 64). Los métodos de instancia llaman a las estáticas con `*mCore`. Estática e instancia con el mismo nombre compilan sin problema con MSVC (son sobrecargas); no se renombró nada.
- `client/framecutwarning.h`: `frameCutWarningText(int cut, int enabled)` (vacío si `cut == 0`); la sobrecarga de `QList<const StreamBase*>` la usa; nueva sobrecarga de `google::protobuf::RepeatedPtrField<OstProto::Stream>` con `core().is_enabled()` y `StreamBase::framesCutByDrone(core())`.
- `client/portgroup.cpp`, `processStreamIdList()`: dentro de `if (newPortContent->streams_size())`, antes de `addStream`, `logWarn(id(), portId, cutWarning)` si `frameCutWarning(newPortContent->streams())` no está vacío.
- `tests/tst_framelen.cpp`: `largestFrameLen` y `framesCutByDrone` comprueban también la estática (helper `makeCore()`); test nuevo `frameCutWarningOfProtos`.

### Detalle
- Con las dos sobrecargas de `frameCutWarning`, `frameCutWarning({})` es ambigua (error C2668); el test de la ronda 1 pasó a `frameCutWarning(QList<const StreamBase*>())`. No cambia ninguna API.

### Comandos y resultados reales
- **Rojo:** `cmake --build --preset msvc-release --target tst_framelen` ->
  `tests\tst_framelen.cpp(419): error C2660: 'StreamBase::largestFrameLen': la función no acepta 1 argumentos`
  `tests\tst_framelen.cpp(464): error C2660: 'StreamBase::framesCutByDrone': la función no acepta 1 argumentos`
  `tests\tst_framelen.cpp(523): error C2664: 'QString frameCutWarning(const QList<const StreamBase *> &)': el argumento 1 no puede convertirse de 'const google::protobuf::RepeatedPtrField<OstProto::Stream>' a ...` (salida en `out\ost035-red2.txt`).
- **Primer intento tras implementar:** `tests\tst_framelen.cpp(494): error C2668: 'frameCutWarning': llamada ambigua a una función sobrecargada` (el `{}` de la ronda 1); corregido en el test.
- **Verde:** `.\out\build\msvc-release\tst_framelen.exe -o 'out\ost035-fl2.txt,txt'` -> `Totals: 67 passed, 0 failed, 0 skipped, 0 blacklisted, 9ms`.
- **Build completo:** `cmake --build --preset msvc-release` -> exit 0; `warning C|error`: 0 coincidencias.
- **ctest:** `ctest --preset msvc-release` -> `100% tests passed, 0 tests failed out of 35`.
- **Linter** (6 archivos de código): un hallazgo en líneas tocadas, `common/streambase.cpp:347 DEP-7` (el `qMax`, el mismo de la ronda 1, ahora en la estática); sin hallazgos en `framecutwarning.h`, `abstractport.cpp`, `tst_framelen.cpp` ni en las líneas nuevas de `portgroup.cpp`.
- **`git diff --check`:** sin salida, exit 0.
- **`git status --short`:** ` M client/portgroup.cpp`, ` M common/streambase.cpp`, ` M common/streambase.h`, ` M server/abstractport.cpp`, ` M tests/tst_framelen.cpp`, `?? client/framecutwarning.h`, `?? docs/ai/implementation-briefs/OST-035-drone-frame-cut-warning.md`.

### No ejecutado
- WSL y prueba en vivo (sesión con streams cortados: aviso en Logs al abrirla): los hace Opus.

## Revisión de Opus, ronda 2 (2026-12-09)
**Veredicto: PASS.**

### Diff
- **`common/streambase.h/.cpp`:** la lógica está en las dos funciones estáticas sobre el core, con `saturateToQuint16()`, como `frameLen()`, `frameLenMin()` y `frameLenMax()`. Los métodos de instancia las llaman con `*mCore`, así que no hay dos versiones que puedan separarse.
- **`client/framecutwarning.h`:** el texto está en un solo sitio (`frameCutWarningText()`), y las dos sobrecargas solo cuentan.
- **`client/portgroup.cpp`:** avisa en los dos caminos que envían streams a drone. El Apply (`when_configApply()`) usa los streams del puerto; la sesión (`processStreamIdList()`) usa los `OstProto::Stream` del archivo. Ninguno cambia lo que se envía ni el orden de las llamadas.
- **Corrección de Opus:** el comentario de `frameCutWarningText()` describía la sobrecarga de la lista. Opus lo reescribió y añadió uno a esa sobrecarga. Solo cambian comentarios.

### Comandos (salida real)
- **Windows**, tras tocar `client/portgroup.cpp`, `common/streambase.cpp`, `server/abstractport.cpp` y `tests/tst_framelen.cpp`:
  - `cmake --build --preset msvc-release`: rc 0, 21 unidades, sin avisos;
  - `ctest --preset msvc-release`: `100% tests passed, 0 tests failed out of 35`;
  - `tst_framelen.exe`: `Totals: 67 passed, 0 failed, 0 skipped, 0 blacklisted`.
- **WSL** (`linux-release`): build rc 0 (70 unidades), `all warnings/errors: 0`; `ctest` sin `DISPLAY` ni `WAYLAND_DISPLAY`, 35/35; `tst_framelen`: `Totals: 67 passed, 0 failed`.
- **Linter:** solo `common/streambase.cpp:347 DEP-7` (`qMax`), aceptado como en la ronda 1.
- `git diff --check`: limpio.

### qt-cpp-review
- Sin hallazgos.
- Las funciones nuevas son de solo lectura sobre el proto, sin memoria, hilos ni señales.
- `largestFrameLen() - kFcsSize` se evalúa en `int`, sin desbordamiento.
- El `switch` sobre el modo tiene `default`, como `frameLen()`.
- Recorrer los streams en cada Apply cuesta O(n); con los 10 000 streams de una importación es despreciable frente al RPC.
- **`qt-ui-design` del texto:**
  - va en Logs, como los demás avisos del Apply;
  - es inglés, como el resto de la GUI, y pasa por `tr()`;
  - dice qué pasa, cuántos streams y a qué tamaño;
  - no depende del plural.

## Prueba en vivo (2026-12-09)
**Condiciones:**
- Aprobada por el usuario ("Sí, sin tráfico (Recomendado)").
- `drone.exe -d -a 127.0.0.1` con `bin/drone.ini` `[PortList] Include=Adapter for loopback traffic capture`: escucha solo en `127.0.0.1:7878` y rechaza los 9 adaptadores que no son el loopback.
- La GUI abrió con `-c` una sesión generada: el puerto de loopback en modo secuencial con tres streams Fixed:
  - 20000 bytes, activo;
  - 1000 bytes, activo;
  - 30000 bytes, desactivado.
- Sin Start ni tráfico, y sin teclado ni ratón: solo UIA. La GUI se cerró con `WindowPattern.Close`.

**Resultado:**
- Al abrir la sesión, drone recibió `addStream`, `modifyStream` y `build` (`frame_len: 20000` y `frame_len: 30000` en su log). La pestaña de Logs pasó a "Logs - Warning(s)".
- Logs, leído por UIA: `Warning | 0-0 | Enabled streams with frames longer than 16388 bytes: 1 of 2. drone sends those frames cut to 16388 bytes (FCS included); their rates are still computed with the configured length`. Cuenta el stream de 20000 y no el de 30000, que está desactivado.
- **El botón Apply no se probó en vivo.** Seleccionar el puerto por UIA (`SelectionItemPattern`) seleccionó el port group en vez del puerto, y el botón solo aparece con un puerto actual, lo que con la GUI pide teclado o ratón. Ese camino llama al mismo helper que la sesión, con los streams del puerto, y lo cubren los tests de la sobrecarga de la lista.
- **Resultado: PASS** (camino de la sesión).
