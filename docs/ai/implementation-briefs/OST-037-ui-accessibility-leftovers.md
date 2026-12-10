# Brief de implementación — OST-037: resto de los pendientes de interfaz (punto G36)

- **Plan:** "Ostinato Next Plan Maestro", "Mejoras pendientes", punto G36 (pendientes de interfaz de OST-027 y OST-028); tarea 37, la última de las propuestas el 2026-12-09 para cerrar la Fase 1.
- **Riesgo (§34.7):** bajo. Solo cambian nombres accesibles, colores y tamaños de letra de la GUI; no toca drone, el `.proto` ni el RPC.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `e0e7da6` (ya en el PR #1).

## Objetivo
Cerrar los cinco pendientes de G36:
1. Las opciones "None" y "Other" de Protocol Selection, que un lector de pantalla oye sin su grupo.
2. Los `<img>` sin `alt`.
3. Los colores fijos `#ccccff` y `Qt::red`.
4. Los `14pt` y `10pt` fijos de la vista vacía.
5. `tvPacketTree` sin nombre accesible.

## Decisiones del usuario (2026-12-09)
- Pidió la tarea: "Sí, OST-037".
- **Campos hex:** "Fondo lila, texto negro (Recomendado)".
- **Puerto con cambios sin aplicar:** "Rojo AA y tooltip (Recomendado)".
- **Prueba en vivo:** "Sí, solo UIA (Recomendado)". La hace Opus.
- **Push:** "Sí, al PR #1 (Recomendado)", cuando pase la revisión.
- **Decidido por Opus, por convención:**
  - el formato de los nombres de las opciones, "<grupo>: None";
  - el nombre del árbol, "Packet fields";
  - los tamaños de la vista vacía, proporcionales a la fuente de la aplicación, con los factores que dan los 14 y 10 pt de hoy a 9 pt (el tamaño por defecto de Windows);
  - `alt` en los `<img>`: vacío en los decorativos y "Start Tx" en el icono de la pista de Apply.

## Comportamiento actual (evidencia del scout, verificada por Opus en `e0e7da6`)
1. **Opciones de Protocol Selection** (`client/streamconfigdialog.ui`):
   - Nueve opciones se llaman "None":
     - `rbL1None` (grupo "L1", `:215`), `rbFtNone` ("L2", `:257`), `rbL3None` ("L3", `:323`);
     - `rbVlanNone` ("VLAN", `:446`), `rbL4None` ("L4", `:482`), `rbL5None` ("L5", `:564`);
     - `rbPayloadNone` ("Payload", `:606`), `rbSpecialNone` ("Special", `:655`), `rbTrailerNone` ("Trailer", `:684`).
   - Siete se llaman "Other": `rbL1Other` (desactivada), `rbFtOther`, `rbL3Other`, `rbL4Other`, `rbL5Other`, `rbPayloadOther` y `rbTrailerOther`.
   - Ninguna tiene `accessibleName`.
2. **`<img>` sin `alt`:**
   - El tooltip de estado de `PortStatsModel` (`client/portstatsmodel.cpp:223-232`, `Qt::ToolTipRole`) tiene tres `<img>`, cada uno junto a su texto ("Link Up", "Transmit On", "Capture On").
   - `richTextIcon()` (`client/richtexticon.h:32`, `client/richtexticon.cpp:73-75`) escribe `<img>` sin `alt`. La usa solo la pista de Apply (`client/portswindow.cpp:474-477`), que ya tiene un nombre accesible en palabras (`client/applyhinttext.h`, OST-027).
   - Qt 6.12 admite `alt` en `<img>`, según la documentación "Supported HTML Subset".
3. **Colores fijos:**
   - `client/streamconfigdialog.ui:29-35` pone `background-color: #ccccff` en los `QLineEdit:enabled` con máscara "HH; " a "HH HH HH HH HH HH; " (los campos hexadecimales de los protocolos).
   - En los temas oscuros el texto del tema es claro y el contraste ronda 1,3:1. El negro sobre `#ccccff` da 13,6:1.
   - `client/portmodel.cpp:178-181`: un puerto con cambios sin aplicar (`port->isDirty()`) devuelve `QBrush(Qt::red)` en `Qt::ForegroundRole`. Sobre blanco da 4,0:1, por debajo de AA, y el color es la única pista en la lista de puertos.
   - `statusColor(StatusColor::Error, widget)` (`common/statuscolor.h:55`) da `#c42b1c` o `#ff99a4` según el fondo del widget, con AA en todos los temas.
4. **Vista vacía** (`client/portswindow.ui`):
   - `emptyTitle` (`:87`) tiene la hoja de estilo `font-size: 14pt; font-weight: 600;`, y `emptyHint` (`:95`) tiene `font-size: 10pt;`.
   - No siguen el tamaño de texto del sistema (WCAG 1.4.4).
   - `emptyHelp` ya no fija tamaño (OST-028).
   - Los temas siguen el tamaño del sistema con `QApplication::font().pointSizeF()` (`client/thememanager.cpp:158-162`).
   - `PortsWindow::changeEvent()` (`client/portswindow.cpp:176-192`) reacciona a `StyleChange`, `PaletteChange` y `DevicePixelRatioChange` con `updateThemedIcons()`.
5. **`tvPacketTree`** (`QTreeView`, `client/streamconfigdialog.ui:1305`) no tiene nombre accesible. A su lado, `vwPacketDump` tiene en el `.ui` "Packet hex dump" y una descripción (`:1316-1322`). Los dos comparten el modelo de selección (`client/streamconfigdialog.cpp:191-193`).
6. **Tests:**
   - `tests/tst_accessiblenames.cpp` construye `Ui::StreamConfigDialog` sobre un `QDialog` (`streamConfigNames`, `packetDumpName`) y compara nombres con `accessibleName(w)`.
   - `tests/tst_richtexticon.cpp` prueba `richTextIcon()`.
   - `tests/tst_statuscolor.cpp` prueba `statusColor()`.
   - Ningún test construye `PortModel` ni `PortsWindow`.

## Comportamiento deseado
1. **`client/streamconfigdialog.ui`:**
   - Cada opción "None" y "Other" lleva `accessibleName` "<título del grupo>: None" o "<título del grupo>: Other": "L1: None", "L2: None", "L3: None", "VLAN: None", "L4: None", "L5: None", "Payload: None", "Special: None", "Trailer: None", "L1: Other", "L2: Other", "L3: Other", "L4: Other", "L5: Other", "Payload: Other" y "Trailer: Other".
   - `tvPacketTree` lleva `accessibleName` "Packet fields" y `accessibleDescription` "Protocol fields of the packet. Selecting one highlights its bytes in the hex dump below."
   - La regla de los campos hexadecimales queda `{ background-color: #ccccff; color: #000000; }`, con los mismos selectores.
2. **`client/richtexticon.h/.cpp`:**
   - `richTextIcon(const QString &imagePath, int size, qreal devicePixelRatio, const QString &alt = QString())` escribe siempre el atributo `alt='<alt escapado con toHtmlEscaped()>'`, que queda `alt=''` si está vacío.
   - El resto del `<img>` no cambia.
3. **`client/portswindow.cpp`:**
   - `renderApplyHint()` pasa `tr("Start Tx")` como `alt`.
   - Se actualizan los comentarios que dicen "an `<img>` without alt text" en `portswindow.cpp` y `client/applyhinttext.h`: el `alt` existe, pero un lector de pantalla recibe U+FFFC de todos modos, y por eso se sigue nombrando la pista en palabras. El comportamiento de `applyHintAccessibleText()` no cambia.
4. **`client/portstatsmodel.cpp`:** los tres `<img>` del tooltip llevan `alt=''`, porque son decorativos y su texto va al lado.
5. **Puerto con cambios sin aplicar:**
   - **`client/dirtyport.h`** (nuevo, solo cabecera, con la cabecera GPL del repo): `inline QVariant dirtyPortData(bool dirty, int role, const QColor &dirtyColor)`.
     - Con `dirty` y `Qt::ForegroundRole` devuelve `QBrush(dirtyColor)`.
     - Con `dirty` y `Qt::ToolTipRole` devuelve `QCoreApplication::translate("PortModel", "Configuration changed: click Apply to send it to drone")`.
     - En cualquier otro caso devuelve `QVariant()`.
   - **`PortModel`** (`client/portmodel.h/.cpp`):
     - un miembro `QColor dirtyColor_`, por defecto `#c42b1c` (la variante clara de `statusColor()`);
     - `void setDirtyColor(const QColor &color)`: si cambia, lo guarda y emite `dataChanged(..., {Qt::ForegroundRole})` para los puertos de cada port group;
     - en `data()` de un puerto, `Qt::ForegroundRole` y `Qt::ToolTipRole` devuelven `dirtyPortData(port->isDirty(), role, dirtyColor_)`.
   - **`PortsWindow::updateThemedIcons()`**, que corre al construir la ventana y tras cada cambio de tema o paleta, llama a `plm->getPortModel()->setDirtyColor(statusColor(StatusColor::Error, tvPortList))`, con un comentario.
6. **Vista vacía:**
   - **`client/relativefont.h`** (nuevo, solo cabecera, con la cabecera GPL): `inline QString relativeFontStyle(qreal basePointSize, qreal factor, int weight = 0)`.
     - Devuelve `"font-size: <tamaño>pt;"`, más `" font-weight: <weight>;"` si `weight > 0`.
     - `<tamaño>` es `basePointSize * factor` redondeado a un decimal y escrito con `QString::number()`, así que 14.0 sale "14" y 18.67 sale "18.7".
   - **`client/portswindow.ui`:** se quitan las propiedades `styleSheet` de `emptyTitle` y `emptyHint`.
   - **`PortsWindow`:**
     - constantes `kEmptyTitleFontFactor = 14.0 / 9.0` y `kEmptyHintFontFactor = 10.0 / 9.0`, con un comentario: los tamaños de upstream a 9 pt, el tamaño por defecto de Windows;
     - un método privado `updateEmptyViewFonts()` que pone `emptyTitle->setStyleSheet(relativeFontStyle(QApplication::font().pointSizeF(), kEmptyTitleFontFactor, 600))` y `emptyHint->setStyleSheet(relativeFontStyle(QApplication::font().pointSizeF(), kEmptyHintFontFactor))`;
     - se llama en el constructor y en `changeEvent()` con `QEvent::ApplicationFontChange` o `QEvent::FontChange`.

## Alcance permitido
- `client/streamconfigdialog.ui`, `client/portswindow.ui`.
- `client/richtexticon.h`, `client/richtexticon.cpp`.
- `client/portswindow.h`, `client/portswindow.cpp`.
- `client/applyhinttext.h`: solo el comentario.
- `client/portstatsmodel.cpp`: solo los tres `<img>`.
- `client/portmodel.h`, `client/portmodel.cpp`.
- `client/dirtyport.h` y `client/relativefont.h`, nuevos.
- `tests/tst_accessiblenames.cpp`, `tests/tst_richtexticon.cpp`, `tests/tst_statuscolor.cpp` y `tests/CMakeLists.txt` (solo `SOURCES` e `INCLUDES` de los tests tocados, si hace falta).
- La sección "Informe del implementer" de este brief.

## Fuera de alcance
- La fuente fija `Courier` de `DumpView` y el `9pt` de la fila 0 de la tabla de puertos (`client/portstatsmodel.cpp:279-280`).
- G35, E42 y cualquier otro punto.
- drone, el `.proto`, `README.md`, `docs/next`.
- El About (`client/mainwindow.cpp:439`, `:449`, `client/about.ui`): no se toca nunca.

## Interfaces y compatibilidad
- **Nuevas:** `dirtyPortData()`, `relativeFontStyle()`, `PortModel::setDirtyColor()` y el parámetro opcional `alt` de `richTextIcon()`. Los llamadores actuales de `richTextIcon()` siguen compilando.
- Sin cambios en el cable ni en los archivos de sesión.

## Dependencias y licencia
Ninguna nueva. Los archivos nuevos llevan la cabecera GPL del repo (cópiala tal cual de `client/deletebox.h`).

## Tests (TDD: primero en rojo)
- **`tst_accessiblenames::streamConfigNames`:**
  - añade los 16 pares de las opciones "None" y "Other";
  - añade `{ui.tvPacketTree, "Packet fields"}`;
  - comprueba que `ui.tvPacketTree->accessibleDescription()` contiene "hex dump".
- **`tst_accessiblenames::hexFieldColors`** (nuevo):
  - con `QDialog dlg; Ui::StreamConfigDialog ui; ui.setupUi(&dlg);`, añade al diálogo un `QLineEdit` con `setInputMask("HH HH; ")` y otro sin máscara;
  - da al diálogo una paleta de tema oscuro (Text y WindowText `#ffffff`, Base `#202020`);
  - tras `ensurePolished()`, el campo con máscara tiene `palette().color(QPalette::Text) == QColor("#000000")` y `palette().color(QPalette::Base) == QColor("#ccccff")`, con un contraste de 4,5 o más (`relativeLuminance()` de `common/statuscolor.h`);
  - el campo sin máscara conserva el Text de la paleta.
  - Si Qt no expone el color de la hoja de estilo en la paleta, el implementer lo dice en el informe y compara en su lugar la hoja de estilo del diálogo. No inventa otra comprobación.
- **`tst_richtexticon`:**
  - `richTextIcon(":/icons/x.png", 16, 1.0, "Start Tx")` contiene `alt='Start Tx'`;
  - sin `alt`, contiene `alt=''`;
  - un `alt` con `'` o `<` sale escapado.
- **`tst_statuscolor`:**
  - `dirtyPortData(true, Qt::ForegroundRole, c)` es un `QBrush` de color `c`;
  - `dirtyPortData(true, Qt::ToolTipRole, c)` contiene "click Apply";
  - con `dirty` falso, las dos devuelven `QVariant()` no válido;
  - `Qt::DisplayRole` devuelve `QVariant()`.
- **`tst_statuscolor`:**
  - `relativeFontStyle(9, 14.0/9.0, 600) == "font-size: 14pt; font-weight: 600;"`;
  - `relativeFontStyle(9, 10.0/9.0) == "font-size: 10pt;"`;
  - `relativeFontStyle(12, 14.0/9.0, 600) == "font-size: 18.7pt; font-weight: 600;"`.

### Rojo esperado
No compila: `dirtyport.h` y `relativefont.h` no existen, y `richTextIcon()` no tiene el cuarto parámetro. El informe copia el error real.

## Criterios de aceptación
- [ ] El rojo real, en el informe.
- [ ] **Windows:** build sin avisos nuevos y `ctest --preset msvc-release` con 35/35. Opus repite el build y `ctest` en WSL (`linux-release`).
- [ ] **Linter:** `qt_review_lint.py` sobre los archivos tocados, sin hallazgos nuevos en las líneas tocadas.
- [ ] `git diff --check` limpio. Solo cambian los archivos del alcance; nada del About.
- [ ] El informe trae los comandos exactos y su salida real.

## Riesgos y rollback
- **Hoja de estilo con `font-size` por widget:** gana a la del tema, que es lo buscado. Si el tamaño del sistema cambia en marcha, `ApplicationFontChange` la recalcula.
- **El rojo del puerto:** con un tema, `statusColor()` lee la paleta pulida de `tvPortList`; se recalcula en cada cambio de tema.
- **Rollback:** `git revert` del commit de la tarea.

## Prueba en vivo (la hace Opus, solo UIA, sin tráfico)
- **Vista vacía:** la GUI sin port groups; se leen por UIA el título y la pista, con la altura de su rectángulo.
- **Puerto con cambios sin aplicar:** se cambia un stream por UIA (Toggle del campo de activado) y se lee el tooltip del puerto (HelpText de UIA) si Qt lo expone.
- **Opciones de Protocol Selection y `tvPacketTree`:** solo con los tests. El diálogo de stream es modal y, abierto por UIA, bloquea UIA (OST-021, OST-036).

## Aprobaciones
- Usuario: riesgo bajo, sin dependencias ni red. Prueba en vivo aprobada ("Sí, solo UIA (Recomendado)"); la hace Opus. Push al PR #1 aprobado ("Sí, al PR #1 (Recomendado)").
- Opus: revisión PASS en la primera ronda y prueba en vivo PASS de lo que se puede probar solo con UIA, el 2026-12-09.

## Informe del implementer

**Veredicto del implementer:** hecho, pendiente de la revisión de Opus (no se declara aceptado).

### Comportamiento implementado
- `client/streamconfigdialog.ui`: las 16 opciones None/Other llevan `accessibleName` "<grupo>: None|Other"; `tvPacketTree` lleva `accessibleName` "Packet fields" y `accessibleDescription`; la regla de los campos hex queda `{ background-color: #ccccff; color: #000000; }`.
- `client/richtexticon.h/.cpp`: parámetro `alt` (por defecto vacío); el `<img>` lleva siempre `alt='...'`.
- `client/portswindow.cpp`: `renderApplyHint()` pasa `tr("Start Tx")`; comentarios actualizados (también en `client/applyhinttext.h`).
- `client/portstatsmodel.cpp`: los tres `<img>` del tooltip llevan `alt=''`.
- `client/dirtyport.h` (nuevo): `dirtyPortData()`. `PortModel::setDirtyColor()` y `dirtyColor_` (`#c42b1c`); `data()` de un puerto devuelve `dirtyPortData()` para `Qt::ForegroundRole` y `Qt::ToolTipRole`. `PortsWindow::updateThemedIcons()` llama a `setDirtyColor(statusColor(StatusColor::Error, tvPortList))`.
- `client/relativefont.h` (nuevo): `relativeFontStyle()`. `client/portswindow.ui`: sin `styleSheet` en `emptyTitle` y `emptyHint`. `PortsWindow::updateEmptyViewFonts()` con `kEmptyTitleFontFactor = 14.0 / 9.0` y `kEmptyHintFontFactor = 10.0 / 9.0`, llamada en el constructor y en `changeEvent()` con `ApplicationFontChange`/`FontChange`.

### Archivos cambiados
`client/streamconfigdialog.ui`, `client/portswindow.ui`, `client/richtexticon.h/.cpp`, `client/portswindow.h/.cpp`, `client/applyhinttext.h` (comentario), `client/portstatsmodel.cpp` (3 `<img>`), `client/portmodel.h/.cpp`, `client/dirtyport.h` y `client/relativefont.h` (nuevos, con la cabecera GPL de `deletebox.h`), `tests/tst_accessiblenames.cpp`, `tests/tst_richtexticon.cpp`, `tests/tst_statuscolor.cpp`, `tests/CMakeLists.txt` (solo `INCLUDES` de `tst_statuscolor`: se añade `${PROJECT_SOURCE_DIR}/client`). Nada del About.

### Detalles de diseño y desviaciones
1. **Escape de `alt`:** `QString::toHtmlEscaped()` escapa `<`, `>`, `&` y `"`, pero NO el apóstrofo, y el atributo va entre comillas simples. Se hace `alt.toHtmlEscaped().replace('\'', "&#39;")`. El test espera `alt='it&#39;s &lt;b&gt;'`.
2. **`hexFieldColors` (fallback del brief):** Qt NO expone en la paleta el color de la hoja de estilo.
   - Valores observados con la paleta oscura puesta en el diálogo: `Window #efefef`, `Button #efefef`, `Base #ffffff` (ni el `#202020` de la paleta del diálogo ni el `#ccccff` de la regla); `Text` `#000000` también en el campo SIN máscara.
   - La paleta del diálogo no llega a los campos: la hoja de estilo del diálogo hace que Qt la resuelva desde el estilo. Poniendo la paleta oscura directamente en los campos, el `Text` de la paleta gana a la regla (`#ffffff` en el campo con máscara).
   - Por eso el test usa el fallback del brief: lee el bloque de la regla de la hoja de estilo del diálogo (tras el selector de la máscara más larga), comprueba `background-color: #ccccff` y `color: #000000` y que el contraste con `relativeLuminance()` es >= 4.5. No se hizo ninguna otra comprobación. Efecto práctico: un tema con paleta explícita en los campos ganaría al `color` de la regla; con la hoja de estilo del tema (caso real), la regla del diálogo es la más específica.
3. `updateThemedIcons()` corre en el constructor tras `setupUi()` y tras `plm = pgl`, así que `plm->getPortModel()` y `tvPortList` ya existen (aún sin `setModel`; no hace falta). `setDirtyColor()` solo emite `dataChanged` si el color cambia.
4. `setDirtyColor()` emite un `dataChanged` por port group, del primer al último puerto (índices creados como en `index()`), con `{Qt::ForegroundRole}`.

### Tests añadidos
- `tst_accessiblenames::streamConfigNames`: 16 pares + `tvPacketTree` + descripción con "hex dump"; `hexFieldColors` (nuevo, ver punto 2).
- `tst_richtexticon::altText` (nuevo): `alt='Start Tx'`, `alt=''`, escape de `'` y `<`.
- `tst_statuscolor::dirtyPortDataRoles` y `relativeFontStyleSizes` (nuevos).

### Comandos y resultados reales
- **Rojo** (`cmake --build --preset msvc-release --target tst_accessiblenames tst_richtexticon tst_statuscolor`, antes de implementar):
  - `tests\tst_statuscolor.cpp(7): fatal error C1083: No se puede abrir el archivo incluir: 'dirtyport.h': No such file or directory`
  - `tests\tst_richtexticon.cpp(162): error C2660: 'richTextIcon': la función no acepta 4 argumentos` (y `(166)`)
  - `ninja: build stopped: cannot make progress due to previous errors.`
  - (`tst_accessiblenames` compilaba; sus nombres solo habrían fallado en ejecución.)
- **Primer verde parcial:** `tst_richtexticon` 15 passed; `tst_statuscolor` 31 passed; `tst_accessiblenames` 14 passed, 1 failed (`hexFieldColors`: `Actual (base): #ffffffff / Expected: #ffccccff`), corregido con el fallback del punto 2.
- **Verde final:**
  - `tst_accessiblenames`: `Totals: 15 passed, 0 failed, 0 skipped, 0 blacklisted, 48ms`
  - `tst_richtexticon`: `Totals: 15 passed, 0 failed, 0 skipped, 0 blacklisted, 39ms`
  - `tst_statuscolor`: `Totals: 31 passed, 0 failed, 0 skipped, 0 blacklisted, 3ms`
- **Build completo** `cmake --build --preset msvc-release *> out\ost037-full.txt`: exit 0; `Select-String 'warning C|error C|error LNK'` sin resultados.
- **`ctest --preset msvc-release`:** `100% tests passed, 0 tests failed out of 35`.
- **Linter** `qt_review_lint.py` sobre los archivos tocados (incluidos los tests): 5 hallazgos, todos en líneas NO tocadas (ya existían): `client/portmodel.cpp:60 DEP-4` (dentro de un `#if 0`), `client/portstatsmodel.cpp:40 LCY-2`, `tests/tst_accessiblenames.cpp:81 DEP-5`, `:104 DEP-5`, `:170 DEP-13`. Ninguno nuevo.
- **`git diff --check`:** exit 0, sin salida.
- **`git status --short`:** 14 archivos `M` (los del alcance) + `?? client/dirtyport.h`, `?? client/relativefont.h`, `?? docs/ai/implementation-briefs/OST-037-ui-accessibility-leftovers.md`.

### No ejecutado
- Build y ctest en WSL (`linux-release`) y la prueba en vivo por UIA: los hace Opus. No se arrancó drone ni la GUI; sin tráfico de red.
- El rojo/verde del tooltip y del color rojo del puerto se probó solo a nivel de `dirtyPortData()`; `PortModel::setDirtyColor()` y `PortsWindow` no tienen test (ningún test construye `PortModel`/`PortsWindow`, como dice el brief).

### Riesgos
- El `font-size` por widget en `emptyTitle`/`emptyHint` gana al tema (buscado); `FontChange` en `PortsWindow` solo llega si cambia la fuente de la ventana, y `ApplicationFontChange` si cambia la de la aplicación.
- `statusColor()` lee la paleta pulida de `tvPortList`: si el tema aún no se aplicó al construir, se recalcula en el siguiente `StyleChange`/`PaletteChange`.

## Revisión de Opus (2026-12-09)
**Veredicto: PASS en la primera ronda.**

- **Diff:**
  - Solo cambian los archivos del alcance; nada del About.
  - Los 16 nombres y el árbol "Packet fields" son los del brief.
  - La regla de los campos hexadecimales añade solo `color: #000000;`.
  - `setDirtyColor()` crea los índices con el mismo id interno que `PortModel::index()`, `(pg << 16) | p`, y emite `dataChanged` solo con `Qt::ForegroundRole`.
  - El tooltip llega por `dirtyPortData()`.
  - `updateThemedIcons()` corre cuando `plm` y `tvPortList` ya existen.
  - `updateEmptyViewFonts()` pone una hoja de estilo por widget, que gana a la del tema, y no provoca un `FontChange` en `PortsWindow`.
- **Desviaciones del implementer, aceptadas:**
  - El escape del apóstrofo en `alt`: `toHtmlEscaped()` no lo escapa y el atributo va entre comillas simples.
  - `hexFieldColors` lee la regla de la hoja de estilo, como permitía el brief. La hoja de estilo no pasa el color a la paleta del campo: Qt lo aplica al pintar.
- **Build en Windows**, rehecho por Opus tras tocar los archivos desde WSL:
  - 24 unidades, `build=0`, sin avisos;
  - `ctest --preset msvc-release`: 35/35;
  - `tst_accessiblenames` 15, `tst_richtexticon` 15 y `tst_statuscolor` 31, todos pasados.
- **WSL** (`scratchpad/ost037/wsl-review.sh`):
  - `linux-release` con 27 unidades, `build=0` y 0 avisos;
  - `ctest` sin pantalla: 35/35;
  - los tres tests, con los mismos totales.
- **Linter:** solo líneas anteriores que no se tocaron (`portmodel.cpp:60`, `portstatsmodel.cpp:40` y tres de `tst_accessiblenames.cpp`). `git diff --check` limpio.
- **`qt-cpp-review`:** nada que corregir.
- **`qt-ui-design`:**
  - WCAG 1.3.1 y 4.1.2: los nombres de las opciones y del árbol.
  - WCAG 1.4.3: texto negro sobre `#ccccff` (13,6:1) en todos los temas, y el rojo de error AA del puerto (`#c42b1c` o `#ff99a4` según el fondo).
  - WCAG 1.4.1: el tooltip dice qué significa el rojo.
  - WCAG 1.4.4: la vista vacía sigue el tamaño de texto del sistema.
  - WCAG 2.5.3: los nombres contienen el texto visible.

## Prueba en vivo (2026-12-09): PASS de lo que se puede probar solo con UIA
**Condiciones:**
- Loopback de Npcap y build instalado en `out/live-test/ost037`.
- `PortList` de solo loopback: drone rechazó los otros 9 adaptadores.
- drone con `-d -a 127.0.0.1`.
- Solo UIA, sin teclas ni tráfico.

**Pasos:**
- **Vista vacía:** con la GUI sin drone local (`-c`) ni sesión, y la misma geometría de ventana, el build de OST-036 y el de OST-037 dan el mismo rectángulo para el título (331×23) y la pista (331×32). Al tamaño por defecto (9 pt) no cambia nada a la vista.
- **Sesión con streams y device groups:** la GUI conecta, no envía `modifyPort`, `deleteStream` ni `startTransmit`, y su log no tiene errores.

**No probado en vivo:**
- **El tooltip y el color del puerto con cambios sin aplicar:**
  - Para cambiar un stream, el puerto tiene que ser el actual, y solo con UIA no se puede.
  - `SelectionItemPattern` selecciona el port group, y `SetFocus` no cambia el elemento actual.
  - `Invoke` activaría el elemento, que abre el diálogo modal Port Configuration y bloquea UIA.
  - Lo cubren `dirtyPortDataRoles` y la revisión.
- **Las opciones de Protocol Selection, `tvPacketTree` y los campos hexadecimales:** el diálogo de stream es modal y, abierto por UIA, bloquea UIA. Lo cubren `streamConfigNames` y `hexFieldColors`.
- **El cambio de tamaño de texto del sistema en marcha:** es un ajuste del sistema que la prueba no toca. Lo cubre `relativeFontStyleSizes`.

**Cierre:** GUI cerrada por UIA, drone parado y el puerto 7878 libre.
