# Brief de implementación — OST-202: userscripts en QuickJS-NG 0.18.0 con límites

- **Plan:** `docs/superpowers/plans/2026-12-16-ostinato-next-fase-s2-quickjs.md`, Tarea OST-202 (SEC-004, F-15)
- **Riesgo (§34.7):** alto. Es una dependencia nueva en C, una frontera de seguridad (código que llega por RPC a drone) y un cambio de motor.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase-s2`, rama `worktree-next-fase-s2`, base `b15830c` (OST-201)

## Objetivo

Los userscripts se ejecutan en QuickJS-NG 0.18.0, en la GUI y en drone, con un plazo de 1 s por entrada, 64 MiB de memoria y 256 KiB de pila por script, y sin acceso a archivos, red ni procesos. Los tests de OST-201 siguen en verde, salvo las dos filas de línea de la desviación aprobada, y QJSEngine desaparece de `common/userscript.*`. Qt Qml se quita en OST-203, no aquí.

## Comportamiento actual (evidencia: scout y lectura de Opus)

- **`common/userscript.cpp`:**
  - `:32-41`: `UserScriptContext` (QObject) con `QJSEngine engine`, `UserProtocol userProtocol`, `protocolValue` e `invoker`.
  - `:48-56`: `kInvokerSource`.
  - `:75-96`: `callProtocolFunction()`.
  - `:100-115`: `exceptionLineNumber()`.
  - `:119-130`: el constructor, con `newQObject` y `newQMetaObject`.
  - `:188-355`: las llamadas al enviar: `protocolId`, `fieldData(FrameValue)` (`:227-260`, tope `kMaxFrameValueSize` = 65535 con aviso y bytes `toInt() & 0xFF`), `protocolFrameSize` y `protocolFrameCksum`.
  - `:357-389`: `evaluateUserScript()`, `scriptContext()` (un contexto por hilo) y `releaseScriptContext()` (`deleteLater` si el hilo dueño vive).
  - `:391-400`: `warnSendTimeFailure()`, un `qWarning` por evaluación.
  - `:402-574`: `validateUserScript()`, que evalúa el programa con `this` global y llama a `protocol.<f>()` sin argumentos para las 4 funciones. Las 2 opcionales se saltan si no existen.
    - **Textos:** `<f> not set`, `<f> is not a function`, `<f> does not return an array|a number`.
    - **Línea por defecto:** `userScriptLineCount()`.
- **`common/userscript.h`:**
  - `:26-27`: incluye `<QJSEngine>` y `<QJSValue>`;
  - `:32-97`: `UserProtocol` (QObject, con `Q_PROPERTY`, `Q_ENUM`, `Q_FLAG` y los slots).
- **`common/userscriptconfig.cpp`:**
  - `:78-87`: `compileScript()` escribe `Error: %2: %3`;
  - `:105-108`: el Compile abre `QMessageBox::critical` con `"%1: %2"`.
- **Quién usa estas clases:**
  - `UserScriptProtocol` solo se usa en `common/protocolmanager.cpp:64,142-143`, `common/protocolwidgetfactory.cpp:56,166-167` (el formulario) y `tests/tst_userscript.cpp`;
  - `client/` y `server/` no incluyen QJS ni `userscript.h`.
- **`common/CMakeLists.txt`:**
  - `:120-129`: `target_link_libraries(ostproto PUBLIC protobuf Qt6::Core Network Xml Qml)`;
  - fuentes de userscript en `:41`, `:84` y `:115`.
- **QuickJS-NG 0.18.0** (`quickjs.h` del tag, revisado por Opus y el scout):
  - **`JSValue`:** en 64 bits es un struct de 16 bytes (`:327-330`; NaN-boxing solo si `INTPTR_MAX < INT64_MAX`, `:172-176`) y `JSValueConst` es `JSValue` (`:201-203`);
  - **refcount:** `JS_FreeValue` y `JS_DupValue` exportadas (`:868`, `:872`);
  - **runtime y contexto:** `JS_NewRuntime` `:511`, `JS_FreeRuntime` `:526`, `JS_NewContext` `:537` (con Date, Eval, RegExp, JSON, Proxy, MapSet, TypedArrays, Promise, WeakRef, AToB y `performance`; `quickjs.c:2894-2918`), `JS_FreeContext` `:538`, y `JS_SetContextOpaque`/`JS_GetContextOpaque` `:540-541`;
  - **límites:** `JS_SetMemoryLimit` `:515`, `JS_SetMaxStackSize` `:521`, `JS_UpdateStackTop` `:524`, y `typedef int JSInterruptHandler(JSContext *ctx, void *opaque);` con `JS_SetInterruptHandler(rt, cb, opaque)` `:1192-1193`;
  - **evaluación y excepciones:** `JS_Eval2(ctx, input, len, JSEvalOptions *)` `:1046` y `JSEvalOptions{version, eval_flags, filename, line_num}` con `JS_EVAL_OPTIONS_VERSION 1` (`:699-707`); `JS_GetException` `:840`, `JS_IsError` `:842`, `JS_IsUncatchableError` `:843` y `JS_IsException` `:808`;
  - **objetos y propiedades:** `JS_NewCFunction2` `:1372`, `JS_NewCFunctionData` `:1379`, `JS_DefinePropertyGetSet(ctx, obj, JSAtom, getter, setter, flags)` `:1066` (toma un `JSAtom`, no un `char *`) y `JS_DefinePropertyValueStr` `:1064`;
  - **arrays:** `JS_IsArray(val)` `:967` (sin `ctx`; solo arrays de verdad, no `Proxy`) y `JS_GetLength(ctx, obj, int64_t *)` `:1005`;
  - **conversiones:** `JS_ToInt32` `:880`, `JS_ToUint32` `:881-884`, `JS_ToBool` `:874`, `JS_ToCStringLen` `:906` y `JS_FreeCString` `:925`;
  - versión en `:1500-1503`; `extern "C"` en `:36-37`.
- **QuickJS-NG 0.18.0** (`quickjs.c`):
  - **interrupción:** el manejador se consulta cada 10 000 pasos (`:558`, `:8662-8679`); si devuelve distinto de 0, lanza `InternalError: interrupted` y lo marca como no capturable (`:8653-8657`);
  - **errores de memoria y pila:** `InternalError: out of memory` (`:8565-8574`; se puede capturar) y `RangeError: Maximum call stack size exceeded` (`:8576-8578`);
  - **`JS_FreeRuntime`** tiene `assert(list_empty(&rt->gc_obj_list))` (`:2700`). En Debug, un `JSValue` sin liberar aborta el proceso;
  - **línea del error:** los `Error` no tienen `lineNumber` propio. Solo hay `Function.prototype.lineNumber` (`:42771`), así que la línea sale del `stack`, con frames `    at f (userscript:3:11)` o `    at userscript:2:5` (`:8254-8306`);
  - **módulos:** sin cargador de módulos, `import()` rechaza con `ReferenceError: could not load module` (`:30808-30811`) en una promesa que nunca se ejecuta, porque no se llama a `JS_ExecutePendingJob`. Un `import` estático solo se acepta en un módulo (`:33003-33011`).
- **El CMake de QuickJS-NG:** C11 con extensiones (`:9-11`), `-funsigned-char` (`:109`), `/experimental:c11atomics` con MSVC (`:129`), `_GNU_SOURCE`, `WIN32_LEAN_AND_MEAN` y `_WIN32_WINNT=0x0601` (`:285-288`), y `qjs_sources` (`:273-278`).
- **Repo:**
  - `CMakeLists.txt:30`: `add_compile_options(/permissive- /Zc:__cplusplus /utf-8)`, que también llegaría al C;
  - `CMakePresets.json:80-81`: `linux-asan` solo instrumenta C++ (`CMAKE_CXX_FLAGS`), así que QuickJS no lleva sanitizer.

## Comportamiento deseado

### Build

- **`cmake/OstQuickJS.cmake`** (nuevo, con la cabecera GPL del repo como comentario):
  - descarga:
    ```cmake
    FetchContent_Declare(quickjs_ng
        URL https://github.com/quickjs-ng/quickjs/archive/refs/tags/v0.18.0.tar.gz
        URL_HASH SHA256=28bcd89aa3683fd2a946537e5ce3f11cc46b5cbf3383c7561aaef3df5ff9f1dd
        SOURCE_SUBDIR ost-no-cmake)
    FetchContent_MakeAvailable(quickjs_ng)
    ```
    El `SOURCE_SUBDIR` no existe, así que CMake solo descarga y no ejecuta el CMake de QuickJS-NG.
  - **`add_library(ostquickjs STATIC ...)`** con `quickjs.c`, `libregexp.c`, `libunicode.c` y `dtoa.c` de `${quickjs_ng_SOURCE_DIR}`:
    - `C_STANDARD 11`, `C_STANDARD_REQUIRED ON` y `C_EXTENSIONS ON`;
    - definiciones PRIVATE: `_GNU_SOURCE` y, en `WIN32`, `WIN32_LEAN_AND_MEAN` y `_WIN32_WINNT=0x0601`;
    - opciones PRIVATE: con MSVC, `/experimental:c11atomics` y `/W0`; si no, `-funsigned-char` y `-w`;
    - `target_include_directories(ostquickjs PUBLIC ${quickjs_ng_SOURCE_DIR})`;
    - fuera de `WIN32`, `target_link_libraries(ostquickjs PRIVATE m ${CMAKE_DL_LIBS} Threads::Threads)`, con `find_package(Threads REQUIRED)`;
    - `set(OST_QUICKJS_LICENSE_FILE ${quickjs_ng_SOURCE_DIR}/LICENSE PARENT_SCOPE)`, o una variable normal si se incluye con `include()`.
- **`CMakeLists.txt`:**
  - `project(ostinato VERSION 1.3.0 LANGUAGES C CXX)`;
  - `include(cmake/OstQuickJS.cmake)` junto a `include(cmake/OstRust.cmake)`;
  - en el bloque de instalación de Windows, `install(FILES ${OST_QUICKJS_LICENSE_FILE} DESTINATION . RENAME LICENSE-QuickJS-NG.txt)`;
  - si MSVC avisa de opciones de C++ en los `.c` (`/permissive-`, `/Zc:__cplusplus`), esas dos van con `$<$<COMPILE_LANGUAGE:CXX>:...>` en la línea 30, y `/utf-8` queda para los dos lenguajes.
- **`common/CMakeLists.txt`:** `target_link_libraries(ostproto PRIVATE ostquickjs)`. `Qt6::Qml` se queda hasta OST-203.

### `common/userscript.h`

- Fuera `<QJSEngine>` y `<QJSValue>`, y no incluye `quickjs.h`; basta la declaración adelantada de `UserScriptContext`.
- **`UserProtocol`** deja de ser `QObject`: fuera `Q_OBJECT`, `Q_PROPERTY`, `Q_ENUM`, `Q_FLAG` y `public slots`. Conserva los mismos enums y valores, y los mismos métodos, con `setName(const QString &)`.
- `UserScriptProtocol` no cambia su interfaz pública.

### `common/userscript.cpp`

- **Constantes:**
  - `kScriptTimeLimitMs = 1000`;
  - `kScriptMemoryLimit = 64 * 1024 * 1024`;
  - `kScriptStackLimit = 256 * 1024`;
  - `kMaxFrameValueSize` sigue en 65535.
- **Textos:** `"Script stopped after %1 ms (time limit)"` y `"Script stopped: out of memory (limit %1 MiB)"`, rellenados con las constantes.
- **`UserScriptContext`** (clase normal, no `QObject`) es dueño de:
  - `JSRuntime *rt` y `JSContext *ctx`;
  - `UserProtocol userProtocol`;
  - `JSValue protocolObj`;
  - `QThread *owner`, el hilo de creación;
  - `QDeadlineTimer deadline`;
  - `int depth`, la profundidad de entradas;
  - `enum class Stop { None, TimeLimit, MemoryLimit } stop`.
- **Construcción:**
  - `JS_NewRuntime`, `JS_SetMemoryLimit`, `JS_SetMaxStackSize`, `JS_SetInterruptHandler(rt, handler, this)`, `JS_NewContext` y `JS_SetContextOpaque(ctx, this)`;
  - el objeto `protocol` y el objeto `Protocol` se ponen en el global con `JS_SetPropertyStr`.
- **Destrucción**, en orden: `JS_FreeValue(protocolObj)`, `JS_FreeContext` y `JS_FreeRuntime`. Todo `JSValue` creado se libera exactamente una vez.
- **El manejador:** si `depth > 0` y `deadline.hasExpired()`, pone `stop = TimeLimit` y devuelve 1; si no, 0.
- **Entrada (RAII, por ejemplo `class ScriptEntry`):**
  - en la más externa (`depth == 0`): `deadline = QDeadlineTimer(kScriptTimeLimitMs)`, `stop = None` y `JS_UpdateStackTop(rt)`;
  - siempre: `++depth`; al salir, `--depth`.
  - **Una entrada anidada no toca el plazo ni la pila.** Pasa cuando el script llama a C++ (por ejemplo `protocolFrameHeaderCksum`), y ese C++ vuelve a llamar al mismo script (`protocolFrameSize` de UDP). Así un script anidado no alarga el plazo ni gana pila.
  - Una entrada es una validación completa, o una llamada al enviar más la conversión de su resultado en C++.
- **`protocol`:**
  - **3 propiedades de acceso**, con `JS_DefinePropertyGetSet` y un `JSAtom` liberado después:
    - `name`: lee `UserProtocol::name()` como string; escribe con `JS_ToCStringLen` de UTF-8 a `QString`;
    - `protocolFrameSizeVariable`: booleano, que escribe con `JS_ToBool`;
    - `protocolFrameVariableCount`: entero, que escribe con `JS_ToInt32`.
  - **13 métodos:** los 12 de "Contexto" en el plan, más `setName`, que convierte con ToString.
    - Se crean con `JS_NewCFunction2`, o con `JS_NewCFunctionData` si hace falta.
    - Reciben el `UserProtocol` por `JS_GetContextOpaque(ctx)`, nunca por `this`: así siguen funcionando si se copian a una variable.
    - Los argumentos se convierten con `JS_ToInt32`; si falta uno, vale `undefined`, es decir 0, igual que el valor por defecto de hoy. Si una conversión lanza, el método devuelve `JS_EXCEPTION`.
    - Los resultados: `quint32` con `JS_NewUint32`, `int` con `JS_NewInt32` y `bool` con `JS_NewBool`.
- **`Protocol`:** un objeto con las 8 constantes, con `JS_DefinePropertyValueStr` y `JS_NewInt32`.
- **Programa:**
  - se evalúa con `JS_Eval2` y `{JS_EVAL_OPTIONS_VERSION, JS_EVAL_TYPE_GLOBAL, "userscript", 1}`;
  - el texto va en UTF-8: un `QByteArray` de `toUtf8()` sirve, porque QuickJS exige que `input[len]` sea `'\0'`;
  - **cada evaluación (`evaluateUserScript()`) crea un contexto nuevo:** libera el anterior y valida en el nuevo. Así los globales de un programa anterior no siguen vivos y un runtime que se quedó sin memoria no se reutiliza. `scriptContext()` sigue creando uno si el hilo actual no es `owner`.
- **Llamadas:**
  - con `JS_Call`, en una entrada;
  - en la validación, `this = protocolObj` y sin argumentos, como hoy `protocol.<f>()`;
  - al enviar, `this = undefined` y los argumentos de hoy, como el `apply(undefined, args)` del invoker;
  - las funciones se leen del objeto `protocolObj` que guarda C++, no del global: un script que reasigna `protocol` no cambia nada;
  - `kInvokerSource` desaparece, porque `JS_Call` ya devuelve `JS_EXCEPTION` con cualquier valor lanzado.
- **Excepción**, una función común:
  - `JS_GetException`;
  - si `stop == TimeLimit`, el texto de plazo y la línea 0;
  - si no, si es un `Error` cuyo `message` es `"out of memory"`, `stop = MemoryLimit`, el texto de memoria y la línea 0;
  - si no, el texto es el ToString del valor. Si el ToString lanza a su vez, se libera esa excepción y el texto es `"uncaught exception"`;
  - la línea es la del primer `userscript:(\d+):` en el `stack` si es un `Error`; si no, 0;
  - **todo dentro de la entrada:** el ToString de un objeto hostil también tiene plazo.
- **Validación:**
  - los mismos pasos, textos y saltos que hoy, en una sola entrada;
  - un error de "not set", "is not a function" o "does not return" deja la línea en `userScriptLineCount()`, como hoy.
- **Al enviar:**
  - **`FrameValue`:**
    - `JS_IsArray`;
    - `JS_GetLength`, con su excepción comprobada;
    - el tope de 65535 con el aviso de hoy;
    - cada elemento con `JS_GetPropertyUint32` y `JS_ToInt32`, comprobando la excepción en cada uno, y `& 0xFF`;
    - **cualquier excepción:** aviso (`warnSendTimeFailure`) y `QByteArray()`.
  - **`protocolFrameSize`:** `JS_IsNumber` y `JS_ToInt32`.
  - **`protocolFrameCksum` y `protocolId`:** `JS_IsNumber` y `JS_ToUint32`, con las mismas reservas de hoy.
- **Desactivar:**
  - si una entrada al enviar termina con `stop` distinto de `None`: `isScriptValid_ = false`, `errorText_` con el texto, `errorLineNumber_ = 0` y el aviso de una vez, que contiene `time limit` o `out of memory`;
  - las llamadas siguientes ven `!isScriptValid_` y devuelven la reserva sin ejecutar JS;
  - solo vuelve a evaluarse con `setFieldData`/`protoDataCopyFrom`;
  - un script desactivado sigue desactivado si se usa desde otro hilo, porque el `if (!isScriptValid_)` va antes de `scriptContext()`, como hoy.
  - Una excepción normal al enviar, como `throw` en un índice, avisa y devuelve la reserva, pero el script sigue válido, como hoy.
- **`releaseScriptContext()`:** `delete context_` en el hilo actual, sin `deleteLater`. QuickJS no exige el hilo dueño, y nadie más usa ese contexto.

### `common/userscriptconfig.cpp`

- Si `userScriptErrorLineNumber() <= 0`: la etiqueta dice `Error: %1` (texto escapado) y el diálogo dice solo el texto. Si no, como hoy.

### `packaging/make_sbom.py`

- **Paquete `SPDXRef-Package-QuickJS-NG`**, imitando qhexedit2 (`:560-566`):
  - nombre `QuickJS-NG`, licencia `MIT` y relación `STATIC_LINK` desde el paquete raíz;
  - la versión y el SHA-256 se leen de `cmake/OstQuickJS.cmake` con `_read_text` y `_exactly_one` (`:114-126`): `quickjs/archive/refs/tags/v(\d+\.\d+\.\d+)\.tar\.gz` y `URL_HASH SHA256=([0-9a-f]{64})`;
  - `downloadLocation` es la URL del tarball, con su checksum SHA256.
- `LICENSE-QuickJS-NG.txt` debe aparecer en la lista de archivos de la distribución (`dist_files`). Si `dist_files` ya recorre la carpeta, no hay que tocar nada.

### `docs/next/DEPENDENCIES.md`

- Una fila: QuickJS-NG 0.18.0, MIT, por FetchContent con SHA-256, enlazada en `ostproto` (está en `ostinato` y en `drone`), con el motivo (SEC-004 y F-15).

## Tests (`tests/tst_userscript.cpp`)

Los de OST-201 no cambian, salvo:
- `nonErrorThrowInFunctionIsDetected` y `nonErrorThrowAtTopLevelReportsLine` esperan la línea **0**; el texto sigue conteniendo `42` y `texto`. Es la desviación 3, aprobada.
- Si `scriptSurface` fijó en OST-201 algo propio de QJSEngine que no es parte del contrato, se comenta aquí y en el informe antes de cambiarlo.

Tests nuevos:
1. **`infiniteLoopTimesOut`**: con `while (true) {}`, `isScriptValid()` es false, tarda menos de 2000 ms, el texto es igual a `Script stopped after 1000 ms (time limit)` y la línea es 0.
2. **`timeoutCannotBeCaught`**, dos filas: `try { while (true) {} } catch (e) {}` y `try { while (true) {} } finally { protocol.name = 'x'; }`. Las dos dan lo mismo que el anterior.
3. **`sendTimeHangDisablesScript`**:
   - en un `QThread` de trabajo (patrón de `usableFromAnotherThread`), con un script válido cuyo `protocolFrameValue` hace `if (index == 7) while (true) {}`;
   - `fieldData(FrameValue, 7)` es vacío, en menos de 2 s, con `QTest::ignoreMessage(QtWarningMsg, QRegularExpression("time limit"))`;
   - después, `isScriptValid()` es false;
   - 1000 llamadas a `fieldData(FrameValue, i)` tardan menos de 500 ms en total y son vacías;
   - un `setProgram` nuevo lo deja válido.
4. **`memoryLimitStopsScript`**:
   - en la validación, `var a = []; for (;;) a.push('x'.repeat(1 << 20));` deja el script inválido, con el texto `Script stopped: out of memory (limit 64 MiB)`;
   - al enviar, lo mismo dentro de `protocolFrameValue` para un índice: vacío, aviso con `out of memory` y desactivado.
5. **`deepRecursionInWorkerThread`**: `function f() { return f(); }`, llamada en `protocolFrameValue`, en el hilo principal y en un `QThread` con la pila por defecto: inválido, con un texto que no está vacío y sin caída.
6. **`hostileResultConversionIsBounded`** con `_data`, tres filas:
   - `getter-hangs`: `var a = [0]; Object.defineProperty(a, 0, { get: function () { while (true) {} } });` en `index == 1`, y vacío con un aviso de `time limit` en menos de 2 s;
   - `length-throws`: `new Proxy([1, 2], { get: function (t, k) { if (k === 'length') throw new Error('len'); return t[k]; } })`, que da vacío. Como `JS_IsArray` no acepta un Proxy, el aviso dice `did not return an array`, o el error, según lo que pase: el test fija lo que pasa y el informe lo anota;
   - `proxy`: `new Proxy([1, 2, 3, 4], {})` da `01 02 03 04` o vacío, nunca se cae, y el informe anota cuál.
7. **`catastrophicRegexTimesOut`**: `protocolFrameValue` hace `/(a+)+$/.test('a'.repeat(30) + '!')` y la validación da el texto de plazo en menos de 2 s.
8. **`noHostAccess`**:
   - `protocol.name` con `typeof std`, `typeof os`, `typeof print`, `typeof console`, `typeof scriptArgs`, `typeof require` y `typeof process`, unidos por comas: los 7 son `undefined`;
   - un programa que empieza por `import * as os from 'os';` no es válido, con un `SyntaxError` en el texto y la línea 1;
   - un programa válido que además llama a `import('os')` y `Promise.resolve().then(function () {})` sigue válido, y al destruirse no aborta en Debug: los jobs pendientes se liberan.
9. **`nestedScriptCallKeepsOneDeadline`**:
   - en una pila mac, eth2, ip4, udp (con la longitud calculada y el checksum fijo), userScript y payload, `protocolFrameValue` llama a `protocol.protocolFrameHeaderCksum(index, Protocol.CksumIp)`. Eso calcula el UDP, que pide `protocolFrameSize` del mismo script: es una llamada anidada;
   - con un contador global, el test comprueba que la llamada anidada pasó;
   - una segunda fila hace que `protocolFrameSize` anidado se cuelgue: `fieldData(FrameValue, 1)` vuelve vacío en menos de 1500 ms, porque el plazo es uno solo y no dos, y el script queda desactivado.
10. **`limitsArePerThreadContext`**:
    - `usableFromAnotherThread` sigue pasando;
    - un cuelgue en el contexto del hilo de trabajo se para en menos de 2 s;
    - un script desactivado en un hilo sigue desactivado si se usa desde otro, sin otro segundo de espera, y un `setProgram` desde ese hilo lo deja válido.

## Alcance permitido

- **Crear:** `cmake/OstQuickJS.cmake`.
- **Modificar:** `CMakeLists.txt`, `common/CMakeLists.txt`, `common/userscript.h`, `common/userscript.cpp`, `common/userscriptconfig.cpp`, `tests/tst_userscript.cpp`, `packaging/make_sbom.py` y `docs/next/DEPENDENCIES.md`.

## Fuera de alcance

- Quitar `Qt6::Qml`, `find_package(... Qml)` o las opciones de windeployqt: es OST-203.
- Cambiar `CMakePresets.json`.
- `quickjs-libc`, `qjs` y `qjsc`, y cualquier módulo `std`/`os`.
- `JS_ExecutePendingJob`, cargadores de módulos o `JS_SetModuleLoaderFunc`.
- Límites configurables.
- Otros archivos fuera de la lista.

## Interfaces y compatibilidad

- **C++/Qt/API:** `UserScriptProtocol` igual. `UserProtocol` ya no es `QObject`; solo lo usa `userscript.cpp`.
- **Protobuf, sesiones y PCAP:** sin cambios. Una sesión con un script se abre igual.
- **Scripts:** los mismos nombres, tipos y conversiones (los fija OST-201). Cambia que un `throw` de algo que no es un `Error` no da línea, y que los globales no sobreviven a una nueva evaluación.
- **Windows:** MSVC C11 con `/experimental:c11atomics`. La licencia se instala como `LICENSE-QuickJS-NG.txt`.
- **Linux:** GCC 13 y Clang 18, enlazando `m`, `dl` y `pthread`.

## Dependencias y licencia

- **Nueva:** QuickJS-NG 0.18.0 (tag `v0.18.0`, commit `d7215b0ad3fc2c562e8317fd9bca058fd4863804`).
- **Origen:** `https://github.com/quickjs-ng/quickjs/archive/refs/tags/v0.18.0.tar.gz`, descargado por CMake con `URL_HASH SHA256=28bcd89aa3683fd2a946537e5ce3f11cc46b5cbf3383c7561aaef3df5ff9f1dd` (910 210 bytes).
- **Licencia:** MIT, compatible con GPL-3.0-or-later. Sin dependencias transitivas: es C puro y solo necesita `libm`.
- **Aprobación:** el usuario aprobó la dependencia y su descarga con el plan ("Sí, apruebo"). Este brief también necesita su aprobación (riesgo alto).

## Pasos

1. **Hecho por Opus el 2026-12-17:**
   - descargó el tarball: 910 210 bytes, SHA-256 `28bcd89aa3683fd2a946537e5ce3f11cc46b5cbf3383c7561aaef3df5ff9f1dd`;
   - el tag `v0.18.0` apunta al commit `d7215b0`, y `quickjs.h` y `quickjs.c` coinciden byte a byte con los revisados;
   - `LICENSE` es MIT;
   - la 0.18.0 sigue siendo la última release;
   - los 10 avisos de GitHub afectan a versiones anteriores a la 0.16.0 y están corregidos desde entonces.

   Las fuentes de dentro (`quickjs.c`) incluyen cabeceras de la raíz del tarball (`builtin-*.h`, `cutils.h`, `list.h`...): por eso el include es `${quickjs_ng_SOURCE_DIR}`.
2. **Tests que fallan:** escribir los cambios y los 10 tests nuevos, y ver que fallan con QJSEngine (por los límites y por la línea 0), con la salida real.
3. **Implementar:** el CMake, el motor, `userscriptconfig.cpp`, el SBOM y DEPENDENCIES.
4. **Builds y tests:**
   - Windows `msvc-release` y `msvc-debug`, y en WSL `linux-release`, `linux-clang-release` y `linux-asan` (con `CARGO_TARGET_DIR=out/cargo/linux`): 43/43 en las cinco;
   - `tst_userscript` entero en PASS, con su salida;
   - sin avisos nuevos del compilador en el código del repo; los de QuickJS están apagados con `/W0` y `-w`;
   - en `msvc-debug`, el `assert` de `JS_FreeRuntime` hace de comprobación de fugas: no puede saltar en ningún test.
5. **Medida:** `OST_USERSCRIPT_TIMING=1 tst_userscript.exe frameValueTiming` en `msvc-release`, comparado con la base de QJSEngine de OST-201: 673-776 ms en Windows y 558-563 ms en Linux por 100 000 llamadas. Si QuickJS es más de 5 veces más lento, Opus se lo dice al usuario antes del commit.
6. **Distribución:** `cmake --install out/build/msvc-release --prefix out/release-dist/ost202-check` deja `LICENSE-QuickJS-NG.txt` junto a `COPYING`. Después, `python packaging/make_sbom.py out/release-dist/ost202-check 1.3.0-custom.dev <HEAD> out/release-dist/ost202.spdx.json --qt-prefix C:/Qt/6.12.1/msvc2022_64 --vcpkg-installed vcpkg_installed/x64-windows-static-md` termina con 0 y el JSON tiene QuickJS-NG 0.18.0, MIT y `STATIC_LINK`.
7. **No hacer commit.** El informe lleva el `git diff --stat`, las salidas y cualquier desviación.

## Criterios de aceptación

- [ ] Los 10 tests nuevos y los de OST-201, en PASS en las cinco configuraciones, con la salida de `tst_userscript` en el informe.
- [ ] ctest 43/43 en las cinco.
- [ ] Ni `QJSEngine` ni `QJSValue` en `common/userscript.*` (`git grep`).
- [ ] La cifra de `frameValueTiming` frente a la de OST-201.
- [ ] `LICENSE-QuickJS-NG.txt` instalado y QuickJS-NG en el SBOM.
- [ ] Ningún archivo fuera del alcance; LF y la cabecera GPL en el archivo nuevo.
- [ ] Comandos de test exactos y resultados reales en el informe.

## Riesgos y rollback

- **`quickjs.h` choca con MSVC C++20 o con una macro de Windows o de Qt:** se incluye solo en `userscript.cpp`. Si no basta, un shim C mínimo (`common/quickjsshim.c`), anotado en el informe.
- **Avisos de MSVC por opciones de C++ en los `.c`:** el `$<COMPILE_LANGUAGE:CXX>` de la línea 30.
- **Una fuga de `JSValue`:** el `assert` en Debug. Se corrige antes de informar.
- **La interrupción deja el runtime inservible:** por eso cada evaluación crea un contexto nuevo, y un script desactivado no vuelve a entrar.
- **Rollback:** `git checkout -- <archivos>` y borrar `cmake/OstQuickJS.cmake`. La descarga queda en `out/build/*/_deps`.

## Aprobaciones

- **Revisión de Opus:** pendiente.
- **Aprobación del usuario:** aprobada ("Sí, apruebo", 2026-12-17). Incluye los dos cambios sobre el plan: el script desactivado sigue así en otro hilo, y el error de memoria se puede capturar.
