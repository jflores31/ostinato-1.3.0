# Fase S2 de Ostinato Next: userscripts en QuickJS-NG con sandbox — plan de implementación

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking. En este repo el ciclo es el de `CLAUDE.md` ("AI workflow"): scout Haiku → brief → aprobación → implementer Sonnet con TDD → revisión de Opus → commit y log.

**Goal:** los userscripts (protocolo UserScript, en la GUI y en drone) se ejecutan en QuickJS-NG 0.18.0, con límite de tiempo, de memoria y de pila, y sin acceso a archivos, red ni procesos. Los scripts de hoy siguen funcionando igual, y Qt Qml deja de enlazarse.

**Architecture:** `common/userscript.cpp` cambia de motor sin cambiar de forma.
- `UserScriptContext` guarda un `JSRuntime` y un `JSContext` de QuickJS por protocolo y por hilo, como hoy guarda un `QJSEngine`.
- El objeto `protocol` y la tabla `Protocol` se exponen con la API C de QuickJS en vez de `newQObject`/`newQMetaObject`.
- Un plazo por entrada (la validación entera, o una llamada al enviar con la lectura de su resultado) lo hace cumplir el manejador de interrupción.
- QuickJS-NG se compila como biblioteca estática propia (`ostquickjs`), sin `quickjs-libc`, a partir del tarball de la release, que CMake descarga con su SHA-256 fijado (como Corrosion).

**Tech Stack:** C++20, C11, QuickJS-NG 0.18.0, CMake `FetchContent`, Qt 6.12.1 (Core, Test), Qt Test + CTest.

**Spec:**
- Plan maestro de la sesión de orquestación (`revisa-todo-el-c-digo-structured-milner.md`, en la carpeta de planes de Claude Code, fuera del repo): tabla "Fase S2" (`:295-300`), fila S2 (`:361`), `userscript` fuera de la reescritura en Rust (`:377`).
- Plan maestro v1.8 (`D:\Proyectos\ostinato-next-orchestrator-kit\Plan_Maestro_Ostinato_Next_2026_v1.8.docx`):
  - §24.3: QuickJS-NG 0.18.0 en vez del pin 0.15.1 de hhubb22, con pruebas de compatibilidad;
  - SEC-004: scripts restringidos, con límite de tiempo y memoria y sin archivos ni red por defecto;
  - F-15: un adaptador QuickJS-NG 0.18 que conserve la API del usuario, con su comportamiento probado.
- Hallazgos: `docs/next/FINDINGS-1.3.0.md:27` (F-15 parcial) y `docs/next/SECURITY_MODEL.md` (userscripts sin límites).

## Contexto

Desde el port a Qt 6 los userscripts corren en `QJSEngine` (`common/userscript.cpp:37`, commit `907649e`):
- **Sin límites:** no hay límite de tiempo, de memoria ni de pila. Un `while (true) {}` cuelga para siempre el hilo que evalúa el script.
- **En la GUI**, ese hilo es el de la GUI: `UserScriptConfigForm::compileScript()` (`common/userscriptconfig.cpp:70-90`) y `protoDataCopyFrom()` al abrir una sesión.
- **En drone**, es el hilo del cliente RPC (`rpc/rpcserver.cpp:65-69`):
  - `modifyStream` → `protoDataCopyFrom()` evalúa el script;
  - `updatePacketList()` (`server/myservice.cpp:462`, `:829`) → `frameValue()` (`server/abstractport.cpp:390`, `:660`, `:766`) lo llama por cada paquete, con el puerto bloqueado.
- **Riesgo:** quien pueda hablar con drone (con el token, si lo hay) puede dejar un hilo y un puerto bloqueados para siempre, o agotar la memoria del PC.

El contrato que ven los scripts (`common/userscript.h:32-97`):
- **`protocol`** tiene:
  - las propiedades `name`, `protocolFrameSizeVariable` y `protocolFrameVariableCount`;
  - los métodos `reset`, `isProtocolFrameSizeVariable`, `setProtocolFrameSizeVariable`, `setProtocolFrameVariableCount`, `payloadProtocolId`, `protocolFrameOffset`, `protocolFramePayloadSize`, `isProtocolFramePayloadValueVariable`, `isProtocolFramePayloadSizeVariable`, `protocolFramePayloadVariableCount`, `protocolFrameHeaderCksum` y `protocolFramePayloadCksum`.
- **`Protocol`** tiene las constantes `ProtocolIdLlc`, `ProtocolIdEth`, `ProtocolIdIp`, `ProtocolIdTcpUdp`, `CksumIp`, `CksumIpPseudo`, `CksumTcpUdp` e `IncludeCksumField`.
- **Las funciones que escribe el usuario:**
  - `protocolFrameValue` (obligatoria, devuelve un array) y `protocolFrameSize` (obligatoria, devuelve un número);
  - `protocolFrameCksum` y `protocolId` (opcionales, devuelven un número).
- **Lo que hay en el repo:** no hay scripts de ejemplo ni guía de usuario. El único test es `tests/tst_userscript.cpp`, con 11 casos (errores, enums, hilos y truncado, pero ni tiempo ni memoria).

Lo que dice QuickJS-NG 0.18.0 (comprobado en `quickjs.h` y `quickjs.c` del tag `v0.18.0`, commit `d7215b0`):
- **Límites:** tiene `JS_SetMemoryLimit`, `JS_SetMaxStackSize`, `JS_UpdateStackTop` y `JS_SetInterruptHandler`. El manejador también lo consultan las expresiones regulares (`lre_check_timeout`, `quickjs.c:49712`), y la interrupción no la puede atrapar un `catch`.
- **Pila:** la pila de JS por defecto es de 1 MiB (`JS_DEFAULT_STACK_SIZE`), lo mismo que la de un hilo de drone en Windows: el build no fija `/STACK` y `QThread` usa la del sistema. Con el valor por defecto, una recursión infinita desbordaría la pila del hilo antes de que QuickJS la parase.
- **Líneas de error:** solo los objetos `Error` guardan dónde se lanzaron (`quickjs.c:8155-8190`, `18048`). En un `throw 42` o un `throw 'texto'`, la línea no se puede saber.
- **Archivos, red y procesos** están solo en `quickjs-libc` (los módulos `std` y `os`), que no se compila.

## Global Constraints

- **QuickJS-NG 0.18.0** (tag `v0.18.0`, commit `d7215b0ad3fc2c562e8317fd9bca058fd4863804`, licencia MIT):
  - **Descarga:** `FetchContent_Declare(quickjs_ng URL https://github.com/quickjs-ng/quickjs/archive/refs/tags/v0.18.0.tar.gz URL_HASH SHA256=<el de OST-202, paso 1> SOURCE_SUBDIR ost-no-cmake)`. `SOURCE_SUBDIR` apunta a una carpeta sin `CMakeLists.txt`, así que CMake solo descarga y no ejecuta el CMake de QuickJS-NG, que añade opciones globales y seis ejecutables.
  - **Target** `ostquickjs` (STATIC, C11), en `cmake/OstQuickJS.cmake`, con las fuentes `quickjs.c`, `libregexp.c`, `libunicode.c` y `dtoa.c`: la lista `qjs_sources` de su `CMakeLists.txt:273-278`, sin `quickjs-libc.c`.
  - **Definiciones:** `_GNU_SOURCE`; en Windows, `WIN32_LEAN_AND_MEAN` y `_WIN32_WINNT=0x0601`.
  - **Opciones de compilación:** con MSVC, `/experimental:c11atomics` y `/W0`; con GCC y Clang, `-funsigned-char` y `-w`.
  - **Enlace:** `m`, `${CMAKE_DL_LIBS}` y `Threads::Threads` fuera de Windows. El directorio de las fuentes se publica como include PUBLIC.
- **`project(ostinato ... LANGUAGES C CXX)`.**
- **Límites**, como constantes en `common/userscript.cpp`:
  - `kScriptTimeLimitMs = 1000`: el plazo de una entrada. Una entrada es una evaluación completa (`validateUserScript()`, con el programa y las cuatro funciones) o una llamada al enviar (`protocolFrameValue`, `protocolFrameSize`, `protocolFrameCksum`, `protocolId`), incluida la conversión de su resultado en C++.
  - `kScriptMemoryLimit = 64 MiB` por runtime (`JS_SetMemoryLimit`).
  - `kScriptStackLimit = 256 KiB` (`JS_SetMaxStackSize`), con `JS_UpdateStackTop()` antes de cada entrada.
- **Un script que agota el plazo o la memoria queda desactivado:**
  - `isScriptValid_` pasa a false y el texto de error se fija;
  - el aviso sale una vez;
  - las llamadas siguientes devuelven el valor de reserva sin ejecutar JS, hasta que el script se evalúe de nuevo (al editarlo, con `protoDataCopyFrom()` o al pasar a otro hilo).
  - Así, un script que se cuelga cuesta un plazo, no un plazo por paquete.
- **Textos de error:**
  - **plazo:** `Script stopped after 1000 ms (time limit)`;
  - **memoria:** `Script stopped: out of memory (limit 64 MiB)`;
  - **pila:** el `RangeError`/`InternalError` de QuickJS tal cual.
- **Globales del script:** solo los built-ins de `JS_NewContext()`, más `protocol` y `Protocol`. No hay `std`, `os`, `print`, `console`, `scriptArgs` ni cargador de módulos: `import()` falla.
- **Hilos:** un runtime y un contexto por `UserScriptProtocol` y por hilo, como hoy (`userscript.cpp:365-376`). Un contexto viejo se libera en el hilo actual: QuickJS no exige el hilo dueño para `JS_FreeRuntime`, así que ya no hace falta `deleteLater()`.
- **Contrato del script sin cambios:** los nombres y tipos de "Contexto" (lo que fije `scriptSurface`; los miembros heredados de `QObject`, como `objectName`, `deleteLater` o `destroyed`, no son parte del contrato y desaparecen), las conversiones (`ToInt32` de cada byte & 0xFF, tope de 65535 bytes con aviso) y los textos de validación de hoy (`... not set`, `... is not a function`, `... does not return an array|a number`).
- **Línea de error:**
  - de un `Error` o de un error de sintaxis, la del primer marco del programa del usuario en su `stack`;
  - de un valor lanzado que no es un `Error`, 0 (desconocida). La GUI no escribe la línea cuando es 0.
- **Repositorio:**
  - trabajo en el worktree `next-fase-s2` (rama `worktree-next-fase-s2`, desde `main` `acda89e`);
  - un commit por tarea; sin push, PR, tag ni release sin aprobación. No hay release hasta el final del proyecto;
  - commits en inglés; archivos nuevos con la cabecera GPL del repo.
- **Tests:** Qt Test + CTest, con el mismo número de ejecutables (43). Un test que nunca se ejecutó no cuenta como pasado.

## Review Focus

Entradas que el spec implica y que ningún test cubría; cada una tiene su test en OST-202:
1. **Un bucle infinito dentro de `try`/`catch` o `try`/`finally`:** se para igual, porque la interrupción no se puede atrapar. Test `timeoutCannotBeCaught`.
2. **Un script válido que se cuelga en drone para un índice concreto**, desde un hilo de trabajo: `fieldData(FrameValue, 7)` vuelve vacío en menos de 2 s, avisa una vez, y las 1000 llamadas siguientes vuelven sin esperar. Test `sendTimeHangDisablesScript`.
3. **Un resultado hostil que ejecuta JS mientras C++ lo convierte** (un getter en un elemento o en `length` que no termina o que lanza, o un `Proxy` como array): lo cubre el mismo plazo, y nunca se cuelga ni se cae. Test `hostileResultConversionIsBounded`.
4. **Una recursión infinita en un `QThread` con la pila de 1 MiB de Windows:** da un error, no se cae. Test `deepRecursionInWorkerThread`.
5. **Una expresión regular con backtracking catastrófico** (`/(a+)+$/.test('a'.repeat(30) + '!')`): la para el plazo. Test `catastrophicRegexTimesOut`.

## Patrones a imitar

| Categoría | Fuente | Patrón |
|---|---|---|
| Dependencia descargada | `cmake/OstRust.cmake:9-26` | `FetchContent_Declare(... URL .../archive/refs/tags/vX.tar.gz URL_HASH SHA256=...)` |
| Errores del script | `common/userscript.cpp:402-574` | `isScriptValid_`, `errorText_` y `errorLineNumber_`; reserva en `AbstractProtocol` |
| Avisos al enviar | `common/userscript.cpp:391-400` | `warnSendTimeFailure()`: un `qWarning` por evaluación |
| Tests | `tests/tst_userscript.cpp:21-227` | `setProgram()`, `QTest::ignoreMessage`, hilo de trabajo con `invokeMethod(..., BlockingQueuedConnection)` |
| Pila de protocolos en un test | `tests/tst_streamcount.cpp:297-333` | `OstProto::Stream` con la lista de `protocol_id` |
| Medida opcional | `tests/tst_pcapexport.cpp` (`saveTiming`) | se salta sin la variable de entorno |
| SBOM de un componente C | `packaging/make_sbom.py:61`, `:561-566` | versión leída de un archivo del repo con `_exactly_one()`; paquete con `STATIC_LINK` |

## Estructura de archivos

```
cmake/OstQuickJS.cmake          FetchContent de QuickJS-NG 0.18.0 y target ostquickjs
common/userscript.{h,cpp}       motor QuickJS: contexto, binding de protocol/Protocol, límites
common/userscriptconfig.cpp     error sin línea cuando la línea es 0
tests/tst_userscript.cpp        compatibilidad (OST-201) y sandbox (OST-202)
packaging/make_sbom.py          paquete QuickJS-NG 0.18.0
CMakeLists.txt, common/, server/, client/  fuera Qt6::Qml (OST-203)
.github/scripts/install-qt*.{ps1,sh}       sin qtdeclarative (OST-203)
docs/next/*, README.md, CLAUDE.md, .claude/skills/ostinato-build-windows/SKILL.md
```

## Orden y ciclo

```
Paso 0 ─► OST-201 ─► OST-202 ─► OST-203 ─► PR
```

Cada tarea depende de la anterior: los tests de compatibilidad tienen que pasar primero con QJSEngine, y Qt Qml solo se retira cuando ya nadie lo usa.

| Tarea | Riesgo | Scout | Skills del implementer | Revisión de Opus | Tu aprobación |
|---|---|---|---|---|---|
| OST-201 | bajo | ninguno: lo hizo el de este plan | `superpowers:test-driven-development` | `qt-cpp-review` del test | — |
| OST-202 | alto | API de QuickJS-NG 0.18.0 en `quickjs.h` (tipos, refcount de `JSValue`, `JS_NewCFunctionData`, `JS_DefinePropertyGetSet`) | `ostinato-build-windows`, TDD | `qt-cpp-review` + `ecc:security-review` + `ecc:cpp-reviewer`; la app real sin tráfico | el brief (dependencia nueva) |
| OST-203 | medio | usos de Qml en el build, el deploy, la CI y los documentos | `ostinato-build-windows` | lista de archivos de la distribución frente a la de 1.3.0-custom.2; CI | — |

---

### Paso 0 (Opus)

- [ ] El worktree ya está creado: `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase-s2`, rama `worktree-next-fase-s2`, desde `acda89e`.
- [ ] Copiar este plan al worktree (es este archivo).
- [ ] Añadir a `.claude/orchestrator-log.md` la decisión del 2026-12-16: no hay release hasta el final del proyecto (antes vendrán un nombre y unos iconos nuevos); 1.3.0-custom.2 queda empaquetada en local, sin tag; OST-115 espera a la primera release publicada.
- [ ] Hacer commit: `docs: Phase S2 plan (QuickJS-NG user scripts with a sandbox)`.

---

### Tarea OST-201: tests de compatibilidad de los userscripts actuales

**Archivos:** modificar `tests/tst_userscript.cpp`.

**Interfaces:** ninguna nueva. Los tests usan `UserScriptProtocol` como los de hoy. Todos deben pasar con QJSEngine, en el código de `acda89e` sin cambios: son la especificación que OST-202 debe cumplir.

- [ ] **Paso 1:** añadir los tests.
  - **`scriptSurface`:** un script hace `protocol.name = [typeof protocol.X, ...].join(',')` para cada nombre del contrato (las 3 propiedades, los 12 métodos de "Contexto" y `setName`), y otro hace lo mismo con los 8 valores de `Protocol.*`. El test compara el resultado con lo que da QJSEngine. Si QJSEngine da algo inesperado, por ejemplo `typeof protocol.name == 'string'` aunque también exista un slot `name()`, el test fija eso y el informe lo anota.
  - **`protocolConstantsMatchCpp`:** cada `Protocol.*` es igual a su `AbstractProtocol::*`.
  - **`parentQueriesMatchCpp`:**
    - se construye un stream mac, eth2, ip4, udp, userScript y payload (como `tst_streamcount.cpp:297-333`);
    - el script devuelve en `protocolFrameValue(i)` los resultados de `protocolFrameOffset(i)`, `protocolFramePayloadSize(i)`, `payloadProtocolId(Protocol.ProtocolIdIp)`, `protocolFrameHeaderCksum(i, Protocol.CksumIp)`, `protocolFramePayloadCksum(i, Protocol.CksumIp)`, `isProtocolFramePayloadValueVariable()`, `isProtocolFramePayloadSizeVariable()` y `protocolFramePayloadVariableCount()`, cada uno en 4 bytes big endian;
    - el test los compara con los mismos métodos de `AbstractProtocol`, llamados en C++ sobre el mismo protocolo.
  - **`propertiesReachCpp`:** `protocol.protocolFrameSizeVariable = true` y `protocol.protocolFrameVariableCount = 7` dan `isProtocolFrameSizeVariable() == true` y `protocolFrameVariableCount() == 7` (el `lcmCount` con el de la base); `protocol.reset()` los devuelve a `false` y `1`.
  - **`byteConversion_data`**, con una fila por valor del array de `protocolFrameValue`:

    | Valor | Byte |
    |---|---|
    | `0x1ff` | `0xff` |
    | `-1` | `0xff` |
    | `1.9` | `0x01` |
    | `'7'` | `0x07` |
    | `true` | `0x01` |
    | `null` | `0x00` |
    | `undefined` | `0x00` |
    | `NaN` | `0x00` |
    | `4294967296 + 5` | `0x05` |

  - **`unicodeName`:** `protocol.name = 'ñ日本'` da un `name()` que empieza por `ñ日本:`. La UTF-8 del programa y la de vuelta se conservan.
  - **`es5AndLaterSyntax`:** un script con `var`, closures, `Array.prototype.map`, `String.fromCharCode` y `parseInt`, y otro con `let`, `const`, funciones flecha y plantillas, dan los mismos bytes esperados.
  - **`checksumAndIdOverrides`:** `protocolFrameCksum` y `protocolId` del script sustituyen a los de la base, y con `IncludeCksumField` en los flags llega el valor esperado.
  - **`frameValueTiming`:** se salta salvo con `OST_USERSCRIPT_TIMING` definida; mide 100 000 llamadas a `protocolFrameValue` de `kValidScript` y escribe los ms con `qInfo`.
- [ ] **Paso 2:** `ctest --preset msvc-release -R tst_userscript`: todos en PASS con QJSEngine. Si alguno falla, el test está mal escrito, no el código: se corrige el test, nunca `userscript.cpp`.
- [ ] **Paso 3:** `frameValueTiming` con `OST_USERSCRIPT_TIMING=1` en Release: la cifra base de QJSEngine va al informe.
- [ ] **Paso 4:** ctest completo, 43 de 43, en `msvc-release` y `linux-release`.
- [ ] **Paso 5:** commit `test: pin the user script contract before the QuickJS-NG port`.

---

### Tarea OST-202: QuickJS-NG 0.18.0 con límites de tiempo, memoria y pila (SEC-004, F-15)

**Archivos:**
- Crear `cmake/OstQuickJS.cmake`.
- Modificar:
  - `CMakeLists.txt`: `LANGUAGES C CXX`, `include(cmake/OstQuickJS.cmake)` y la instalación del aviso de licencia;
  - `common/CMakeLists.txt`: `ostproto` enlaza `ostquickjs` como PRIVATE;
  - `common/userscript.{h,cpp}` y `common/userscriptconfig.cpp`;
  - `tests/tst_userscript.cpp`;
  - `packaging/make_sbom.py`;
  - `docs/next/DEPENDENCIES.md`.

**Interfaces:**
- **`cmake/OstQuickJS.cmake`:** el target `ostquickjs` y la variable `OST_QUICKJS_LICENSE_FILE` (`${quickjs_ng_SOURCE_DIR}/LICENSE`). En Windows, la licencia se instala como `LICENSE-QuickJS-NG.txt` junto a `COPYING`, con `install(FILES ... RENAME ...)`.
- **`common/userscript.h`:**
  - no incluye ninguna cabecera de QuickJS ni de Qt Qml;
  - `UserProtocol` deja de ser un `QObject` (fuera `Q_OBJECT`, `Q_PROPERTY`, `Q_ENUM`, `Q_FLAG` y `slots`);
  - conserva los mismos métodos y enums, con `setName(const QString &)`.
  - `UserScriptProtocol` no cambia su interfaz pública.
- **`common/userscript.cpp`:**
  - **`UserScriptContext`** es dueño de `JSRuntime *` y `JSContext *` (RAII, liberados en el orden correcto), del `UserProtocol`, del objeto `protocol`, del hilo de creación (`QThread *`), del plazo (`QDeadlineTimer`) y de por qué se paró (`None|TimeLimit|MemoryLimit`).
  - **El manejador de interrupción** devuelve 1 cuando el plazo ha pasado y anota `TimeLimit`. `MemoryLimit` se anota cuando la excepción que llega a C++ es el `InternalError` "out of memory" de QuickJS (`quickjs.c:8570`).
  - **Una función de entrada** fija el plazo y llama a `JS_UpdateStackTop()`; al terminar quita el plazo.
  - **`protocol`** es un objeto con tres propiedades de acceso sobre los campos de `UserProtocol`: el setter convierte como hoy (`name` con `ToString`, la otra booleana con `ToBoolean`, el contador con `ToInt32`). Lleva además los 12 métodos, hechos con `JS_NewCFunctionData`, que reciben el `UserProtocol *` por datos y no por `this`.
  - **`Protocol`** es un objeto con las 8 constantes numéricas.
  - **Programa:** se evalúa con `JS_Eval2` y el nombre de archivo `userscript`, desde la línea 1.
  - **Excepciones:** se leen con `JS_GetException`. Si el valor es un `Error`, el texto es `name: message` y la línea sale de la primera aparición de `userscript:<línea>:` en su `stack`.
- **`common/userscriptconfig.cpp`:** `Error: %1` sin línea, en la etiqueta y en el diálogo, cuando `userScriptErrorLineNumber() <= 0`.
- **`packaging/make_sbom.py`:**
  - un paquete `QuickJS-NG`, con la versión leída de `cmake/OstQuickJS.cmake` con `_exactly_one()`, licencia `MIT` y origen el tarball de GitHub, más su SHA-256;
  - la relación `STATIC_LINK` desde Ostinato;
  - y el archivo `LICENSE-QuickJS-NG.txt` en la lista de la distribución.

- [ ] **Paso 1 (Opus, con tu aprobación del brief):** descargar el tarball `v0.18.0` a una carpeta nueva del scratchpad, calcular su SHA-256 para `URL_HASH`, y comprobar que el `quickjs.h` de dentro es igual al revisado para este plan. Comprobar también que no hay una 0.18.x posterior, sin advisories; si la hay, te pregunto.
- [ ] **Paso 2: tests que fallan** (en `tst_userscript.cpp`, junto a los de OST-201, que no cambian salvo en lo que dice el paso 3):
  - **`infiniteLoopTimesOut`:** `while (true) {}` en la primera línea:
    ```cpp
    QElapsedTimer t; t.start(); setProgram(proto, "while (true) {}\n");
    QVERIFY(!proto.isScriptValid());
    QVERIFY(t.elapsed() < 2000);
    QCOMPARE(proto.userScriptErrorText(), QString("Script stopped after 1000 ms (time limit)"));
    ```
  - **`timeoutCannotBeCaught`:** `try { while (true) {} } catch (e) {}` y `try { while (true) {} } finally { protocol.name = 'x'; }` dan el mismo resultado en menos de 2 s.
  - **`sendTimeHangDisablesScript`:** en un `QThread` de trabajo, con un script válido que hace `if (index == 7) while (true) {}`:
    - `fieldData(FrameValue, 7)` es vacío, con un aviso que contiene `time limit` (`QTest::ignoreMessage`), en menos de 2 s;
    - después, `isScriptValid()` es false;
    - 1000 llamadas a `fieldData(FrameValue, i)` tardan en total menos de 500 ms y devuelven vacío;
    - un `setProgram` nuevo lo deja válido otra vez.
  - **`memoryLimitStopsScript`:** `var a = []; for (;;) a.push('x'.repeat(1 << 20));` da un script inválido, con el texto `Script stopped: out of memory (limit 64 MiB)`, y el proceso sigue. Lo mismo al enviar.
  - **`deepRecursionInWorkerThread`:** `function f() { return f(); }`, llamada dentro de `protocolFrameValue`, en el hilo principal y en un `QThread` con la pila por defecto: el script queda inválido, con un error que no está vacío, y no hay caída.
  - **`hostileResultConversionIsBounded_data`:** tres filas:
    - un array con un getter en el índice 0 que no termina: vacío, con un aviso de `time limit`, en menos de 2 s;
    - un getter en `length` que lanza: vacío, con un aviso que contiene el error;
    - un `new Proxy([1, 2, 3, 4], {})`: devuelve `01 02 03 04` o vacío, pero nunca se cae, y el resultado se anota.
  - **`catastrophicRegexTimesOut`:** `protocolFrameValue` hace `/(a+)+$/.test('a'.repeat(30) + '!')` y da un error de plazo en menos de 2 s.
  - **`noHostAccess`:** el script fija `protocol.name` con `typeof std`, `typeof os`, `typeof print`, `typeof console`, `typeof scriptArgs`, `typeof require` y `typeof process`, unidos con comas: todos son `undefined`. Además, un programa que empieza por `import * as os from 'os';` no es válido y su error es un `SyntaxError` de la línea 1: el programa es código global, no un módulo.
  - **`limitsArePerThreadContext`:** el test `usableFromAnotherThread` sigue pasando, y un script que se colgó en un hilo vuelve a evaluarse en el hilo nuevo.
- [ ] **Paso 3:** cambio de las dos filas con línea de un valor que no es `Error`. `nonErrorThrowInFunctionIsDetected` y `nonErrorThrowAtTopLevelReportsLine` pasan a esperar la línea 0 (el texto sigue conteniendo `42` y `texto`). Es la desviación 3 de "Aprobaciones": QuickJS no guarda esa posición.
- [ ] **Paso 4:** ver que fallan (con QJSEngine, por los límites y por la línea 0).
- [ ] **Paso 5:** implementar.
  - `cmake/OstQuickJS.cmake`.
  - El motor en `userscript.cpp`, sin `kInvokerSource`: `JS_Call` ya devuelve `JS_EXCEPTION` con cualquier valor lanzado.
  - El aviso de licencia y el SBOM.
  - Cada `JSValue` se libera una vez (`JS_FreeValue`). Un build Debug con `JS_SetDumpFlags(rt, JS_DUMP_LEAKS)` no debe avisar de fugas al cerrar los tests (se comprueba una vez y se quita).
- [ ] **Paso 6:** builds y tests.
  - Windows `msvc-release` y `msvc-debug`, y WSL `linux-release`, `linux-clang-release` y `linux-asan`: 43 de 43, `tst_userscript` entero en PASS y sin avisos nuevos del compilador en el código del repo.
  - Si UBSan señala algo dentro de QuickJS en `linux-asan`, se apaga solo esa comprobación en `ostquickjs` (`-fno-sanitize=<check>`), y el informe dice cuál y por qué.
- [ ] **Paso 7:** `frameValueTiming` en Release, comparado con la cifra de OST-201. No es una condición para pasar, pero el informe la da. Si QuickJS es más de 5 veces más lento, Opus te lo dice antes del commit.
- [ ] **Paso 8 (Opus, con tu aprobación):** en la app real, sin tráfico y por UIA:
  - abrir el editor de un stream con UserScript, escribir `while (true) {}` y pulsar Compile: el error de plazo sale en menos de 2 s y la GUI responde;
  - con `throw 42`, el error sale sin línea;
  - no se pulsa Apply ni Start.
- [ ] **Paso 9:** commit `feat: run user scripts on QuickJS-NG 0.18.0 with time, memory and stack limits`.

---

### Tarea OST-203: retirar QJSEngine y Qt Qml

**Archivos:**
- Modificar:
  - `CMakeLists.txt`:
    - `Qml` fuera de `find_package(Qt6 ...)`;
    - el comentario de `:65-67`;
    - en `DEPLOY_TOOL_OPTIONS`, fuera `--no-quick-import` y `qmltooling` de `--skip-plugin-types`; se quedan `generic` y el resto;
  - `common/CMakeLists.txt:128`, `server/CMakeLists.txt:70` y `client/CMakeLists.txt:90`: fuera `Qt6::Qml`;
  - `.github/scripts/install-qt.ps1` y `.github/scripts/install-qt-linux.sh`: fuera el archivo de `qtdeclarative` y su hash, si el build no lo necesita;
  - documentos:
    - `README.md`: QJSEngine pasa a QuickJS-NG, con los límites y su desactivación;
    - `CLAUDE.md`: el gotcha de windeployqt y la tabla de toolchain;
    - `.claude/skills/ostinato-build-windows/SKILL.md`: la fila de la tabla de problemas sobre Qt Qml;
    - en `docs/next/`: `ADR-0002-stack.md` (la fila de QJSEngine), `FINDINGS-1.3.0.md` (F-15 cerrado, con la evidencia), `SECURITY_MODEL.md` (la fila de userscripts: los límites y lo que queda) y `DEPENDENCIES.md`.

**Interfaces:** ninguna nueva.

- [ ] **Paso 1:** `git grep -n "QJSEngine\|QJSValue\|Qt6::Qml\|QtQml\|qmltooling"`: sin resultados en el código ni en el build. En los documentos, solo menciones históricas.
- [ ] **Paso 2:** builds y ctest completos en las cinco configuraciones: 43 de 43.
- [ ] **Paso 3:** distribución.
  - `cmake --install out/build/msvc-release --prefix out/release-dist/s2-check`.
  - Su lista de archivos (`make_sbom.dist_files`), comparada con la de `out/release-dist/1.3.0-custom.2` del worktree `next-fase2b`: solo falta `bin/Qt6Qml.dll`, solo sobra `LICENSE-QuickJS-NG.txt`, y lo demás coincide.
  - `dist-test.ps1 -Dist <s2-check>` en verde, y `make_sbom.py` sobre `s2-check` termina con código 0, con QuickJS-NG 0.18.0 y sin `qtdeclarative`.
- [ ] **Paso 4:** commit `build: drop Qt Qml now that user scripts run on QuickJS-NG`.

---

## Comandos de verificación

Los de `CLAUDE.md` ("Build, test, package"), y además:

```powershell
ctest --preset msvc-release -R tst_userscript --output-on-failure
$env:OST_USERSCRIPT_TIMING = '1'; out\build\msvc-release\tst_userscript.exe frameValueTiming
git grep -n "QJSEngine\|QJSValue\|Qt6::Qml"      # sin resultados en el código tras OST-203
```

Al final de la fase: las cinco configuraciones con 43 de 43; CI de Windows, Linux y Rust en verde tras el push aprobado.

## Aprobaciones que necesito de ti

1. **Dependencia nueva: QuickJS-NG 0.18.0** (MIT). CMake descarga su tarball de GitHub (`quickjs-ng/quickjs`, tag `v0.18.0`) al configurar, en este PC y en la CI, con el SHA-256 fijado. Su licencia se instala como `LICENSE-QuickJS-NG.txt` y entra en el SBOM.
2. **Los límites:** 1 s por evaluación o por llamada, 64 MiB de memoria y 256 KiB de pila por script. Un script que agota el plazo o la memoria queda desactivado hasta que se vuelva a evaluar. Los valores son fijos, sin opción en la configuración.
3. **Una desviación visible:** cuando un script lanza algo que no es un `Error` (`throw 42`), el error dice el valor pero no la línea, porque QuickJS no la guarda. La GUI muestra `Error: 42` en vez de `Error: 2: 42`. Con `throw new Error(...)` y con los errores de sintaxis la línea sigue saliendo.
4. **Retirar Qt Qml** (OST-203): `Qt6Qml.dll` sale de la distribución, y la CI deja de descargar `qtdeclarative`.
5. **El brief de OST-202** (riesgo alto: dependencia nueva y frontera de seguridad) te lo enseño antes de pasarlo al implementer.
6. **La prueba en la app real** sin tráfico (OST-202, paso 8), y el **push y el PR** de la rama al final.

## Riesgos

| Riesgo | Prob. | Mitigación |
|---|---|---|
| `quickjs.h` no compila en C++20 con MSVC, o choca con una macro de Windows o de Qt | Media | Se incluye solo en `userscript.cpp`. Si hace falta, un shim C pequeño (`common/quickjsshim.c`) con la API mínima |
| MSVC no compila QuickJS-NG en C11 (atómicos) | Baja | `/experimental:c11atomics`, como su propio CMake; su CI incluye MSVC |
| UBSan o ASan de `linux-asan` señalan algo dentro de QuickJS | Media | Se apaga solo esa comprobación en `ostquickjs`, documentada; se avisa a QuickJS-NG si es un fallo suyo |
| Una fuga o doble liberación de `JSValue` en el binding | Media | `JS_DUMP_LEAKS` una vez en Debug; ASan en `linux-asan`; revisión de seguridad |
| La línea de un `Error` sale distinta de la de QJSEngine en algún caso (funciones anidadas, `eval`) | Media | Los tests de línea de OST-201 la fijan; si cambia, se anota y se decide en la revisión |
| Un script legítimo tarda más de 1 s en validarse | Baja | Hoy no hay scripts de ejemplo; el texto del error lo dice claro. Si hace falta, el límite pasa a `drone.ini`/`ostinato.ini` en otra tarea |
| Varios scripts colgados en una sesión: 1 s por cada uno, al abrirla o al aplicarla en drone | Media | Está acotado, frente a infinito hoy. Se documenta en `SECURITY_MODEL.md` |
| El mismo `UserScriptProtocol` usado desde dos hilos a la vez | Baja | Ya pasa hoy; en drone, el bloqueo del puerto lo serializa (`server/myservice.cpp`). Sin cambios, anotado |
| QuickJS es bastante más lento que QJSEngine (que usa JIT) con muchos paquetes | Media | Se mide en OST-201 y OST-202; más de 5 veces, te lo digo antes del commit |
| El tarball de GitHub cambia de bytes (un archive generado) | Baja | `URL_HASH` falla y lo dice; el mismo riesgo que Corrosion. Plan B: `quickjs-amalgam.zip` de la release, con su hash |
| Quitar `qtdeclarative` de la CI rompe algo que no era evidente | Baja | Se ve en la CI del PR; se vuelve a poner si hace falta |

## Complejidad

**Media.** OST-201 lleva 1 día, OST-202 de 3 a 4 días y OST-203 1 día, contando la revisión de Opus: en total, alrededor de una semana.

## Aceptación

- [ ] OST-201 a OST-203 commiteadas en `worktree-next-fase-s2`, cada una con su brief, el PASS de Opus y su entrada en `.claude/orchestrator-log.md`.
- [ ] Los tests de OST-201 pasan con QJSEngine (en su commit) y con QuickJS-NG (después), salvo las dos filas de línea de la aprobación 3.
- [ ] SEC-004: tiempo, memoria y pila acotados, sin acceso al sistema; los cinco puntos de "Review Focus" probados.
- [ ] F-15 cerrado: ni `QJSEngine` ni Qt Qml en el código, el build ni la distribución.
- [ ] Las cinco configuraciones en verde; la distribución solo cambia en `Qt6Qml.dll` y en el aviso de licencia; el SBOM lista QuickJS-NG 0.18.0.
- [ ] Ningún dato personal en los commits; push y PR solo con tu aprobación.

## Fuera de alcance

- Límites configurables en `drone.ini` u `ostinato.ini`.
- Un editor de scripts mejor, o documentación de usuario del protocolo UserScript.
- Ejecutar los scripts fuera de los hilos de hoy (por ejemplo, en un proceso aparte).
- Los avisos de licencia de protobuf, Qt y qhexedit2 en la distribución: falta hoy, no lo cambia S2.
- Las fases S3 (protobuf 36.2 y RPC nuevo) y las siguientes.
