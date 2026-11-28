# Ostinato 1.3.0 → Qt 6 + MSVC + CMake en Windows — Plan de implementación

> **Para agentes:** sub-skill requerida: `superpowers:executing-plans` (Plan A) y
> `superpowers:subagent-driven-development` (Planes B y C). Pasos con checkbox `- [ ]`.

**Objetivo:** compilar, probar y desplegar Ostinato (cliente + drone) de forma nativa en este Windows con
Qt 6 + MSVC + CMake, corregir los bugs de la personalización y hacer la distribución reproducible desde el árbol.

**Arquitectura:** CMake + presets + vcpkg (protobuf fijado) + Qt 6 del Online Installer. Primero se
compila en verde con `Qt6::Core5Compat` y después se retira. Temas, fuentes y lanzadores pasan a vivir
en el árbol y `cmake --install` + `windeployqt` generan `ostinato-windows/`.

**Tech stack:** MSVC 14.51 (VS Build Tools 2026, trae CMake/Ninja/vcpkg), Qt 6 LTS (kit msvc2022_64),
protobuf 3.21.12, Npcap SDK, Qt Test + CTest.

**Spec:** requisitos de esta conversación: MSVC + Qt oficial, migrar a Qt 6, CMake, recrear la
distribución en el árbol, instalar skills con `npx autoskills`.

## Contexto (medido)
- VS Build Tools 2026 en `C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools` incluye `cmake.exe`,
  `ninja.exe` y `vcpkg.exe`. No hay Qt, protoc ni Npcap SDK.
- Runtime Npcap 2026 instalado, pero **`System32\wpcap.dll`/`Packet.dll` son de WinPcap 2013** y se cargarían primero.
- `Makefile*`, `.qmake.stash`, `*/release`, `ui_*.h` y 34 `common/*.pb.{h,cc,o}` (protoc 3.9 de MXE) son de Linux → inservibles.
- `ostinato-windows/` (temas fluent, overrides, Inter, lanzadores) no está en este equipo.

## Global Constraints
- Qt ≥ 6.8 LTS, kit `msvc2022_64`; C++17; Windows 10+ x64.
- protobuf **= 3.21.12** (vcpkg `overrides`), triplet `x64-windows-static-md`. Es la última sin abseil y con `cc_generic_services`, que usa la capa RPC.
- Versión `"1.3.0"`, revisión `"custom@"`.
- RC: CompanyName `CBT`; FileDescription `JESHU Custom Build` (cliente) y `JESHU Custom Build - Drone` (drone);
  Copyright `Copyright (C) 2010-2024 Srivats P.`
- Invariante: `QDockWidget` con objectName `"statsDock"` en `BottomDockWidgetArea` (`portstatswindow.cpp` depende de él).
- QSS: overrides **solo añadidos al final** de cada `.qss`. Acentos: fluent-dark `#0078d4`, fluent-light `#0067b8`,
  material-dark `#ffd740`, material-light `#2979ff`, qds-dark/light `#1A72BB`.
- Iconos de estado: verde `#3eb56b`, rojo `#d05050`, naranja `#e67e22`, azul `#0078d4`, gris `#909090`; los seis `frag_*.png` a 24×24.
- Npcap no se redistribuye (licencia): el instalador final pide instalar Npcap aparte.
- **Revisión de interfaz (decisión del usuario, obligatoria en este proyecto):** con el plugin
  `qt-development-skills` (v1.7.3, instalado):
  - `qt-development-skills:qt-ui-design` audita la UI: layout, docks, temas QSS, iconos, estados y accesibilidad.
  - `qt-development-skills:qt-cpp-review` revisa el código Qt de la interfaz: widgets, delegates, modelos, señales y ownership.
  - Las APIs de Qt se verifican con el MCP `qt-docs` (`version: 6.8`).

  Toda tarea que toque la interfaz (A6 señales, B2, B3, B4, C1 y C2) termina con esa revisión. Sus hallazgos se resuelven antes del commit.

## Review Focus (fallos probables que ningún test pide por defecto)
1. **Userscripts escritos para QtScript** deben generar los mismos bytes con QJSEngine → test en A4.
2. **Validadores IPv4/IPv6/MAC** tras `QRegExp`→`QRegularExpression`: `192.168.1.1x`, `1.2.3` y entradas a
   medio teclear (estado `Intermediate`) deben comportarse igual → tests en A6.
3. **Longitud de paquete aleatoria** (`common/streambase.cpp:235-243`, modo `e_fl_random`): la semilla es el
   puntero `this` y la secuencia se repite a propósito entre iteraciones (hay un `\todo` que lo dice).
   `frameLen(i)` debe devolver el mismo valor en llamadas sucesivas sobre el mismo stream y quedar siempre
   dentro de `[frameLenMin, frameLenMax]` → test en A6.
4. **Layout guardado por la versión Qt5** (`mainWindow/layoutVersion` = 3): la app Qt 6 debe arrancar con el
   layout por defecto, sin docks rotos → subir a 4 en B3.
5. **Equipos con WinPcap viejo en System32**: drone debe cargar `System32\Npcap\wpcap.dll` → verificación en A5.

## Patrones a imitar (ECC pattern grounding)
| Categoría | Fuente | Patrón |
|---|---|---|
| Nombres | `client/params.cpp:29`, `client/findreplace.cpp:78`, `common/icmpconfig.cpp:141` | Archivos en minúsculas sin separador; miembros `name_`; slots uic `on_<obj>_<señal>`; conexiones manuales `when_<obj>_<señal>` |
| Ajustes | `client/settings.h:28-80` | Claves `const QString kXxxKey("...")` |
| Errores | `common/arp.cpp:151`, `rpc/pbrpcchannel.cpp:414` | `qFatal("%s: unimplemented case %d in switch", …)` para lo imposible; `qWarning` para lo inesperado |
| Logging | todo el árbol | `qDebug`/`qWarning` con formato printf, sin categorías |
| Tests | `test/main.cpp:26-42` | **No hay framework de tests unitarios**; `test/` es un arnés CLI con stubs de enlace (`version`, `revision`, `getDeviceMacAddress`, `getNeighborMacAddress`). Los nuevos tests Qt Test reutilizan esos stubs |

---

## Plan A — Build nativo Qt 6 / MSVC / CMake (complejidad: ALTA)

### Task A0: Línea base y skills
**Files:** Create `.gitignore`, `docs/superpowers/plans/2026-11-20-ostinato-qt6-msvc.md` (copia de este plan).
- [x] `git init`; `.gitignore` con `out/`, `build/`, `*.pb.h`, `*.pb.cc`, `*.o`, `moc_*`, `ui_*.h`, `qrc_*`, `Makefile*`, `.qmake.stash`; commit "baseline: árbol MXE tal cual".
- [x] Instalar el plugin **Qt Development Skills**: `claude plugin install qt-development-skills@claude-plugins-official` (v1.7.3, alcance de usuario, con el MCP `qt-docs`). Se usa para la revisión de interfaz (ver Global Constraints).
- [x] **autoskills**: `npx autoskills --dry-run -a claude-code -v`. Enseñar la lista. Su README solo cita
  `package.json`/Gradle, así que en C++/Qt probablemente no encuentre nada.
- [x] Con tu OK: `npx autoskills -y -a claude-code`. Leer cada `SKILL.md` descargado antes de usarlo (riesgo de prompt injection) y commitear `skills-lock.json` y las skills.

### Task A1: Toolchain
**Files:** Create `vcpkg.json`, `vcpkg-configuration.json`.
- [x] 👤 Qt Online Installer (tu cuenta Qt): Qt 6 LTS, kit MSVC 2022 64-bit + Qt 5 Compatibility Module.
- [x] 👤 Descargar el Npcap SDK → `D:\SDK\npcap-sdk`. Opcional: desinstalar WinPcap 4.1.3.
- [x] `vcpkg.json`: dependencia `protobuf`, `overrides: [{ "name": "protobuf", "version": "3.21.12" }]`, `builtin-baseline`. Comprobar con `vcpkg x-history protobuf`.
- [x] Verificar: `vcpkg install --triplet x64-windows-static-md` termina OK y `protoc --version` = `libprotoc 3.21.12`.

### Task A2: Limpieza + CMake de las librerías (skill `qt-cmake-project`)
**Files:** Delete los generados (Makefiles, `.qmake.stash`, `*/release`, `*/debug`, `ui_*.h`, `object_script.*`, `common/*.pb.*`).
Create `CMakeLists.txt` (raíz), `common/`, `rpc/`, `extra/qhexedit2/`, `extra/modeltest/`, `CMakePresets.json`.
**Interfaces (Produces):** targets `ostproto` (STATIC; `protobuf_generate` sobre `common/*.proto`, `IMPORT_DIRS common`;
PUBLIC `protobuf::libprotobuf Qt6::Core Qt6::Network Qt6::Xml Qt6::Qml`), `ostprotogui` (STATIC; AUTOUIC; `Qt6::Widgets Qt6::Svg qhexedit2`),
`pbrpc`, `qhexedit2`, `modeltest` (solo Debug). Presets `msvc-debug`/`msvc-release` (Ninja, toolchain vcpkg,
`binaryDir out/build/${presetName}`, `installDir out/ostinato-windows`). Cache `NPCAP_SDK_DIR` (por defecto `D:/SDK/npcap-sdk`).
Opciones comunes: `/permissive- /Zc:__cplusplus /utf-8`, `NOMINMAX`, `WIN32_LEAN_AND_MEAN`, `_WIN32_WINNT=0x0A00`.
- [x] Verificar: `cmake --preset msvc-release` configura; `cmake --build --preset msvc-release --target ostproto pbrpc qhexedit2` sin errores. Commit.

### Task A3: Portabilidad MSVC (skill `ecc:cpp-build`)
**Files:** Create `common/version.h`, `client/version.cpp.in`, `tests/CMakeLists.txt`, `tests/tst_params.cpp`.
Modify `client/params.cpp`, `server/params.cpp`, los ~30 `__PRETTY_FUNCTION__` (`common/*.cpp`, `rpc/pbrpcchannel.cpp`, `server/device.cpp`, `server/emuldevice.cpp`, `client/portgroup.cpp`).
**Interfaces:** `common/version.h`: `extern const char *version; extern const char *revision;`. Lo incluyen los 7 archivos
que hoy declaran `extern char *version` (`client/params.cpp:24`, `client/portgroup.cpp:44`, `server/params.cpp:26`,
`server/drone_main.cpp:35`, `server/myservice.cpp:46`, `common/pythonfileformat.cpp:36`, …). **Con MSVC el tipo forma parte del nombre decorado**, así que la diferencia `char*`/`const char*` da `LNK2001`.
`int Params::parseCommandLine(int argc, char* argv[])` mantiene su firma pública y pasa a usar `QCommandLineParser::parse(QStringList)`.
- [x] Test que falla `tst_params::clientFlags`: `{"ostinato","-c","-d","a.ossn"}` → `optLocalDrone()==false`, `optLogsDisabled()==false`, `argumentCount()==1`, `argument(0)=="a.ossn"`, retorno `2`. Lo mismo para drone con `-p 7879` → puerto 7879.
- [x] Implementar y pasar `ctest --preset msvc-release -R tst_params`. `configure_file` genera `version.cpp` con 1.3.0 y `custom@`. Commit.

### Task A4: QtScript → QJSEngine
**Files:** Modify `common/userscript.h:26-27,153-155`, `common/userscript.cpp` (27 usos). Create `tests/tst_userscript.cpp`.
**Interfaces:** `mutable QScriptEngine engine_` (`userscript.h:153`) pasa a `mutable QJSEngine engine_`;
`newQMetaObject(&UserProtocol::staticMetaObject)`, `QJSValue::call(QJSValueList)`, errores con `isError()` + `property("lineNumber")`.
La API pública de `UserScriptProtocol` y `UserProtocol` (`userscript.h:31,102`) no cambia: el script sigue
definiendo `protocol.protocolFrameSize`, `protocolFrameValue`, `protocolFrameCksum` y `protocolId`.
- [x] Test que falla: un script con `protocolFrameSize` → 4 y `protocolFrameValue` → `[0xde,0xad,0xbe,0xef]`
  hace que `UserScriptProtocol::protocolFrameValue(0)` == `QByteArray("\xde\xad\xbe\xef",4)`. Un script con error de sintaxis devuelve el error con su número de línea.
- [x] Implementar, pasar el test y commit.

### Task A5: Ejecutables cliente y drone (Core5Compat temporal)
**Files:** Create `client/CMakeLists.txt`, `server/CMakeLists.txt`. Modify `server/drone_main.cpp`, `server/drone.rc` (rutas absolutas vía CMake).
**Interfaces:** `ostinato` (`WIN32_EXECUTABLE`, `ostinato.qrc`, `ostinato.rc`, `Qt6::Core5Compat` temporal),
`drone` (consola, `drone.rc`, `${NPCAP_SDK_DIR}/Lib/x64/{wpcap,Packet}.lib`, `iphlpapi`, `delayimp`,
`/DELAYLOAD:wpcap.dll /DELAYLOAD:Packet.dll`). Al empezar `main` de drone: `SetDllDirectoryW(<GetSystemDirectory>\Npcap)`.
- [x] Verificar: `cmake --build --preset msvc-release` completo sin errores. Ir arreglando errores MSVC (VLAs, conversiones) con `ecc:cpp-build`.
- [x] Verificar: `drone.exe` registra la ruta de `wpcap.dll` cargada (`GetModuleFileName`), que debe contener `\Npcap\`; lista interfaces y escucha en 7878. Commit.

### Task A6: Retirar Core5Compat + rupturas silenciosas (skills `qt-development-skills:qt-cpp-review` + MCP `qt-docs`)
**Files:** Modify los 37 archivos con APIs retiradas: `QRegExp`/`QRegExpValidator` (~45 usos), `qrand`/`qsrand` (~20),
`QLinkedList` (`common/abstractprotocol.h:26`, `common/protocollist.h`, `common/streambase.h:24`), `QStringRef` (`common/pdmlreader.cpp:147`), `SkipEmptyParts`, `toTime_t`.
Señales: `client/findreplace.cpp:78` y `client/streamconfigdialog.cpp:413` → `currentTextChanged`; `common/icmpconfig.cpp:37` y `client/streamconfigdialog.cpp:82` → `idClicked(int)`.
Create `tests/tst_validators.cpp`, `tests/tst_streamrandom.cpp`.
- [x] Tests que fallan:
  - IPv4: `192.168.1.1` Acceptable; `192.168.1.1x` Invalid; `192.168.` Intermediate.
  - IPv6: `fe80::1` Acceptable; `fe80::g` Invalid.
  - Aleatoriedad: con `lenMode = e_fl_random`, min 64 y max 1518, `quint16 StreamBase::frameLen(int streamIndex) const` da el mismo valor dos veces para `i = 0..99`, y todos los valores están en `[64,1518]`.
- [x] Sustituir:
  - `QRegularExpression` + `anchoredPattern` donde había `exactMatch`
  - en `streambase.cpp:238`, un `QRandomGenerator gen(seed)` **local** en vez del `qsrand` global (que además afectaba a otros usuarios de `qrand`)
  - `QList`, `QStringView`, `Qt::SkipEmptyParts`, `toSecsSinceEpoch`
  - Quitar `Core5Compat` del CMake.
- [x] Verificar: build limpio + `ctest` verde + arrancar `ostinato.exe` (Debug) sin `No such signal` ni `connectSlotsByName: No matching signal` en la salida.
- [x] Revisión de interfaz: `qt-development-skills:qt-cpp-review` sobre los diálogos y validadores tocados (`findreplace`, `streamconfigdialog`, `icmpconfig`, `*addressvalidator.h`). Confirmar con `qt-docs` las señales que Qt 6 eliminó y resolver los hallazgos. Commit.

## Plan B — Bugs de la personalización (complejidad: BAJA-MEDIA; depende de A)

### Task B1: MacEdit (alta)
**Files:** Modify `common/macedit.h:24-66`; Create `tests/tst_macedit.cpp`.
**Interfaces:** `quint64 MacEdit::value() const` (pasa a `const`); `QRegularExpressionValidator` con ≤12 dígitos hex.
- [x] Test que falla (texto → valor):
  - `1` → `0x000000000001`; `0:1:2:3:4:5` → `0x000102030405`; `1:2` → `0x000000000102`
  - `aa-bb-cc-dd-ee-ff`, `AABB.CCDD.EEFF`, `aabbccddeeff`, `aa bb cc dd ee ff` → `0xAABBCCDDEEFF`
  - `aabbccddeeff0` → validador Invalid
- [x] Regla: si hay 3 grupos, cada uno se rellena a 4; si hay otro número de grupos, cada uno a 2; después `rightJustified(12,'0')`. Pasar el test y commit.

### Task B2: IconOnlyDelegate (media)
**Files:** Modify `client/icononlydelegate.h`. Sobrescribir `initStyleOption` (quitar `HasDisplay`, `decorationSize` = tamaño del icono escalado a la fila, respetando `devicePixelRatio`), con `override` e `#include <QPainter>`.
- [x] Verificar: fila `e_COMBO_STATE` con icono centrado, sin texto ni doble pintado, al 100 % y al 150 % de escala.
- [x] Revisión de interfaz: `qt-development-skills:qt-ui-design` (tabla de estadísticas de puertos) + `qt-development-skills:qt-cpp-review` (`icononlydelegate.h`, `portstatsmodel.cpp`). Commit.

### Task B3: Arranque y layout (media)
**Files:** Modify `client/main.cpp:81-113`, `client/mainwindow.cpp:62,152-156,163,222`, `client/settings.h`.
**Interfaces:** `const QString kLayoutVersionKey("mainWindow/layoutVersion")` en `settings.h`; `kMainWindowLayoutVersion = 4`.
- [x] `splash.close()` antes de los diálogos modales (o `openSession` diferido); `resizeDocks`/`saveState(0)` tras el primer `show()` con `QTimer::singleShot(0)`.
- [x] Verificar: abrir un `.ossn` con doble clic muestra el diálogo visible; "Restaurar layout" deja statsDock en 200 px.
- [x] Revisión de interfaz: `qt-development-skills:qt-ui-design` (splash, ventana principal, docks y separador) + `qt-development-skills:qt-cpp-review` (`main.cpp`, `mainwindow.cpp`). Commit.

### Task B4: Arreglos menores (baja)
- [x] `portstatswindow.cpp:348` null-check + `Q_ASSERT` de `statsDock`
- [x] `main.cpp:64` comprobar el `-1` de `addApplicationFont` y aplicar Inter con `QApplication::setFont`
- [x] `FileDescription` distinto en cada `.rc`
- [x] Logo e iconos se actualizan al cambiar de tema (`portswindow.cpp:51-74`)
- [x] Upstream: `thememanager.cpp:90` condición invertida; `macaddressvalidator.h:32` sin comas; `stpconfig.cpp:80,85` no debe pisar el validador de `MacEdit`
- [x] Revisión de interfaz con `qt-development-skills:qt-ui-design` + `qt-cpp-review` sobre los archivos tocados
- [x] Commit

## Plan C — Distribución reproducible (complejidad: MEDIA; depende de A)

### Task C1: Temas (skill `qt-development-skills:qt-ui-design`)
**Files:** Create `client/themes/fluent-dark.qss`, `fluent-light.qss`, `client/themes/fluent-*/` (SVG + `.qrc`). Modify los 4 `.qss` upstream (solo añadir al final).
- [x] Overrides en los 6 temas:
  - `QMainWindow::separator`: 5 px, semitransparente, acento al pasar el ratón
  - cabecera vertical con `text-transform: none`
  - `QTableView#streamStats`
- [x] Los `.rcc` de fluent se generan con `qt_add_binary_resources`. Verificar que los 6 aparecen en Preferencias y se aplican.
- [x] Auditoría de los 6 temas con `qt-development-skills:qt-ui-design`:
  - contraste de texto y acento
  - estados hover, pressed, disabled y focus
  - coherencia de iconos y del separador entre temas claro y oscuro

  Resolver los hallazgos y hacer commit.

### Task C2: Fuentes
- [x] 👤 Aprobar la descarga de Inter 4.x → `client/fonts/` (Regular/Medium/SemiBold/Bold) + `OFL.txt`. Instalar en `bin/fonts`.
- [x] Revisión tipográfica con `qt-development-skills:qt-ui-design` (tamaños, pesos, legibilidad de tablas y cabeceras). Commit.

### Task C3: Lanzadores e instalación
**Files:** Create `launcher/ostinato_launcher.cpp` (WIN32, lanza `bin\ostinato.exe`), `launcher/drone_launcher.cpp` (consola, lanza `bin\drone.exe` y espera), `launcher/CMakeLists.txt`.
**Interfaces:** `cmake --install` → `out/ostinato-windows/{Ostinato.exe, Drone.exe, bin/{ostinato.exe, drone.exe, themes/, fonts/}}` + `windeployqt --release --no-translations` (`platforms/`, `imageformats/` qico/qsvg/qgif, `styles/`).
- [x] Verificar: `dumpbin /dependents` sin DLL ausentes; arrancar desde una carpeta copiada fuera del árbol. Commit.

### Task C4: Documentación
- [x] Reescribir `CLAUDE.md` con el flujo Windows/MSVC/CMake y corregir lo desfasado (`kMainWindowLayoutVersion`, `client/macedit.h` inexistente, 9 pt).
- [x] Crear la skill de proyecto `.claude/skills/ostinato-build-windows/SKILL.md` con `anthropic-skills:skill-creator`: presets, build, install, trampas (protobuf 3.21.12, WinPcap, QSS solo al final, `extern const char*`).
- [x] Commit.

---

## Riesgos (ECC)
| Riesgo | Prob. | Mitigación |
|---|---|---|
| Errores sueltos de MSVC (VLAs, conversiones, `/permissive-`) | Alta | `ecc:cpp-build` iterativo; impacto bajo |
| La baseline de vcpkg no resuelve protobuf 3.21.12 o no compila con MSVC 14.51 | Media | Overlay port o compilar 3.21.12 con CMake. No subir a ≥22: cambia unas 46 llamadas `.c_str()` y añade abseil |
| QJSEngine (ES2016) se comporta distinto a QtScript (ES5) con scripts reales | Media | Test A4 + probar los scripts de ejemplo de upstream |
| Más rupturas de señales de las 4 detectadas | Media | Revisar la salida de depuración en cada flujo; en los archivos tocados, pasar a `connect` con punteros a miembro |
| Iconos compuestos borrosos con High-DPI | Media | `devicePixelRatio` en `statusIcon()` y en B2 |
| autoskills no detecta nada para C++/Qt | Alta | Aceptable; las skills clave vienen del plugin Qt y de ECC |
| Licencias: GPLv3 (Ostinato), LGPL (Qt dinámico), Npcap no redistribuible | Baja | Publicar el código si se distribuye; Qt como DLL; el instalador pide Npcap |

**Complejidad estimada:** A alta (2-4 días), B baja-media (0.5-1 día), C media (~1 día).
**Ejecución recomendada:** A en *Native* (las tareas están acopladas: nada enlaza hasta A5); B y C en
*Subagent-driven* (tareas independientes, cada una con su test).

## Verificación end-to-end
1. `cmake --preset msvc-release` → `cmake --build --preset msvc-release` → `ctest --preset msvc-release` → `cmake --install out/build/msvc-release`.
2. `Drone.exe`: carga `System32\Npcap\wpcap.dll`, lista interfaces (incluido Npcap Loopback) y escucha en 7878.
3. `Ostinato.exe`: conectar a localhost, crear un stream en Loopback, transmitir y ver Tx/Rx. Probar también el protocolo userscript, buscar/reemplazar y el modo de longitud de paquete. Ningún aviso `No such signal`.
4. Abrir un `.ossn`/`.ostm` guardado con la versión antigua: se carga igual.
5. Cambiar entre los 6 temas: indicadores SVG visibles, logo correcto, Inter aplicada.
6. Opcional: smoke test con `ecc:windows-desktop-e2e` (pywinauto) que abre la app, cambia de tema y cierra.
7. Revisión final de interfaz con `qt-development-skills`:
   - `qt-ui-design` sobre la app desplegada, con capturas de los 6 temas.
   - `qt-cpp-review` sobre `client/` y los `*config.cpp` de `common/`.

### Resultado (2026-11-27, sobre `f97b19f`)

Prueba hecha con una copia de `out/ostinato-windows/` en modo portable, manejada con UI Automation (PowerShell + `System.Windows.Automation`).

| Punto | Resultado |
|---|---|
| 1 | Build al día y `ctest` 10/10 verde. |
| 2 | drone carga Npcap 1.88, lista 9 puertos (incluido `\Device\NPF_Loopback`) y escucha en 7878. |
| 3 | Transmisión en Loopback de 3 streams × 100 tramas: Tx = 300 exactas, a 100 fps; termina sola (Goto = Stop). Rx recibe las tramas de vuelta: ~354 en 9 s, con un fondo de ~8/s. Las tramas llevan una cabecera DLT_NULL generada por un userscript en drone. |
| 3 | Longitud aleatoria (64–1518): 102.792 B enviados, media de ~800 B/trama en el stream aleatorio. |
| 3 | Userscript en el cliente: compila (QJSEngine) y Packet View decodifica `02 00 00 00` + IPv4 + UDP + `DE AD BE EF`. |
| 3 | Buscar/reemplazar IPv4 Destination 127.0.0.1 → 127.0.0.2: "3 fields replaced in 3 streams". |
| 3 | Log: ningún `No such signal`, `connectSlotsByName`, `QObject::connect` ni `Cannot queue`. |
| 4 | No había ningún archivo de la versión antigua. Se generaron un `.ossn` y un `.ostm` byte a byte, con un script independiente (protobuf a mano + CRC32C) según `fileformat.proto`. El código de formato no cambia desde la base. |
| 4 | El `.ossn` abre desde la línea de órdenes: casa el puerto Loopback por nombre y carga los 3 streams. El `.ostm` abre desde Streams → Open Streams → Append: quedan 6 streams. Sin errores. |
| 5 | Los 6 temas cargan con la sesión y los streams. |
| 7 | `qt-cpp-review` sobre el diff `0b45670..HEAD`, 36 archivos de `client/` y `common/*config*`: linter con 0 avisos en líneas cambiadas, más los 6 agentes. |

**Hallazgos y su corrección (2026-11-28)**

Corregidos, con test que fallaba antes (`ctest` 12/12 con `tst_docklayout`):
- **`devicegroupdialog.cpp`.** Conectaba `SIGNAL(valueChanged(const QString&))` sobre `QSpinBox`, una firma que Qt 6 ya no tiene: no se actualizaban el total de dispositivos ni las puertas de enlace IPv4/IPv6. Ahora usa conexiones por puntero a miembro (`tst_signalconnections`).
- **"My Reserved Ports Only".** No volvía a filtrar las columnas al cambiar el usuario de un puerto. Ahora los dos proxies derivan de `ColumnFilterProxyModel`, que refiltra con el `headerDataChanged()` horizontal; así desaparece también el filtro duplicado (`tst_proxyfilters`).
- **Ruta de sesión con caracteres fuera de la página ANSI.** Daba "File not found". Ahora `main.cpp` lee `QCoreApplication::arguments()` (`tst_params`).
- **Columna MAC.** Los modelos de dispositivos/ARP/NDP y los protocolos MAC/ARP/STP construían una `QRegularExpression` en cada llamada. Ahora usan `macToString()` (`common/macstring.h`), con un texto idéntico al de la regex (`tst_macedit`).
- **"Success"/"Error" del userscript y "click Apply".** `green`/`red` fijos no llegaban a 4,5:1 en todos los temas. Ahora `statusColor()` (`common/statuscolor.h`) da la variante clara u oscura según el color del texto del tema (`tst_statuscolor`, con los fondos y textos de los 6 temas y de Windows).
- **Aviso de drone.** Un drone que sale con un código de crash se notificaba dos veces. Además, sin Npcap (`0xC06D007E`, carga diferida) se perdía la pista "instala Npcap" y el código salía como `0x-3f92ff82`.
  - Comprobado con un drone falso y Ostinato en `offscreen`: un solo aviso, con la pista correcta y el código `0xc06d007e`; con salida 1, un solo aviso con la pista del puerto 7878.
- **Aviso de transmitir.** El icono de 32×32 tapaba el texto en los 6 temas. Ahora se dibuja a la altura de la fuente y se vuelve a renderizar al cambiar de tema. Visto en la app real con los 6 temas.
- **`gmpconfig.cpp`.** Un campo protobuf `bytes` ya no pasa por UTF-16.

Comprobado en la app real: el `.ossn` antiguo se abre desde `…\测试-ñ\sesión 测试.ossn`.

**Pestañas "Port Statistics"/"Logs" del dock sin texto (corregido el mismo día)**
- **Síntoma:** a veces salían vacías con los temas material y qds, nunca con fluent. UI Automation daba la geometría correcta y en el centro de cada pestaña devolvía la propia pestaña, pero en los píxeles solo había el fondo del tema y una línea.
- **Causa:** `applyDefaultDockLayout()` volvía a añadir con `addDockWidget()` los docks que el constructor ya había agrupado en pestañas. Con Qt 6.8 eso deja otra `QTabBar` vacía y visible en la misma posición. Según el orden de los eventos queda encima, y los temas material/qds la pintan con fondo opaco.
- **Cómo se encontró:** reproducido offscreen en la galería y luego en `tst_docklayout`, que en los 5 casos encontraba dos barras visibles en la misma posición, una de ellas vacía.
- **Arreglo:** `arrangeBottomTabbedDocks()` (`client/docklayout.cpp`) solo vuelve a acoplar lo que está fuera de sitio; también la usa View → Restore Defaults, incluidos los docks de estadísticas de streams.
- **Comprobado** en la app real con material-dark, material-light, qds-light y fluent-dark: texto en las dos pestañas.

**Pendientes cerrados (2026-11-28)**
- **Aviso de drone con el splash visible:** no se reproduce.
  - Medido con `EnumWindows` cada 5 ms sobre una copia sin `drone.exe`, en 4 arranques: el splash aparece a ~1,1 s y la ventana principal ~260 ms después.
  - El splash se cierra 15 ms más tarde y el aviso sale ~30 ms después. Nunca coinciden. El código no cambia.
- **`setTheme()` en cada OK de Preferences:** ya no vuelve a aplicar un tema que está puesto, con la misma hoja de estilos y el mismo tamaño de letra (de 230–450 ms a 0). Test `sameThemeIsNotAppliedAgain`.
- **Icono del aviso sin suavizar:** `richTextIcon()` sirve la imagen escalada con suavizado al tamaño en píxeles de dispositivo, a través de `QLabel::setResourceProvider()`.
  - Se vuelve a dibujar con `DevicePixelRatioChange`. Comprobado offscreen al 100, 125, 150 y 200 % (`tst_richtexticon`).
  - La ruta va codificada entera. Un `arg()` encadenado tomaba el `%2B` de una ruta por el marcador `%2` (`escapedPaths`).
- **Escala de texto de Windows:** los temas ya no fijan tamaños. Escriben `font-size: system-font-size` y ThemeManager pone el tamaño de la fuente de la aplicación.
  - Material pasaba a 9 pt y las cabeceras de qds a 13 px.
  - Test `themesFollowSystemFontSize`, con los 6 temas a 13,5 pt.
- **Colores de estado:** renderizados offscreen con los `.ui` reales.
  - `userscript.ui` va dentro de la página "Protocol Data" de `streamconfigdialog.ui`, y el aviso dentro de `portswindow.ui`.
  - Se usan los 6 temas y el estilo nativo claro y oscuro.
  - El contraste, medido contra el fondo real de los píxeles, va de 4,73:1 (nativo claro) a 8,03:1. No se vieron en la pantalla real.

**Hallazgo nuevo, corregido el mismo día:** con qds-dark y qds-light, los campos de las páginas de "Protocol Data" no tenían borde ni fondo propio.
- Afectaba a las cajas de texto (MAC, IPv4, "Override …"), a los combos, al marco del grupo Source/Destination y al botón "Compile".
- **Causa:** la regla de QDarkStyle `QToolBox QScrollArea QWidget QWidget { padding: 0px; border: 0px; background-color: … }`, pensada para la página, alcanza a todos sus widgets, porque QToolBox mete cada página en un QScrollArea. Viene de upstream; fluent y material no la tienen.
- **Arreglo:** overrides al final de `qds-*.qss`, que devuelven a cada control su regla con un selector de tipo más. Las reglas de estado (`:hover`, `:focus`, `:default`…) siguen ganando.
- **Test:** `toolBoxPagesLookAsElsewhere` pone los controles de los `.ui` de protocolo en un widget normal y en una página de QToolBox, y compara tamaño y píxeles con los 6 temas. Fallaba con qds en 11 controles; ahora pasa con los 6 temas.
- **Comprobado** en la galería offscreen con `mac.ui`, `ip4.ui` y `userscript.ui` dentro de `streamconfigdialog.ui`.

**Ctrl+C en `Drone.exe` (comprobado):** con `Drone.exe` de la distribución en su propia consola, un proceso auxiliar se engancha a ella y genera `CTRL_C_EVENT`, lo mismo que pulsar Ctrl+C.
- drone sale 7,1 s después por `cleanup()`, que hace `exit(-1)`.
- El lanzador ignora el Ctrl+C, espera a drone y devuelve su código (`0xFFFFFFFF`). El puerto 7878 queda libre.

**Contraste de los campos (WCAG 2.2 AA 1.4.11, ≥ 3:1), corregido:**
- **qds:** el borde de los campos medía 1,53:1 (light) y 2,03:1 (dark). Ahora es `#788D9C` (3,30:1) en light y `#60798B` (3,49:1) en dark.
  - En qds-light, el foco usa el acento `#1A72BB` (4,83:1) y el hover `#259AE9`; antes eran `#73C7FF` y `#9FCBFF`, más tenues que el borde nuevo.
  - Los campos deshabilitados conservan el borde tenue.
  - Las flechas de combos y spin boxes usaban, en reposo, las imágenes de deshabilitado; ahora usan las normales.
- **fluent:** el QTextEdit no tenía el trazo inferior fuerte (1,27:1 en light, 1,50:1 en dark). `QFrame[frameShape="6"]` pesaba más que la regla de tipo; se pone con `:enabled`.
- **material:** ya cumplía.
- **Test:** `inputBoundariesContrast`.

**Comprobado en la pantalla real (con permiso del usuario para teclado y ratón):** el diálogo de stream con qds-light y qds-dark.
- **Cómo se abre:** la sesión antigua; el puerto de loopback se hace actual con teclas, porque UIA `Select()`/`SetFocus()`/Invoke no mueven el índice actual de la vista; y doble clic en la columna del icono del stream, porque la del nombre es editable y el doble clic la edita sin emitir `activated()`.
- **Resultado en "Protocol Data":** las cajas de texto, los combos y el grupo Source/Destination se ven con borde. Los campos deshabilitados se ven más tenues y las flechas en el color de habilitadas. Al recibir el foco, el editor del userscript pasa al azul de acento.
- **Ojo:** `PrintWindow` dibujaba claro el interior de la página con qds-dark; la captura de pantalla (`CopyFromScreen`) lo muestra oscuro, como es.

### Publicación (2026-11-28)

- **Release** [`v1.3.0-custom.1`](https://github.com/jflores31/ostinato-1.3.0/releases/tag/v1.3.0-custom.1), etiqueta anotada sobre `5a8f4e7`.
  - Lleva `ostinato-1.3.0-custom.1-windows-x64.zip` (46 archivos, 17,7 MB, SHA-256 `4d62bb59…fa10`) y `SHA256SUMS`.
  - La distribución es la de `cmake --install` sin `bin/streams/`, donde el usuario guarda sus streams.
- **Paquete NuGet** `Ostinato` 1.3.0-custom.1 en GitHub Packages, enlazado al repositorio, con la distribución bajo `tools/ostinato-windows`.
- **Comprobado:** los dos archivos descargados de GitHub tienen el mismo SHA-256 que los locales. Al publicarse eran privados, como el repositorio.
- **Visibilidad:** el 2026-11-28 el usuario hizo público el repositorio.
  - El Release y su zip se descargan sin sesión (HTTP 200).
  - El paquete NuGet conserva su visibilidad propia, privada, que solo se cambia en su configuración en github.com y no se puede deshacer.
  - Antes se revisó el historial: no tiene tokens, claves ni archivos de credenciales.
- **Script:** `packaging/make_release.py` genera los tres archivos y reproduce el zip publicado byte a byte. El proceso está en el README ("Releasing") y en la skill (4b).

**Nota:** Windows Defender puso en cuarentena como `Trojan:Win32/Bearfoos.A!ml` (heurística) un `ostinato.exe` recién compilado que se ejecutó desde `%TEMP%`. El usuario lo revisó; las pruebas se repitieron desde `out\`.

## Aceptación
- [x] Todas las tareas completadas y commiteadas
- [x] `ctest` verde (params, userscript, validators, streamrandom, macedit + icononlydelegate, thememanager, proxyfilters, signalconnections, docklayout, statuscolor, richtexticon, droneparams)
- [x] Sin `Qt6::Core5Compat` ni `QT += script`
- [x] `out/ostinato-windows/` funciona copiado a otra carpeta
- [x] Patrones del árbol imitados, no reinventados
- [x] Revisión de interfaz con `qt-development-skills` (`qt-ui-design` + `qt-cpp-review`) hecha y sus hallazgos resueltos (quedan los objetivos de investigación anotados arriba)
