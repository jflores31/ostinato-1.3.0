# Brief de implementación — OST-025: longitud de trama (división entre cero, mínimo mayor que máximo, validación del diálogo) y mensaje de Apply

- **Plan:** "Ostinato Next Plan Maestro", Mejoras pendientes D26, D27, D28 y D29 (hallazgos de OST-023); G33 en parte. El usuario pidió seguir: "Sí, OST-025".
- **Riesgo (§34.7):** medio. Un cliente puede tumbar drone (división entre cero) con un stream cuya longitud mínima es la máxima más 1, y cualquier otro rango invertido da longitudes fuera del rango; el arreglo toca `common/` (lo usan la GUI y drone) y el diálogo del stream.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `e9ed5f5`.

## Objetivo
1. Ningún valor de `frame_len_min` y `frame_len_max` hace que `StreamBase` divida entre cero o devuelva un número de variantes de longitud menor que 1.
2. El diálogo del stream no acepta una longitud fuera de 64..16384 ni un mínimo mayor que el máximo: avisa con el motivo y lleva el foco al campo.
3. El mensaje de Apply se cierra también cuando el port group no está conectado.

## Comportamiento actual (evidencia del scout, verificada por Opus)
- **D26, división entre cero.** `common/streambase.cpp:228-235`: en Increment y Decrement, `streamIndex % (frameLenMax() - frameLenMin() + 1)` sin guarda. Con `frame_len_min = frame_len_max + 1`, el divisor es 0. Random ya tiene la guarda (`:247-249`).
- **D27, mínimo mayor que máximo.**
  - `frameSizeVariableCount()` (`:482-504`) devuelve `qMin(frameLenMax() - frameLenMin() + 1, frameCount())`, que puede ser 0 o negativo.
  - `frameVariableCount()` (`:506-529`) lo pasa a `AbstractProtocol::lcm(quint64, quint64)` (`common/abstractprotocol.cpp:1108-1124`), que solo corrige los ceros: un negativo se convierte en un `quint64` enorme.
  - drone lo guarda en `ulong frameVariableCount` (`server/abstractport.cpp:275`). No se cuelga: si ese número supera el total de paquetes, `n` es 0 y `x` pasa a 0 (`:302-305`, `:348-349`), así que el bucle de `:352` no pasa de `numPackets`. Corregido en la revisión de Opus; el scout decía que drone se colgaba. Lo que sí pasa: en Increment y Decrement, el `%` con divisor negativo da longitudes fuera del rango. En Decrement salen por debajo de 0, y `frameLen()` las devuelve como `quint16`, es decir, enormes.
  - `preflightCheck()` (`:689-697`) recorre `count = frameSizeVariableCount()` tramas: con 0 o menos no revisa ninguna.
  - `frameLenAvg()` (`:299-311`) devuelve `(min+max)/2`, que no es ninguna de las longitudes que se envían.
  - Más llamadores: `common/payload.cpp:70` y `:243`, `common/hexdump.cpp:202`; la GUI llama a `frameLen()` al cargar el stream (`client/streamconfigdialog.cpp:1013-1015`), así que también divide entre cero.
- **D28, el diálogo no comprueba nada.**
  - Los validadores `QIntValidator(MIN_PKT_LEN, MAX_PKT_LEN)` (`client/streamconfigdialog.cpp:322-324`; `MIN_PKT_LEN` 64 y `MAX_PKT_LEN` 16384 en `client/streamconfigdialog.h:34-35`) dejan pasar valores intermedios como "" o "10".
  - `StoreCurrentStream()` (`:1098-1101`) usa `toULong(&isOk)` sin mirar `isOk`.
  - `isCurrentStreamValid()` (`:1233-1268`) no mira la longitud. OK, Prev y Next (`:1270-1335`) llaman a `StoreCurrentStream()` y después a `isCurrentStreamValid()`, y no siguen si devuelve false.
  - OST-023, paso B11: Random con mínimo 256 y máximo 64 se acepta sin aviso.
- **D29, mensaje de Apply.** `PortGroup::when_configApply()` (`client/portgroup.cpp:593-594`) vuelve sin emitir `applyFinished()` si el socket no está en `ConnectedState`. `PortsWindow` muestra `applyMsg_` y solo lo oculta con esa señal (`client/portswindow.cpp:591-598`). Ese return va antes de `setOverrideCursor` y `mainWindow->setDisabled(true)`, así que no hay nada más que deshacer. Comprobado en el código; solo se alcanza en un estado transitorio del socket, sin reproducir.

## Comportamiento deseado

### D26 y D27, `common/streambase.cpp`
- `frameLen()` en Increment y Decrement: si `range = frameLenMax() - frameLenMin() + 1` es menor o igual que 0, devuelve `frameLenMin()`, como Random.
- `frameSizeVariableCount()`: en Increment, Decrement y Random, el rango no válido cuenta como 1. El resultado nunca baja de 1 en ningún modo: `qMax(1, ...)`, porque `frameCount()` es `int` y puede ser 0.
- `frameLenAvg()`: en Increment, Decrement y Random con el mínimo mayor que el máximo, devuelve `frameLenMin()`, la única longitud que se envía.
- Con esto, un rango invertido se comporta como una longitud fija igual al mínimo, y preflight revisa esa trama.

### D28 y G33 (en parte), cliente
- Helper puro nuevo, solo cabecera: `client/framelencheck.h`. Patrón de `client/portviewactions.h` y `client/sessioncheck.h`. Cabecera GPL como `tests/tst_sessioncheck.cpp` (líneas 1-16).
  ```cpp
  enum class FrameLengthField { None, Length, Min, Max };
  struct FrameLengthCheck {
      FrameLengthField field = FrameLengthField::None;
      QString error;   // empty when field == None
  };
  FrameLengthCheck checkFrameLengthInput(int lenMode,
          const QString &len, const QString &min, const QString &max,
          int minLen, int maxLen);
  ```
  - `lenMode` usa los valores de `StreamBase::FrameLengthMode` (`common/streambase.h:51`); el helper incluye `streambase.h` y compara con `StreamBase::e_fl_fixed`, etc.
  - Fixed: `len` debe ser un entero en base 10 dentro de `minLen..maxLen`; si no, `Length`.
  - Increment, Decrement y Random: primero `min`, después `max`, con la misma regla (`Min` o `Max`); después, si mínimo > máximo, `Min`. Mínimo igual a máximo es válido.
  - IMIX y cualquier otro modo: `None`; no se miran los campos.
  - Los campos que el modo no usa se ignoran: Fixed no mira `min` y `max`, y los modos de rango no miran `len`.
  - Textos con `QCoreApplication::translate("StreamConfigDialog", ...)`, para que lupdate los ponga en el contexto del diálogo:
    - "Frame length must be a whole number from %1 to %2 bytes."
    - "Minimum frame length must be a whole number from %1 to %2 bytes."
    - "Maximum frame length must be a whole number from %1 to %2 bytes."
    - "Minimum frame length (%1 bytes) must not be greater than maximum frame length (%2 bytes)."
- `StreamConfigDialog::isCurrentStreamValid()`, al principio:
  - llama a `checkFrameLengthInput(cmbPktLenMode->currentIndex(), lePktLen->text(), lePktLenMin->text(), lePktLenMax->text(), MIN_PKT_LEN, MAX_PKT_LEN)`;
  - si hay error: `QMessageBox::warning(this, tr("Invalid Frame Length"), check.error)`; pestaña `packetConfigTab` (`twTopLevel->setCurrentWidget(packetConfigTab)`, `client/streamconfigdialog.ui:42-49`); foco y `selectAll()` en el campo que indica `field`; `return false`.
  - Cubre OK, Prev y Next sin tocarlos. No se cambia `StoreCurrentStream()`: los valores no válidos de la copia de trabajo no salen del diálogo, porque OK solo copia si la validación pasa.
- G33 queda en parte: el motivo y el foco al pulsar OK, Prev o Next. La validación al salir del campo, el texto junto al campo y OK desactivado quedan para la tarea de interfaz (G30 a G35).

### D29, `client/portgroup.cpp`
- En `when_configApply()`, si `state() != QAbstractSocket::ConnectedState`: `qWarning()` con el motivo, `emit applyFinished();` y `return`.

## Alcance permitido
- `common/streambase.cpp`
- `client/framelencheck.h` (nuevo)
- `client/streamconfigdialog.cpp` (solo `isCurrentStreamValid()` y el `#include`)
- `client/portgroup.cpp` (solo `when_configApply()`)
- `tests/tst_framelen.cpp` (nuevo) y `tests/CMakeLists.txt`
- Este brief: sección "Informe del implementer"

## Fuera de alcance
- Los accesores `quint16` de `frameLen`, `frameLenMin` y `frameLenMax` frente a los campos `uint32` del proto (`common/protocol.proto:60-62`): un valor de más de 65535 enviado por otro cliente se trunca. Queda como riesgo anotado.
- `frameCount()` con `numPackets` mayor que `INT_MAX`, `StoreCurrentStream()`, el texto y los botones del aviso de preflight (G32) y el resto de G30 a G35.
- drone (`server/`): el arreglo de `common/` le llega igual, porque drone enlaza `ostproto`.
- El `.proto` y el formato de sesiones y streams.

## Interfaces y compatibilidad
- C++/Qt/API: `checkFrameLengthInput()` es nueva y solo de cabecera. `StreamBase` no cambia de firma.
- Protobuf: sin cambios.
- Sesiones y PCAP: un stream guardado con el mínimo mayor que el máximo se carga sin dividir entre cero, y se envía con la longitud mínima. Al editarlo, el diálogo pide corregirlo.
- Windows y Linux: el mismo código; los dos builds deben salir sin avisos nuevos.
- Compatibilidad hacia atrás: con un rango válido, `frameLen()`, `frameSizeVariableCount()` y `frameLenAvg()` dan lo mismo que antes.

## Dependencias y licencia
- Ninguna dependencia nueva ni cambiada. No hace falta aprobación.

## Tests
- **Nuevo `tests/tst_framelen.cpp`** (cabecera GPL), con `main()` de Qt Test:
  - `ost_add_test(tst_framelen SOURCES linkstubs.cpp INCLUDES ${PROJECT_SOURCE_DIR}/client LIBS ostproto ostversion)`;
  - `initTestCase()` crea `OstProtocolManager`, como `tests/tst_streamrandom.cpp:21-24`.
- **Casos de `StreamBase`** (sin protocolos; `setLenMode`, `setFrameLenMin`, `setFrameLenMax`, y `setSendUnit(StreamBase::e_su_packets)` con `setNumPackets()` donde haga falta):
  - `incrementAndDecrementWrap`: mínimo 64 y máximo 66. Increment da `frameLen(0..3)` = 64, 65, 66, 64; Decrement da 66, 65, 64, 66.
  - `minOneAboveMaxDoesNotDivide`, con datos para Increment, Decrement y Random: mínimo 65 y máximo 64. `frameLen(0)` y `frameLen(5)` dan 65. En rojo, el ejecutable cae con una división entera entre cero; se anota la salida real.
  - `minAboveMaxIsOneLength`, con datos para Increment, Decrement y Random: mínimo 256, máximo 64 y `setNumPackets(10)`. `frameLen(i)` da 256 para i de 0 a 3; `frameSizeVariableCount()` da 1; `frameVariableCount()` da 1; `frameLenAvg()` da 256.
  - `validRangeCount`: mínimo 64 y máximo 66 en Increment. Con `setNumPackets(10)`, `frameSizeVariableCount()` da 3; con `setNumPackets(2)`, da 2.
  - `countIsAtLeastOne`: Increment, mínimo 64, máximo 66 y `setNumPackets(0)`. `frameSizeVariableCount()` da 1.
- **Casos del helper**, `checkFrameLengthInput_data()` y `checkFrameLengthInput()` con una tabla de modo, len, min, max y campo esperado (límites 64 y 16384). En cada fila, `error` está vacío si y solo si el campo es `None`:
  - Fixed: "128" da None; "10", "", "16385" y "abc" dan Length; "64" y "16384" dan None; "128" con min y max vacíos da None.
  - Increment: min "64", max "1518" y len "" da None; min "1518" y max "64" da Min; min "10" y max "64" da Min.
  - Random: min "64" y max "" da Max; min "64" y max "64" da None.
  - Decrement: min "64" y max "20000" da Max.
  - IMIX con todo vacío da None.
  - Además, el texto de mínimo mayor que máximo contiene "1518" y "64", y el de fuera de rango contiene "64" y "16384".
- **Regresión:** `ctest --preset msvc-release` completo (hoy 29 tests; con este, 30).
- **Linux:** en WSL, `ctest --preset linux-release`, con `common/streambase.cpp`, `client/streamconfigdialog.cpp` y `client/portgroup.cpp` recompilados (`touch`) y sin ningún `warning` en la salida del build.
- **Sin probar con tests:** el diálogo (ningún test construye `StreamConfigDialog`, que necesita `OstProtocolWidgetFactory`, `appSettings` y `mainWindow`) y D29 (ningún test construye `PortGroup`). Se revisan en el código; dilo así en el informe.

## Criterios de aceptación
- [ ] Rojo antes del código: el test cae (división entre cero) o falla (`frameSizeVariableCount()` negativo), y el helper no compila porque no existe. Salidas reales en el informe.
- [ ] Verde: `tst_framelen` y el resto pasan en Windows y en WSL.
- [ ] Con un rango válido, los resultados son los de antes (`incrementAndDecrementWrap`, `validRangeCount` y `tst_streamrandom`).
- [ ] `isCurrentStreamValid()` llama al helper antes de todo lo demás, y avisa, cambia de pestaña y enfoca el campo.
- [ ] `when_configApply()` emite `applyFinished()` cuando no hay conexión.
- [ ] Ningún aviso nuevo de MSVC ni de GCC en los archivos tocados.
- [ ] No se modificó ningún archivo fuera del alcance.
- [ ] Comandos de test exactos y resultados reales en el informe.

## Riesgos y rollback
- **Un stream guardado con el rango invertido cambia de comportamiento:** antes dividía entre cero o enviaba longitudes fuera del rango; ahora envía la longitud mínima. Es el arreglo buscado.
- **El aviso aparece también con Prev y Next:** es intencionado, porque esos botones ya validan.
- **Rollback:** `git revert` del commit de la tarea; no hay datos ni formatos que migrar.

## Aprobaciones
- Revisión de Opus: aprobada (PASS en una ronda; ver "Revisión de Opus").
- Aprobación del usuario: no hace falta (riesgo medio, sin dependencias, red real, push ni release). El usuario pidió la tarea: "Sí, OST-025". La prueba en vivo la aprobó aparte: "Si" a probar el aviso por UIA en el loopback y sin tráfico, y "Sí, con Backspace (Recomendado)" a los mensajes de teclado dirigidos.

## Informe del implementer
**Archivos tocados**
- `common/streambase.cpp`: `frameLen()` Increment/Decrement con guarda `range <= 0` -> `frameLenMin()`; `frameSizeVariableCount()` con rango mínimo 1 y `qMax(count, 1)` al final; `frameLenAvg()` devuelve `frameLenMin()` si min > max.
- `client/framelencheck.h` (nuevo): `FrameLengthField`, `FrameLengthCheck`, `checkFrameLengthInput()` con los 4 textos en el contexto `StreamConfigDialog`.
- `client/streamconfigdialog.cpp`: `#include "framelencheck.h"` y bloque al inicio de `isCurrentStreamValid()` (aviso, pestaña `packetConfigTab`, foco y `selectAll()`, `return false`).
- `client/portgroup.cpp`: `when_configApply()` emite `applyFinished()` (con `qWarning`) si no hay conexión.
- `tests/tst_framelen.cpp` (nuevo) y `tests/CMakeLists.txt` (entrada `tst_framelen`).

**Decisiones**
- Increment y Decrement comparten un solo `case` con `range` local; el resultado con rango válido es idéntico.
- `frameSizeVariableCount()`: `qMax(.., 1)` en el rango y de nuevo al final (cubre `frameCount()` = 0).
- Helper: `parse` usa `QString::toInt(&ok, 10)` y comprueba el rango; el índice de `cmbPktLenMode` coincide con `FrameLengthMode` (`streamconfigdialog.cpp:1012`, `:1099`).
- `qWarning("%s: ...", __FUNCTION__)` en D29, como el resto del archivo.

**Rojo** (dos pasos)
1. Test sin helper: `cmake --build --preset msvc-release --target tst_framelen` -> `tst_framelen.cpp(22): fatal error C1083: No se puede abrir el archivo incluir: 'framelencheck.h': No such file or directory`.
2. Con el helper y `streambase.cpp` sin arreglar: `tst_framelen.exe` -> `A crash occurred ... While testing minOneAboveMaxDoesNotDivide ... Exception code : 0xc0000094` (división entera entre cero); `ctest -R tst_framelen`: `0% tests passed, 1 tests failed out of 1 ... 29 - tst_framelen (NUMERICAL)`.

**Verde Windows**
- `cmake --build --preset msvc-release 2>&1 | Select-String 'warning C|error|FAILED|ninja: '` -> sin líneas (ningún aviso ni error).
- `ctest --preset msvc-release` -> `100% tests passed, 0 tests failed out of 30` (`29/30 tst_framelen Passed`).

**Verde WSL**
- `touch` de los 3 .cpp y `cmake --build --preset linux-release` -> `build=0`.
- `grep -n warning out/ost025-linux-build.txt` -> 1 línea: `common/streambase.cpp:678:60: warning: 'QVariant::Type QVariant::type() const' is deprecated` (`findValue.type()` en `StreamBase::findReplace`, línea que no se tocó: aviso previo, no nuevo).
- `ctest --preset linux-release` -> `100% tests passed, 0 tests failed out of 30`.

**`git diff --check`:** limpio (código de salida 0).

**No ejecutado:** el diálogo (`isCurrentStreamValid()`) y D29 (`when_configApply()`) no tienen test: ningún test construye `StreamConfigDialog` ni `PortGroup`; solo revisados en el código. No se probó la GUI, ni drone ni red.

**Riesgos y límites:** los de la sección de riesgos del brief; el truncado `quint16` de valores >65535 (fuera de alcance) sigue igual.

## Revisión de Opus

**Veredicto: PASS** en una ronda.

**Comprobado por Opus**
- **Diff real:** `common/streambase.cpp`, `client/framelencheck.h`, `client/streamconfigdialog.cpp`, `client/portgroup.cpp`, `tests/tst_framelen.cpp` y `tests/CMakeLists.txt`, todos dentro del alcance. `git diff --check` sale limpio.
- **El rojo del implementer encaja con el fallo:** `0xc0000094` es `STATUS_INTEGER_DIVIDE_BY_ZERO`.
- **Windows,** con los cambiados recompilados (`touch`):
  - `cmake --build --preset msvc-release` recompila `streambase.cpp.obj`, `portgroup.cpp.obj`, `streamconfigdialog.cpp.obj` y `tst_framelen.cpp.obj`;
  - ningún `warning`, `error C` ni `FAILED` en la salida;
  - `ctest --preset msvc-release`: `100% tests passed, 0 tests failed out of 30`.
- **WSL:**
  - `cmake --build --preset linux-release` da `build=0` y recompila los mismos 4 objetos;
  - `grep warning` da una línea, `common/streambase.cpp:678:60: warning: 'QVariant::Type QVariant::type() const' is deprecated`. Es `findValue.type()` en `StreamBase::findReplace`, que no se tocó y ya estaba en la base (`e9ed5f5`, línea 667). Hasta ahora no salía porque `streambase.cpp` no se había recompilado en WSL desde Qt 6.12. Va al plan como punto pendiente;
  - `ctest --preset linux-release`: `100% tests passed, 0 tests failed out of 30`.

**`qt-cpp-review`**
- **Linter:** solo DEP-7 (`qMin`/`qMax`) en `common/streambase.cpp:502`, `:503` y `:514`. El archivo ya usaba `qMin` en esa función (estilo de upstream), así que se deja.
- **Análisis:**
  - sin problemas de propiedad, hilos ni contratos de modelos;
  - `checkFrameLengthInput()` es pura (el lambda captura dos `int` por valor);
  - con un rango válido, `frameLen()` hace las mismas operaciones que antes;
  - los campos que el diálogo enfoca son los que el modo usa, que están activos.
- **Nit:** la fila "fixed ignores min and max" repite la de "fixed ok". No falta cobertura: unos min y max vacíos darían error en un modo de rango, así que ya demuestran que Fixed los ignora.

**`security-review` (entrada que llega a drone)**
- El arreglo está en `common/`, que drone enlaza. Un cliente que envíe `frame_len_min = frame_len_max + 1` en Increment o Decrement ya no tumba drone: antes era `0xc0000094` en Windows y SIGFPE en Linux, ahora envía la longitud mínima.
- `frameSizeVariableCount()` ya no devuelve un número negativo, tampoco cuando `frameCount()` es negativo (con `numPackets` mayor que `INT_MAX`).
- **Corrección del brief:** el rango invertido no colgaba drone, porque `server/abstractport.cpp:348-349` pone `x = 0` cuando `n == 0`. El problema eran las longitudes fuera del rango.
- **Quedan:** el truncado `quint16` de los campos `uint32` del proto (fuera de alcance; acota los valores y no hace caer nada) y el aviso de GCC.

**`qt-ui-design` (aviso del diálogo)**
- Título "Invalid Frame Length", con `tr()`.
- El texto dice qué campo falla y los límites permitidos, o los dos valores en conflicto (WCAG 3.3.1 y 3.3.3). El aviso lleva su icono además del texto.
- Al cerrarlo, se ve la pestaña de la longitud y el foco vuelve al campo con el texto seleccionado, así que se corrige con el teclado.
- Quedan para la tarea de interfaz (G33): la validación al salir del campo, el motivo junto al campo y OK desactivado.

**No verificado**
- El diálogo no tiene test, pero se probó después en vivo (ver "Prueba en vivo").
- D29 no tiene test ni prueba en vivo: el estado del socket que lo dispara es transitorio. Se revisó en el código.

## Prueba en vivo del aviso

Ejecutada el 2026-12-06 tras el commit `dbfc8c0`, con ese código instalado en `out/live-test/ost025`, en modo portable (`User=ost025`). `bin/drone.ini` solo incluye `Adapter for loopback traffic capture`. El log de la GUI (`-d`) es `out/live-test/gui-ost025-1.log`, con 426 líneas, fuera de git.

**Cómo se manejó la GUI**
- Por UIA (Select, SetValue, ExpandCollapse, SetFocus, `WindowPattern.Close`) y con mensajes de teclado dirigidos por `PostMessage`, solo a ventanas de `ostinato.exe`: flechas, Return, Escape y Backspace, nunca texto.
- New Stream se abrió con el menú Streams abierto por UIA más Down y Return, así que el diálogo corrió desde el bucle de eventos. Las teclas y SetFocus fueron necesarios porque `SelectionItem.Select` no fija el puerto actual.
- OK se pulsó con Return, con el foco en `pbOk`, para que el aviso también corriera desde el bucle de eventos y UIA pudiera leerlo.

| Paso | Resultado |
|---|---|
| V0 | drone escucha solo en `127.0.0.1:7878`, con el token automático (`auth_token: "<redacted>"`, línea 54). Hay un solo puerto, "Port 0: if0 (Adapter for loopback traffic capture)" |
| V1 | PASS. Random con mínimo 256 y máximo 64, y OK desde la pestaña Stream Control. Sale "Invalid Frame Length": "Minimum frame length (256 bytes) must not be greater than maximum frame length (64 bytes).", con el icono de aviso y un botón OK. Tras cerrarlo con Return, el diálogo sigue abierto en Protocol Selection, con el foco en `lePktLenMin` (256) |
| V2 | PASS. Un solo Backspace vacía el mínimo, lo que confirma que el texto estaba seleccionado. OK da "Minimum frame length must be a whole number from 64 to 16384 bytes."; Escape lo cierra y el foco sigue en `lePktLenMin` |
| V3 | PASS. Fixed con "6" (un Backspace sobre "64"), el valor intermedio que OST-023 no pudo escribir en B10, y OK desde Packet View. Sale "Frame length must be a whole number from 64 to 16384 bytes.". Tras cerrarlo, el diálogo vuelve a Protocol Selection con el foco en `lePktLen` ("6"). El mínimo vacío, desactivado en Fixed, no cuenta |
| V4 | PASS. Fixed 128 y OK: no sale ningún aviso de longitud, el diálogo se cierra y "ost025-random" aparece en la lista. Con los protocolos por defecto tampoco sale el de preflight. No se pulsó Apply |
| V5 | PASS. La GUI se cerró con `WindowPattern.Close`. No quedó ningún `ostinato.exe` ni `drone.exe`, y nada escucha en 7878. El log no tiene `addStream`, `modifyStream`, `deleteStream`, `build`, `startTransmit` ni `startCapture`, ni avisos ni errores |

**Observaciones de interfaz (`qt-ui-design`)**
- El icono del aviso es una imagen sin nombre accesible, el estándar de `QMessageBox`. El título y el texto ya dan el sentido, así que no se pierde información.
- Tras el aviso, el foco va a un campo cuyo nombre accesible es "Frame Length (including FCS)", el mismo que el de los otros tres: un lector de pantalla no distingue el mínimo de la longitud. Es el punto G30 del plan.

**Veredicto de la prueba: PASS.** D28 queda probado en vivo, también con un valor intermedio.
