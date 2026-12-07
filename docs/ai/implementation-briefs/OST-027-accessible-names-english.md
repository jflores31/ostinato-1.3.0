# Brief de implementación — OST-027: nombres accesibles, Port Configuration en inglés y aviso de preflight

- **Plan:** Ostinato Next Plan Maestro, "Mejoras pendientes", puntos G30, G31 y G32 (auditoría `qt-ui-design` de OST-023). G33 a G35 van en OST-028.
- **Riesgo (§34.7):** bajo. Son textos, propiedades de accesibilidad, un helper puro y los botones de un aviso, sin cambios de lógica de red ni de drone.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `77e01af`.

## Objetivo
1. Cada campo de entrada que señaló la auditoría tiene un nombre accesible propio que incluye su etiqueta visible: longitud de trama, tasas y rejilla de MAC.
2. La pista de Apply se lee sin el carácter de objeto (U+FFFC) donde va el icono.
3. Port Configuration y el enlace de la vista de puertos vacía quedan en inglés, como el resto de la GUI.
4. El aviso de preflight usa botones con verbo, con "Go Back" por defecto, y el título pasa por `tr()`.

## Comportamiento actual (evidencia del scout, verificada por Opus)
### G30, nombres accesibles
- `client/streamconfigdialog.ui:84-160`: `cmbPktLenMode`, `lePktLen`, `lePktLenMin` y `lePktLenMax` están dentro del `QGroupBox` `gbFrameLength` ("Frame Length (including FCS)"), sin `buddy` ni `accessibleName`. Las etiquetas "Min" (`label_18`, `:119-122`) y "Max" (`label_19`, `:143-146`) no tienen `buddy`. Sin nombre propio ni buddy, Qt toma como nombre el título del grupo, así que los cuatro se llaman igual en UI Automation (comprobado en vivo en OST-023 y OST-025).
- `client/streamconfigdialog.ui:984-1048`: pasa lo mismo con `lePacketsPerSec`, `leBurstsPerSec` y `leBitsPerSec`, que están dentro del grupo "Rate" (`:987`) y cuyas etiquetas visibles son los radio buttons "Packets/Sec", "Bursts/Sec" y "Bits/Sec".
- `common/mac.ui`: `cmbDstMacMode`, `leDstMac`, `leDstMacCount`, `leDstMacStep`, `cmbSrcMacMode`, `leSrcMac`, `leSrcMacCount` y `leSrcMacStep` no tienen `accessibleName` ni `buddy`. Las etiquetas son cabeceras de columna ("Mode", "Address", "Count", "Step", `:18-43`) y de fila ("Destination", "Source", `:46-50`, `:101-105`). La clase es `MacConfigForm` (`common/macconfig.h:26-32`), en `ostprotogui`.
- `client/portswindow.cpp:466-478` (`renderApplyHint()`): cambia `{transmit}` por el `<img>` de `richTextIcon()` (`client/richtexticon.cpp:61-75`, sin `alt`), así que el texto accesible del `QLabel` `applyHint` lleva un U+FFFC ("click ￼ to transmit packets", visto por UIA en OST-023). Los textos están en `:396`, `:447-454`, sin `tr()`.
- Convención existente: `client/tokendialog.cpp:45-48` usa `setAccessibleName(tr("Token"))` y `setBuddy`. Ningún `.ui` tiene hoy `accessibleName`.
- `client/portconfigdialog.ui:46-48` y `:126`: estilos fijos `font-size: 9pt; font-weight: 600;` y `font-size: 9pt; color: #888888;`.
  - El tamaño fijo no sigue el tamaño de texto del sistema (WCAG 1.4.4, y `CLAUDE.md`: "a theme never fixes one").
  - `#888888` sobre blanco da 3,5:1, por debajo de 4,5:1 (WCAG 1.4.3).

### G31, idioma
Textos en español del `.ui`, con su versión en inglés:

| Línea | Español | Inglés |
|---|---|---|
| `client/portconfigdialog.ui:20` | "Configuración del Puerto" | "Port Configuration" |
| `:41` | "Descripción" | "Description" |
| `:54` | "Nombre descriptivo del puerto (opcional)" | "Descriptive name for the port (optional)" |
| `:61` | "Modo de Transmisión" | "Transmit Mode" |
| `:82` | "Streams Secuenciales" | "Sequential Streams" |
| `:92` | "Streams Intercalados" | "Interleaved Streams" (es el nombre que usa `client/streamconfigdialog.cpp:1257-1262`) |
| `:102` | "Reserva" | "Reservation" |
| `:123` | "Reservado por: " | "Reserved by: " |
| `:133` | "Reservar este puerto" | "Reserve" |
| `:143` | "Control Exclusivo" | "Exclusive Control" |
| `:150` | "Estadísticas de Stream" | "Stream Statistics" |

- `client/portconfigdialog.cpp:55-67`: los textos de reserva se fijan en inglés desde el código, sin `tr()`.
- `client/portswindow.ui:100`: el enlace `emptyHelp` dice "Ver guía de inicio rápido"; pasa a "Quick start guide", con el mismo `href`.
- `client/mainwindow.cpp:449` ("Versión %1 · %2") y `client/about.ui` se quedan como están: van con los cambios locales del About, que no se commitean.
- No hay infraestructura de traducción (`.ts`, `QTranslator`): solo cambia el texto fuente.

### G32, aviso de preflight
- `client/streamconfigdialog.cpp:1273-1285`: `QMessageBox::warning(this, "Preflight Check", ... + tr("<p>Ignore?</p>"), QMessageBox::Yes | QMessageBox::No, QMessageBox::No)`. El título no pasa por `tr()`, y los botones Yes y No obligan a releer la pregunta.
- Lo llaman OK (`:1336`), Prev (`:1296`) y Next (`:1316`).
- **Corrección de la auditoría:** con los valores por defecto (MAC en Resolve, más Payload) `preflightCheck()` no avisa (`common/mac.cpp:404-405`, `:413-414`). Avisa si se añade IPv4 con las direcciones a cero (`common/ip4.cpp:887-900`), que es el aviso que se quiere. No se cambia.

## Comportamiento deseado
### G30
- **`client/streamconfigdialog.ui`,** con las propiedades `accessibleName` en el `.ui` y sin cambios de layout:

  | Widget | `accessibleName` |
  |---|---|
  | `cmbPktLenMode` | "Frame length mode" |
  | `lePktLen` | "Frame length" |
  | `lePktLenMin` | "Min frame length" |
  | `lePktLenMax` | "Max frame length" |
  | `lePacketsPerSec` | "Packets/Sec" |
  | `leBurstsPerSec` | "Bursts/Sec" |
  | `leBitsPerSec` | "Bits/Sec" |

  Además, `buddy` de `label_18` → `lePktLenMin` y de `label_19` → `lePktLenMax`.
- **`common/mac.ui`:** `accessibleName` "Destination MAC mode", "Destination MAC address", "Destination MAC count" y "Destination MAC step", y lo mismo con "Source".
- **Pista de Apply:** un helper puro `QString applyHintAccessibleText(const QString &hintTemplate)` en un archivo nuevo `client/applyhinttext.h` (inline, cabecera GPL del repo).
  - Cambia `{transmit}` por `QCoreApplication::translate("PortsWindow", "the Start Tx button")` y quita el HTML con `QTextDocumentFragment::fromHtml(...).toPlainText()`.
  - `{error}` va dentro de un atributo y desaparece con el HTML.
  - `renderApplyHint()` llama a `applyHint->setAccessibleName(applyHintAccessibleText(applyHintText_))`. Con una pista vacía, el nombre queda vacío.
  - Los tres textos de la pista pasan por `tr()`, con los mismos textos en inglés.
- **`client/portconfigdialog.ui`:** el label de la descripción queda con `font-weight: 600;` solo, y `reservedBy` sin `styleSheet`, así que toma el color y el tamaño del tema.

### G31
- Los textos de la tabla de arriba, en `client/portconfigdialog.ui` y en `client/portswindow.ui:100`.
- Los textos de `client/portconfigdialog.cpp:55-67` pasan por `tr()`, sin cambiar el inglés.

### G32
Un helper en un archivo nuevo, `client/preflightbox.h` (inline o con su `.cpp`, cabecera GPL del repo):
```cpp
struct PreflightButtons { QPushButton *goBack; QPushButton *continueAnyway; };
PreflightButtons setupPreflightBox(QMessageBox &box, const QStringList &problems);
```
- **Contenido:**
  - icono `QMessageBox::Warning`;
  - título `tr("Preflight Check")`, con `QCoreApplication::translate("StreamConfigDialog", ...)` si es una función libre;
  - texto: el mismo `<p>We found possible problems with this stream -</p>`, con la lista en `<ul><li>`, y al final `<p>Continue anyway?</p>`.
- **Botones:**
  - "Go Back", con `QMessageBox::RejectRole`, botón por defecto y de Escape;
  - "Continue Anyway", con `QMessageBox::AcceptRole`.
- **Uso en `isCurrentStreamValid()`:**
  ```cpp
  QMessageBox box(this);
  auto b = setupPreflightBox(box, log);
  box.exec();
  ```
  Solo se sigue si `box.clickedButton() == b.continueAnyway`. Si no, se devuelve false, como hacía el No.

## Alcance permitido
- `client/streamconfigdialog.ui`: solo `accessibleName` y los dos `buddy`.
- `common/mac.ui`: solo `accessibleName`.
- `client/portconfigdialog.ui` y `client/portconfigdialog.cpp`.
- `client/portswindow.ui`: solo el texto de `emptyHelp`.
- `client/portswindow.cpp`: `renderApplyHint()` y los textos de la pista.
- `client/streamconfigdialog.cpp`: solo el bloque del preflight.
- `client/applyhinttext.h` y `client/preflightbox.h`, más `.cpp` si hace falta (nuevos), y `client/CMakeLists.txt` si hay que añadir archivos.
- `tests/tst_accessiblenames.cpp` (nuevo) y `tests/CMakeLists.txt`.
- Este brief: solo la sección "Informe del implementer", que se añade al final.

## Fuera de alcance
- G33, G34 y G35 (OST-028).
- El About: `client/mainwindow.cpp:449` y `client/about.ui`.
- Infraestructura de traducción.
- El `<img>` sin `alt` de `client/portstatsmodel.cpp:223-231`, el color fijo `#ccccff` de `client/streamconfigdialog.ui:29-35` y el `Qt::red` de `client/portmodel.cpp:180`: se anotan, no se cambian.
- Cambios de layout o de comportamiento de los diálogos, salvo los botones del preflight.
- Otros campos con nombres repetidos que encuentres: van en el informe, no se arreglan.

## Interfaces y compatibilidad
- **C++/Qt/API:** dos helpers nuevos (`applyHintAccessibleText()`, `setupPreflightBox()`), sin cambios en las clases existentes.
- **Protobuf, sesiones y PCAP:** sin cambios.
- **Windows y Linux:** el mismo código.
- **Compatibilidad hacia atrás:** cambian textos visibles: Port Configuration en inglés y los botones del preflight.

## Dependencias y licencia
- Ninguna. `QTextDocumentFragment` está en Qt Gui, que ya se enlaza.

## Tests
- **`tests/tst_accessiblenames.cpp`** (nuevo, cabecera GPL, `QTEST_MAIN`, offscreen), con los nombres leídos por `QAccessible::queryAccessibleInterface(w)->text(QAccessible::Name)`, que es lo que ve UI Automation:
  - `macConfigNames`: construye `MacConfigForm` y comprueba los 8 nombres.
  - `streamConfigNames`: los 7 nombres de `client/streamconfigdialog.ui`, y que `label_18->buddy()` es `lePktLenMin` y `label_19->buddy()` es `lePktLenMax`.
    - **Opción A, la preferida:** `Ui::StreamConfigDialog::setupUi()` sobre un `QDialog`, con el `.ui` en el target del test (AUTOUIC). Los widgets propios son `DumpView` (`client/dumpview.*`) y `VariableFieldsWidget` (`client/variablefieldswidget.*`).
    - **Opción B, si A arrastra demasiadas fuentes del cliente:** leer el XML del `.ui` con `QXmlStreamReader` y comprobar las propiedades. El informe dice cuál se usó y por qué.
  - `portConfigIsEnglish`:
    - `Ui::PortConfigDialog::setupUi()` sobre un `QDialog`;
    - `windowTitle() == "Port Configuration"`;
    - ningún texto visible (`windowTitle`, y el `text`, `title` o `placeholderText` de los hijos) tiene caracteres fuera de ASCII;
    - comprueba los textos de "Sequential Streams", "Interleaved Streams", "Exclusive Control" y "Stream Statistics";
    - el label de la descripción y `reservedBy` no llevan `font-size` ni `color` en su `styleSheet`.
  - `applyHintAccessibleText` (tabla):
    - "Click {transmit} to transmit packets" da "Click the Start Tx button to transmit packets";
    - "Configuration has changed - <font color='{error}'><b>click Apply</b></font> to activate the changes" da "Configuration has changed - click Apply to activate the changes";
    - "Configuration activated" queda igual;
    - una pista vacía da "";
    - ninguna salida tiene U+FFFC.
  - `preflightBox`:
    - `QMessageBox box; auto b = setupPreflightBox(box, {"Problem one", "Problem two"});`;
    - título "Preflight Check";
    - `b.goBack->text() == "Go Back"` y `b.continueAnyway->text() == "Continue Anyway"`;
    - `box.defaultButton() == b.goBack` y `box.escapeButton() == b.goBack`;
    - `box.buttonRole(b.goBack) == QMessageBox::RejectRole`;
    - el texto contiene `<li>Problem one</li>` y `<li>Problem two</li>`;
    - no salen los botones estándar Yes ni No.
- **TDD:** los tests se escriben primero y fallan, o no compilan si los helpers todavía no existen. El informe copia la salida roja.
- **Windows:** `cmake --build --preset msvc-release` sin avisos nuevos, y `ctest --preset msvc-release` (31 tests con el nuevo).
- **Linux (WSL):** `cmake --build --preset linux-release` y `ctest --preset linux-release`, con `grep -n warning` del log.
- **Prueba en vivo, después, la hace Opus:** aprobada por el usuario ("Sí, con teclas (Recomendado)").

## Criterios de aceptación
- [ ] Los tests nuevos fallan antes del cambio (salida roja real en el informe) y pasan después.
- [ ] `ctest` en verde en Windows y en WSL; sin avisos nuevos en los dos builds.
- [ ] Solo cambian los archivos del alcance.
- [ ] Ningún archivo del cliente que se toque deja textos en español visibles en la GUI, salvo el About, fuera de alcance.
- [ ] El informe trae los comandos exactos y sus resultados reales.

## Riesgos y rollback
- **Riesgo:** un `accessibleName` fijado tapa la etiqueta visible si un día cambia. Mitigación: los nombres incluyen el texto visible (WCAG 2.5.3).
- **Riesgo:** quien use el preflight con el teclado ve que Return ya no continúa, porque el botón por defecto sigue siendo el de volver, como el No de antes.
- **Rollback:** `git revert` del commit de la tarea.

## Aprobaciones
- Revisión de Opus: PASS en la segunda ronda, y prueba en vivo PASS (ver "Revisión de Opus" y "Prueba en vivo").
- Aprobación del usuario: el riesgo es bajo. El usuario eligió la tarea y sus decisiones: "Si continua con la siguiente tarea", "Inglés (Recomendado)", "Partir en dos (Recomendado)" y, para la prueba en vivo, "Sí, con teclas (Recomendado)".

## Informe del implementer

### Archivos cambiados
- `client/streamconfigdialog.ui`: 7 `accessibleName` y los `buddy` de `label_18` y `label_19`.
- `common/mac.ui`: 8 `accessibleName` (Destination/Source MAC mode, address, count, step).
- `client/portconfigdialog.ui`: textos en inglés, sin `font-size`/`color` fijos en `label` y `reservedBy`.
- `client/portconfigdialog.cpp`: los textos de reserva pasan por `tr()` (`%1` con `.arg(currentUser)`; el inglés no cambia).
- `client/portswindow.ui`: solo el texto de `emptyHelp` ("Quick start guide").
- `client/portswindow.cpp`: textos de la pista con `tr()`, `renderApplyHint()` fija `setAccessibleName(applyHintAccessibleText(...))`, y el `#include "applyhinttext.h"`.
- `client/streamconfigdialog.cpp`: bloque del preflight (usa `setupPreflightBox`) y `#include "preflightbox.h"` (necesario, fuera del bloque).
- `client/applyhinttext.h` (nuevo, inline), `client/preflightbox.h` (nuevo, inline).
- `tests/tst_accessiblenames.cpp` (nuevo) y `tests/CMakeLists.txt` (entrada `tst_accessiblenames` + `AUTOUIC_SEARCH_PATHS` hacia `client/`).
- No se tocó `client/CMakeLists.txt`, `mainwindow.cpp` ni `about.ui`. Todos los archivos existentes usan fin de línea LF y se mantuvo (el diff solo tiene las líneas cambiadas).

### Decisiones
- `streamConfigNames`: **opción A** (`Ui::StreamConfigDialog::setupUi()` sobre un `QDialog`). Compila en el test `dumpview.*`, `variablefieldswidget.*(.ui)` y el mismo juego de fuentes de `tst_portcapture` (stream, port, fieldedit, findreplace, mandatoryfieldsgroup, devicegroupdialog), porque `VariableFieldsWidget` usa `Stream`; el test define `QMainWindow *mainWindow = nullptr` (lo pide `port.cpp`). Son unas 20 fuentes, el mismo patrón que ya usan otros tests, así que no hizo falta la opción B.
- `portConfigIsEnglish` usa `ui_portconfigdialog.h` por AUTOUIC; hizo falta `AUTOUIC_SEARCH_PATHS` hacia `client/` para que el `#include "ui_*.h"` del test encuentre los `.ui`.
- En Linux, `QAccessible` devuelve el texto actual como nombre de un `QComboBox` (`"Fixed"`), así que en el test, bajo `#ifdef Q_OS_UNIX`, para los combos se lee la propiedad `accessibleName()`. En Windows se lee por `QAccessible` (lo que ve UIA).
- Los nombres: "Frame length mode", "Frame length", "Min frame length", "Max frame length", "Packets/Sec", "Bursts/Sec", "Bits/Sec", y los 8 de la rejilla MAC, tal como pide el brief. `applyHintAccessibleText` devuelve `""` con la pista vacía.
- El texto de `QTextDocumentFragment` con `{error}` sin sustituir emite `QWARN: Unknown color name '{error}'` en el test (inocuo; el nombre accesible sale bien). En producción el helper recibe la plantilla, igual que en el test.

### Tests
`tst_accessiblenames`: `macConfigNames` (8 nombres), `streamConfigNames` (7 nombres + 2 buddies), `portConfigIsEnglish` (título, 4 textos, ASCII en todos los textos visibles, sin `font-size`/`color`), `applyHintAccessibleText` (5 filas: transmit, error, plain, activated with icon, empty; ninguna con U+FFFC), `preflightBox` (título, icono, textos, default/escape, roles, `<li>`, sin Yes/No: 2 botones).

### Red
Comando: `cmake --build --preset msvc-release --target tst_accessiblenames` con las cabeceras `applyhinttext.h`/`preflightbox.h` vacías (solo cabecera GPL). Salida real (compilación fallida, el test no llegó a ejecutarse):
```
tst_accessiblenames.cpp(168): error C2039: "applyHintAccessibleText": no es un miembro de "`global namespace'"
tst_accessiblenames.cpp(168): error C2660: 'TestAccessibleNames::applyHintAccessibleText': la función no acepta 1 argumentos
tst_accessiblenames.cpp(176): error C3861: 'setupPreflightBox': no se encontró el identificador
tst_accessiblenames.cpp(184): error C2661: 'QTest::qCompare': ninguna función sobrecargada acepta 5 argumentos
ninja: build stopped: subcommand failed.
```
(Antes hubo un fallo de AutoUic por no encontrar `portconfigdialog.ui`, resuelto con `AUTOUIC_SEARCH_PATHS`.) Los fallos por contenido (nombres, inglés) no se vieron en rojo en Windows: esas propiedades se añadieron justo después, junto con los helpers.

### Green
- Windows: `cmake --build --preset msvc-release` (log `out/ost027-build-win.txt`), `Select-String 'warning C|warning:|error|FAILED'` sin coincidencias; `exit=0`. `ctest --preset msvc-release -R tst_accessiblenames`: Passed (9 funciones/filas). `ctest --preset msvc-release`: 100% tests passed, 0 failed out of 31.
- WSL: `cmake --build --preset linux-release` `build=0`; `ctest --preset linux-release`: 100% tests passed, 31/31 (tras el ajuste de los combos; antes de él `macConfigNames` y `streamConfigNames` fallaban en Linux con `Actual "Fixed"`).
- Avisos Linux (`grep -n warning out/ost027-build-linux.txt` en la primera compilación): `-Wformat` en `common/pdmlreader.cpp:271` y en `client/dumpview.cpp:182` y `:191` (`%d` con `qsizetype`). Son código existente que no se tocó; el de `dumpview.cpp` aparece ahora también al compilarlo en el target del test. En la segunda compilación (solo se recompiló el test) el grep no dio nada.

### Otros campos con nombre repetido o vacío (solo informe)
- Los `QSpinBox`/`QLineEdit` de `client/streamconfigdialog.ui` y de `common/*.ui` dentro de grupos (p. ej. `Packets/Burst`, `Bursts/Sec` bloques de "Packet Bursts", `Num Packets`) no se auditaron uno a uno; no se comprobaron. Los combos de modo de las demás páginas de protocolo (p. ej. `cmbDstMacMode` aparte) tampoco.
- El `<img>` sin `alt` de `client/portstatsmodel.cpp:223-231`, el color fijo `#ccccff` de `client/streamconfigdialog.ui:29-35` y `Qt::red` en `client/portmodel.cpp:180`: ya anotados en el brief, no se cambiaron.
- `client/portswindow.ui` `emptyHelp` conserva `font-size: 9pt` fijo en su `styleSheet` (fuera del alcance: solo se cambió el texto).

### Lo que no se ejecutó
- No se arrancó `ostinato.exe` ni `drone.exe` (prueba en vivo: la hace Opus). No se probó a mano el aviso de preflight ni el aspecto del diálogo Port Configuration.
- No se tocó la sesión de git (sin commit, add ni stash).

### Riesgos y limitaciones
- Los nombres accesibles fijados no seguirán un cambio futuro de la etiqueta visible (WCAG 2.5.3): los nombres la incluyen.
- `tr()` en `renderApplyHint`: las plantillas `{transmit}`/`{error}` se traducirían tal cual; no hay infraestructura de traducción.
- En `setupPreflightBox` los textos pasan por `QCoreApplication::translate("StreamConfigDialog", ...)`, contexto igual al de `StreamConfigDialog::tr`.
- Return en el aviso de preflight ya no continúa (el botón por defecto es "Go Back", como el No de antes).

### Ronda 2
Tres puntos de la revisión de Opus.

1. **`{error}` en `applyHintAccessibleText()` (`client/applyhinttext.h`):** el helper cambia `{error}` por `#000000` antes de parsear (con un comentario de una línea), así que el parser HTML ya no avisa `Unknown color name '{error}'`, que en la app saltaba cada vez que se dibuja la pista "Configuration has changed". `toPlainText()` descarta el color.
   - **TDD:** primero añadí `QTest::failOnWarning(QRegularExpression(".*"))` al inicio de `TestAccessibleNames::applyHintAccessibleText()` (más `#include <QRegularExpression>`).
   - **Red** (`tst_accessiblenames.exe -o out\ost027-red2.txt,txt`, con la salida de `ctest` no se veía el cuerpo):
     ```
     PASS   : TestAccessibleNames::applyHintAccessibleText(transmit)
     FAIL!  : TestAccessibleNames::applyHintAccessibleText(error) Received a warning that resulted in a failure:
     QTextHtmlParser::applyAttributes: Unknown color name '{error}'
     PASS   : TestAccessibleNames::applyHintAccessibleText(plain)
     ...
     Totals: 10 passed, 1 failed, 0 skipped, 0 blacklisted, 27ms
     ```
2. **`client/preflightbox.h`:** quité la lambda `tr`; ahora son llamadas directas a `QCoreApplication::translate("StreamConfigDialog", "...")` con cadenas literales (4 textos). Textos y comportamiento sin cambios.
3. **`tests/CMakeLists.txt`:** el comentario de `tst_accessiblenames` pasa a 3 líneas de 80 columnas como máximo. (Quedan otros comentarios largos de entradas anteriores, no míos.)

**Green**
- Windows: `cmake --build --preset msvc-release` (`out/ost027-build-win.txt`): sin avisos ni errores, `exit=0`. `tst_accessiblenames.exe`: `Totals: 11 passed, 0 failed` (la fila `error` pasa, sin QWARN de color). `ctest --preset msvc-release -R tst_accessiblenames`: Passed. `ctest --preset msvc-release`: 100% tests passed, 0 failed out of 31.
- WSL: `cmake --build --preset linux-release` `build=0`; `grep -n warning out/ost027-build-linux.txt`: sin salida; `ctest --preset linux-release`: 100% tests passed, 0 tests failed out of 31.
- El `QWARN` de fuentes de Qt ("Cannot find font directory ... Qt no longer ships fonts") sale en `macConfigNames` en Windows; es del entorno y no entra en el `failOnWarning`, que solo cubre la función de la pista.

## Revisión de Opus

**Ronda 1: FAIL menor.**
- `applyHintAccessibleText()` dejaba `{error}` dentro de `<font color='{error}'>`. El parser HTML de Qt avisaba entonces "Unknown color name '{error}'", y no solo en el test: en la app, cada vez que salía la pista "Configuration has changed".
- Nits:
  - el lambda `tr` de `preflightbox.h` ocultaba los textos a `lupdate`;
  - un comentario de más de 80 columnas en `tests/CMakeLists.txt`.
- El rojo de la ronda 1 solo fue de compilación.

**Ronda 2: PASS.**
- `{error}` se cambia por un color válido antes de parsear. El test de la pista lleva `QTest::failOnWarning(QRegularExpression(".*"))`, con un rojo real: "Received a warning that resulted in a failure: QTextHtmlParser::applyAttributes: Unknown color name '{error}'".
- `preflightbox.h` usa `QCoreApplication::translate()` con literales, y el comentario está partido.

### Diff y salidas reales de Opus
- **Diff:**
  - el diff real se limita al alcance del brief, más este brief, y `git diff --check` está limpio;
  - los `.ui` solo añaden `accessibleName` y los dos `buddy`, salvo los textos de Port Configuration y del enlace;
  - no se tocó nada del About.
- **Windows,** con los 10 archivos de la tarea tocados con `LastWriteTime`, `.ui` incluidos:
  - `cmake --build --preset msvc-release` recompila `macconfig.cpp`, `portconfigdialog.cpp`, `portswindow.cpp`, `streamconfigdialog.cpp` y `tst_accessiblenames.cpp`, con `build exit=0` y sin `warning` ni `error`;
  - `ctest --preset msvc-release`: `100% tests passed, 0 tests failed out of 31`.
- **WSL,** con `touch` de los mismos archivos más `client/dumpview.cpp` y `common/pdmlreader.cpp`:
  - `build=0`, con 51 objetos recompilados, y `ctest --preset linux-release` 31/31;
  - los únicos avisos son `-Wformat` (`%d` con `qsizetype`) en `common/pdmlreader.cpp:271` y en `client/dumpview.cpp:182` y `:191`. Son de upstream, en archivos que la tarea no cambia (punto nuevo D39). `dumpview.cpp` sale dos veces porque ahora también se compila para el test.

### `qt-cpp-review`
- El linter, sobre los archivos nuevos y las líneas tocadas, solo marca DEP-5 (`QPair`) y DEP-13 (`QChar`) en el test: estilo.
- Revisión manual:
  - `preflightbox.h` conserva el comportamiento del No por defecto, porque "Go Back" es el botón por defecto y el de Escape;
  - el `#ifdef Q_OS_UNIX` del test sigue a Qt, donde la interfaz del combo da el texto actual como nombre en Unix;
  - `tr()` con `%1` en los textos de reserva no cambia el resultado.

### `qt-ui-design`
- **WCAG 1.3.1, 4.1.2 y 2.5.3:** los 15 campos señalados tienen un nombre propio que incluye su etiqueta visible.
- **WCAG 1.1.1:** la pista de Apply nombra el icono con palabras.
- **WCAG 1.4.3 y 1.4.4:** se quitaron el `#888888` (3,5:1) y los `9pt` fijos de Port Configuration.
- El aviso de preflight usa verbos y mantiene la opción segura por defecto.
- **Pendiente, fuera del alcance:**
  - el `font-size: 9pt` de `emptyHelp`;
  - `averagePacketsPerSec` y `averageBitsPerSec` de la ventana principal sin nombre (los vio la prueba en vivo);
  - las muchas opciones "None" de Protocol Selection, cada una en su grupo;
  - el `<img>` sin `alt` de `portstatsmodel.cpp`, `#ccccff` y `Qt::red`.

## Prueba en vivo

El usuario la aprobó con "Sí, con teclas (Recomendado)".
- **Montaje:**
  - código de este diff instalado en `out/live-test/ost027`, fuera de git, en modo portable;
  - drone arrancado por la GUI solo en `127.0.0.1:7878`, con un solo puerto, el loopback (`PortList`);
  - Opus manejó la GUI por UIA, más flechas, Return y Escape por `PostMessage` a `ostinato.exe`, nunca texto.

| Paso | Resultado |
|---|---|
| V1 vista vacía | `emptyHelp` se lee "Quick start guide" |
| V5 File → Port Configuration... | Ventana "Port Configuration": "Description" (también el nombre del campo, por el buddy), "Transmit Mode", "Sequential Streams", "Interleaved Streams", "Reservation", "Unreserved", "Reserve", "Exclusive Control", "Stream Statistics". Escape la cierra sin enviar nada |
| V3 Streams → New Stream | Longitud: "Frame length mode", "Frame length", "Min frame length", "Max frame length". Stream Control: "Packets/Sec", "Bursts/Sec", "Bits/Sec". Protocol Data: los 8 nombres de la rejilla de MAC ("Destination MAC mode" … "Source MAC step") |
| V4 Ethernet II + IPv4 y OK | "Preflight Check" con los dos avisos de IP 0.0.0.0 y "Continue anyway?", y los botones "Go Back" y "Continue Anyway". Return cierra el aviso y el diálogo sigue abierto ("Go Back" por defecto); OK otra vez y "Continue Anyway" por UIA lo cierran y guardan el stream |
| V2 pista de Apply | Antes de Apply: "Configuration has changed - click Apply to activate the changes". Tras Apply: "Configuration activated - click the Start Tx button to transmit packets". Sin U+FFFC |
| V6 cierre | `WM_CLOSE` a la ventana principal: sin `ostinato` ni `drone`, y el puerto 7878 libre. Log de 800 líneas: ninguna llamada `startTransmit` ni `startCapture`, ningún "Unknown color", el token como `<redacted>`. El único `kRpcError` es la respuesta de `build`: "Source mac resolve failed ... Device matching stream's source IP not found", porque el stream de prueba deja la MAC en Resolve sin dispositivo emulado. Es lo que hace upstream, sin tráfico |
