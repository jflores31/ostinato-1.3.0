# Brief de implementación — OST-028: aviso junto a la longitud, confirmación de Delete Stream y mejoras pequeñas

- **Plan:** Ostinato Next Plan Maestro, "Mejoras pendientes", puntos G33, G34 y G35 (auditoría `qt-ui-design` de OST-023), más dos de G36 y el resto de G31.
- **Riesgo (§34.7):** bajo, revisado como medio. Son diálogos de la GUI, sin red ni drone, pero cambia lo que guarda el diálogo de stream en la tasa y se añade un paso al borrar.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `902e9e3`.

## Objetivo
1. **G33:** al salir de un campo de longitud de trama con un valor no válido, el motivo aparece debajo del grupo de longitud y desaparece al corregirlo. OK, Prev y Next siguen activos.
2. **G34:** Delete Stream pide confirmación, con Cancel por defecto.
3. **G35:** una tasa escrita en Bits/Sec se guarda sin redondear, y el volcado hexadecimal de Packet View tiene nombre accesible.
4. **G36:** los campos Frame Rate y Bit Rate de la ventana principal tienen nombre accesible, y el enlace de la vista vacía deja de fijar `9pt`.
5. **G31 (resto):** el título y la pista de la vista vacía pasan a inglés.

## Comportamiento actual (evidencia del scout, verificada por Opus)
### G33, longitud de trama
- `client/framelencheck.h:28-92`: `checkFrameLengthInput(int lenMode, const QString &len, const QString &min, const QString &max, int minLen, int maxLen)` devuelve `FrameLengthCheck { FrameLengthField field; QString error; }`. `field` es `None`, `Length`, `Min` o `Max`, y `error` va vacío con `None`. En Fixed solo mira `len`; en Increment, Decrement y Random mira `min` y `max`, y si el mínimo es mayor que el máximo devuelve `Min`; en IMIX no valida nada. Los límites llegan por parámetro (`MIN_PKT_LEN` y `MAX_PKT_LEN` son 64 y 16384, `client/streamconfigdialog.h:34-35`).
- `client/streamconfigdialog.cpp:1235-1253` (`isCurrentStreamValid()`): si falla, muestra `QMessageBox::warning(this, tr("Invalid Frame Length"), lenCheck.error)`, pasa a `packetConfigTab` y enfoca el campo. Lo llaman OK (`:1327-1351`), Prev (`:1286-1304`) y Next (`:1306-1325`), siempre después de `StoreCurrentStream()`. Hasta pulsarlos no hay ningún aviso.
- Validadores `QIntValidator(64, 16384)` en `lePktLen`, `lePktLenMin` y `lePktLenMax` (`:324-326`): admiten valores intermedios como "6" o el campo vacío. No hay ninguna conexión `textChanged` ni `editingFinished` en esos campos; la de `textEdited` está dentro de `#if 0` (`:89-93`).
- `on_cmbPktLenMode_currentTextChanged` (`:413-449`) habilita los campos según el modo.
- `client/streamconfigdialog.ui:84-178`: `gbFrameLength` usa un `QGridLayout` de dos filas: `cmbPktLenMode`, `label_18` ("Min") y `lePktLenMin`; luego `lePktLen`, `label_19` ("Max") y `lePktLenMax`. No hay sitio para un mensaje.
- Los textos de estado con color usan `statusColor(StatusColor::Error, widget)` (`common/statuscolor.h:55-70`), con contraste AA en todos los temas, como en `common/userscriptconfig.cpp:78-85`.
- La documentación de Qt 6.12 ("editingFinished") solo garantiza la señal con un validador cuando se pulsa Return. Al perder el foco no queda claro con un valor intermedio, así que **no se usa `editingFinished`**, sino `QEvent::FocusOut`.

### G34, Delete Stream
- `client/streamswidget.cpp:295-313`: borra todas las filas seleccionadas sin preguntar. `Port::deleteStreamAt()` (`client/port.cpp:349-360`) llama a `setDirty(true)`, y la pista de Apply avisa. drone solo se entera con Apply (`client/portgroup.cpp:679-680`), pero en la GUI no hay forma de deshacerlo.
- `client/streamswidget.ui:71-79`: `actionDelete_Stream`, sin atajo de teclado.

### G35, tasas y volcado hexadecimal
- Tasas (`client/streamconfigdialog.cpp`):
  - `on_leBitsPerSec_textEdited` (`:1214-1233`) convierte los bits/s en paquetes/s o ráfagas/s y escribe el resultado en `lePacketsPerSec` o `leBurstsPerSec` **redondeado a 4 decimales**.
  - `StoreCurrentStream` (`:1138-1141`) guarda el texto de esos campos (`setPacketRate`, `setBurstRate`); el proto guarda la tasa como `double` (`common/protocol.proto:90-91`).
  - `LoadCurrentStream` (`:1078-1081`) la vuelve a mostrar con 4 decimales, y `on_lePacketsPerSec_textChanged` y `on_leBurstsPerSec_textChanged` (`:1174-1212`) recalculan los bits desde ese texto.
  - Resultado: 1 000 000 bits/s con tramas de 16384 bytes dan 7,62013… paquetes/s, que se guardan como 7,6201, y al reabrir salen 1 000 014 bits/s.
  - La sobrecarga por trama es `kEthFrameOverHead = 20` (`:49`).
- `client/dumpview.h:23`: `DumpView` deriva de `QAbstractItemView`, pinta con `QPainter` y no tiene nombre accesible. En `client/streamconfigdialog.ui:1275-1286` está debajo del árbol `tvPacketTree`, en un splitter.

### G36 y G31
- `client/portwidget.ui:98-125`: los `QLineEdit` `averagePacketsPerSec` y `averageBitsPerSec` no tienen `accessibleName`; sus etiquetas visibles son los radio buttons "Frame Rate" y "Bit Rate".
- `client/portswindow.ui:103`: `emptyHelp` tiene `font-size: 9pt;`.
- `client/portswindow.ui:84` y `:92`: `emptyTitle` dice "Conecta un puerto para comenzar" y `emptyHint` dice "Usa <b>File → New Port Group</b> para agregar un grupo de puertos, luego selecciona un puerto en la lista de la izquierda.".

## Comportamiento deseado
### G33
- **Clase nueva** `FrameLengthFeedback : public QObject`, en `client/framelenfeedback.h` y `.cpp` (cabecera GPL del repo):
  ```cpp
  FrameLengthFeedback(QComboBox *mode, QLineEdit *len, QLineEdit *min,
                      QLineEdit *max, QLabel *message, int minLen, int maxLen,
                      QObject *parent = nullptr);
  void clear();   // oculta el mensaje y borra las descripciones accesibles
  bool eventFilter(QObject *watched, QEvent *event) override;
  ```
- **Cuándo comprueba:**
  - Instala un filtro de eventos en los tres campos. En un `QEvent::FocusOut` de cualquiera de ellos que no sea por `Qt::PopupFocusReason` (el menú contextual del propio campo), comprueba la longitud con `checkFrameLengthInput(mode->currentIndex(), len->text(), min->text(), max->text(), minLen, maxLen)`.
  - Si el mensaje ya está a la vista, vuelve a comprobar con cada `textChanged` de los tres campos y con cada cambio de modo (`currentIndexChanged`). Así el mensaje desaparece en cuanto el valor es válido, sin esperar a salir del campo. Mientras no está a la vista, escribir no muestra nada.
- **Qué muestra:**
  - **Error:** muestra `message` con el texto de `error`, escapado con `toHtmlEscaped()` y dentro de `<font color="...">` con `statusColor(StatusColor::Error, message).name()`. Además pone ese texto como `accessibleDescription` del campo que nombra `field` (`Length`, `Min` o `Max`) y deja vacía la de los otros dos.
  - **Sin error:** oculta `message` y deja vacías las tres descripciones.
- **Al construirse,** oculta `message`.
- **`client/streamconfigdialog.ui`:** un `QLabel` nuevo, `lblPktLenError`, en la fila 2 de `gbFrameLength`, que ocupa las tres columnas, con `wordWrap` a true y sin texto.
- **`StreamConfigDialog`:**
  - crea un `FrameLengthFeedback` hijo del diálogo después de los validadores (`:324-326`);
  - llama a `clear()` al principio de `LoadCurrentStream()`, porque Prev o Next cargan otro stream;
  - `isCurrentStreamValid()` y los botones no cambian: OK, Prev y Next siguen activos (decisión del usuario).

### G34
- **Cabecera nueva** `client/deletestreamsbox.h`, inline, con la cabecera GPL, como `client/preflightbox.h`:
  ```cpp
  struct DeleteStreamsButtons { QPushButton *del; QPushButton *cancel; };
  DeleteStreamsButtons setupDeleteStreamsBox(QMessageBox &box, int count);
  ```
- **Contenido del aviso,** con los textos en `QCoreApplication::translate("StreamsWidget", ...)` y literales:
  - icono `QMessageBox::Warning`;
  - título "Delete Streams";
  - texto "Delete the selected stream?" si `count == 1`, y "Delete the %1 selected streams?" con `count` si no;
  - texto informativo "You cannot undo this.";
  - botones "Delete" con `AcceptRole` y "Cancel" con `RejectRole`. "Cancel" es el botón por defecto y el de Escape (decisión del usuario).
- **`StreamsWidget::on_actionDelete_Stream_triggered()`:** si hay selección, cuenta las filas, crea `QMessageBox box(this)`, llama a `setupDeleteStreamsBox`, ejecuta `box.exec()` y solo borra si `box.clickedButton() == b.del`. Después sigue el bucle que ya existe.

### G35
- **Cabecera nueva** `client/ratecalc.h`, inline, con la cabecera GPL:
  ```cpp
  constexpr double kEthFrameOverHead = 20;  // preámbulo, SFD e IPG por trama
  // Bits por segundo en la línea de rate tramas (burstSize 1) o ráfagas por segundo
  inline double lineBitRate(double rate, double frameLenAvg, double burstSize = 1);
  // La inversa; 0 si el divisor es 0
  inline double rateForLineBitRate(double bitsPerSec, double frameLenAvg,
                                   double burstSize = 1);
  // Una tasa que el diálogo muestra redondeada, con el valor exacto detrás
  struct ExactRate {
      QString shownText;
      double value = 0;
      // El valor exacto mientras el campo muestre el texto que puso el
      // diálogo; si el usuario lo cambió, lo que escribió (ya convertido)
      double toStore(const QString &fieldText, double parsedFieldText) const;
  };
  ```
- **`StreamConfigDialog`:**
  - Usa `kEthFrameOverHead` de `ratecalc.h` (se quita el de `:49`) y miembros `ExactRate packetRateShown_` y `ExactRate burstRateShown_`.
  - `LoadCurrentStream()`: forma el texto con 4 decimales, como hoy. **Antes** de `setText` guarda `{texto, mpStream->packetRate()}` en `packetRateShown_`, y lo mismo con la tasa de ráfagas.
  - `on_leBitsPerSec_textEdited()`: calcula la tasa exacta con `rateForLineBitRate(...)` y forma el texto con 4 decimales. Antes de `setText`, guarda `{texto, tasa exacta}` en el `ExactRate` que toque.
  - `on_lePacketsPerSec_textChanged()` y `on_leBurstsPerSec_textChanged()` calculan los bits y la separación entre paquetes con `xxxRateShown_.toStore(text, XLocale().toDouble(text))`.
  - `StoreCurrentStream()` guarda `packetRateShown_.toStore(lePacketsPerSec->text(), ...)`, y lo mismo con las ráfagas.
  - Resultado: lo que el usuario no cambia conserva su valor exacto, y una tasa escrita en Bits/Sec se guarda sin el redondeo de la pantalla.
- **`client/streamconfigdialog.ui`:** en `vwPacketDump`:
  - `accessibleName` "Packet hex dump";
  - `accessibleDescription` "Bytes of the packet in hexadecimal and ASCII. The tree above lists the same fields.".

### G36 y G31
- `client/portwidget.ui`: `accessibleName` "Frame Rate" en `averagePacketsPerSec` y "Bit Rate" en `averageBitsPerSec`, iguales a sus etiquetas visibles.
- `client/portswindow.ui`:
  - se quita el `styleSheet` de `emptyHelp` (`9pt`);
  - `emptyTitle` pasa a "Connect a port to get started";
  - `emptyHint` pasa a "Use <b>File → New Port Group</b> to add a port group, then select a port in the list on the left.".

## Alcance permitido
- Nuevos: `client/framelenfeedback.h` y `.cpp`, `client/deletestreamsbox.h`, `client/ratecalc.h` y `tests/tst_streamdialog.cpp`.
- Modificados:
  - `client/streamconfigdialog.cpp`, `.h` y `.ui`;
  - `client/streamswidget.cpp`;
  - `client/portwidget.ui` y `client/portswindow.ui`;
  - `client/CMakeLists.txt` (la fuente nueva);
  - `tests/tst_accessiblenames.cpp` y `tests/CMakeLists.txt`;
  - este brief, solo el informe.

## Fuera de alcance
Lo que sigue se anota en el plan como pendiente:
- recordar entre aperturas qué radio de tasa se eligió (Bits/Sec): el proto no guarda una tasa en bits;
- que un lector de pantalla lea los bytes del volcado hexadecimal (`QAccessibleInterface` con texto);
- confirmar Delete Port Group y Delete Device Group, y un atajo Supr para borrar streams;
- validar las tasas: "0" o un texto no numérico dan "inf" en la separación entre paquetes (`:1188`, `:1208`), y `StoreCurrentStream` descarta `isOk` (drone ya comprueba `> 0`, `server/abstractport.cpp:289-309`);
- la habilitación por texto del combo de modo (`:413-449`) frente a la validación por índice;
- los `14pt` y `10pt` fijos de `emptyTitle` y `emptyHint`.

No se cambia:
- `lastTopLevelTabIndex`, que es intencionado en upstream;
- `isCurrentStreamValid()` ni el aviso de preflight;
- el About: `client/mainwindow.cpp:439` y `:449` ni `client/about.ui`.

## Interfaces y compatibilidad
- **C++ y Qt:** solo clases y cabeceras nuevas del cliente. No cambia ninguna firma existente salvo los miembros privados nuevos de `StreamConfigDialog`.
- **Protobuf, sesiones y PCAP:** sin cambios. La tasa sigue siendo `packets_per_sec` y `bursts_per_sec` en `double`; solo cambia que no se redondea.
- **Windows y Linux:** igual en los dos; los tests corren en offscreen.
- **Compatibilidad hacia atrás:** un stream guardado antes se abre igual. Si se reabre y se pulsa OK sin cambiar la tasa, conserva el valor exacto, en lugar de pasar por el redondeo de la pantalla como hoy.

## Dependencias y licencia
Ninguna nueva.

## Tests
- **Nuevo `tests/tst_streamdialog.cpp`,** con `main` propio en offscreen, como `tst_accessiblenames`. Los widgets salen de `Ui::StreamConfigDialog` sobre un `QDialog`. Para no repetir la lista de fuentes de `tst_accessiblenames`, se puede poner en una variable de CMake.
  - **G33,** con el foco que se pierde simulado con `QFocusEvent ev(QEvent::FocusOut, Qt::TabFocusReason)` y `QCoreApplication::sendEvent`. Cada caso parte de un `FrameLengthFeedback(ui.cmbPktLenMode, ui.lePktLen, ui.lePktLenMin, ui.lePktLenMax, ui.lblPktLenError, 64, 16384)`.
    - `messageOnFocusOut`:
      - en Fixed (índice 0) con `lePktLen` "6", el mensaje está oculto (`isHidden()`);
      - tras el `FocusOut` de `lePktLen` se ve, su texto plano (`QTextDocumentFragment::fromHtml(...).toPlainText()`) es "Frame length must be a whole number from 64 to 16384 bytes.", y `lePktLen->accessibleDescription()` es ese texto;
      - el texto lleva `statusColor(StatusColor::Error, ui.lblPktLenError).name()`.
    - `noMessageWhileTyping`: "6" sin `FocusOut` no muestra nada.
    - `messageClearsWhenFixed`: tras el error, `setText("128")` lo oculta y vacía la descripción.
    - `minAboveMax`:
      - en Random (índice 3), con mínimo "256" y máximo "64", el `FocusOut` de `lePktLenMax` muestra el aviso del mínimo mayor que el máximo;
      - la descripción va en `lePktLenMin`, y la de `lePktLenMax` queda vacía.
    - `modeChangeRechecks`: con el error del mínimo a la vista, pasar a Fixed con `lePktLen` "64" lo oculta.
    - `popupFocusIgnored`: un `FocusOut` con `Qt::PopupFocusReason` no muestra nada.
    - `clearHides`: `clear()` oculta el mensaje y vacía las tres descripciones.
  - **G34:** `deleteStreamsBox`, con filas 1 y 3:
    - el título y los textos de arriba ("Delete the selected stream?" y "Delete the 3 selected streams?") y el texto informativo;
    - icono Warning y dos botones con sus roles;
    - `defaultButton()` y `escapeButton()` son `cancel`.
  - **G35:**
    - `lineBitRateRoundTrip`, con filas de 84 bytes y burst 1, de 16384 y burst 1, y de 1518 y burst 10: `rateForLineBitRate(lineBitRate(r, len, b), len, b)` da `r` con `qFuzzyCompare`;
    - `oneMegabitAt16384`: `qRound64(lineBitRate(rateForLineBitRate(1e6, 16384), 16384)) == 1000000`, y `lineBitRate(7.6201, 16384)` redondeado **no** da 1000000 (documenta el fallo de antes);
    - `zeroDivisor`: `rateForLineBitRate(1e6, 0, 0) == 0`;
    - `exactRate`: con `{"7.6201", 7.62013}`, `toStore("7.6201", 7.6201)` da 7.62013, y `toStore("7.62", 7.62)` da 7.62.
- **`tests/tst_accessiblenames.cpp`:**
  - `portWidgetNames`: con `Ui::PortWidget`, "Frame Rate" y "Bit Rate";
  - `packetDumpName`: `vwPacketDump` se llama "Packet hex dump" y su descripción contiene "hexadecimal";
  - `emptyViewIsEnglish`: con `Ui::PortsWindow`, los textos de `emptyTitle`, `emptyHint` y `emptyHelp` son ASCII salvo la flecha "→", y `emptyHelp` no tiene `font-size`. Si `Ui::PortsWindow` arrastra demasiadas fuentes, este test no se hace, se dice en el informe y se comprueba en la prueba en vivo.
- **Rojo primero:** los tests nuevos tienen que fallar antes del código. Un rojo que solo es de compilación se dice como tal.
- **Windows:** `cmake --build --preset msvc-release` sin avisos nuevos y `ctest --preset msvc-release` con todos en verde (32 o más).
- **Linux (WSL):** `cmake --build --preset linux-release` y `ctest --preset linux-release`. `grep -n warning` sobre la salida del build, sin avisos nuevos en archivos tocados.

## Criterios de aceptación
- [ ] Un valor no válido muestra su motivo junto al grupo al salir del campo, y desaparece al corregirlo. OK, Prev y Next siguen como hoy.
- [ ] Delete Stream pregunta antes de borrar; Return y Escape cancelan.
- [ ] Una tasa escrita en Bits/Sec vuelve igual al reabrir el stream: 1 000 000 con 16384 bytes.
- [ ] Los nombres accesibles nuevos están, y la vista vacía está en inglés y sin `9pt`.
- [ ] No se modificó ningún archivo fuera del alcance.
- [ ] Comandos de test exactos y resultados reales en el informe.

## Riesgos y rollback
- El `FocusOut` también llega al pulsar Cancel o al cambiar de ventana: el mensaje puede aparecer un instante antes de cerrarse el diálogo, y no hace daño.
- Si `ExactRate` se desincroniza del texto, se guarda lo que muestra el campo, que es lo de hoy.
- Rollback: `git revert` del commit de la tarea.

## Aprobaciones
- **Decisiones del usuario (2026-12-06):**
  - "Continua con la tarea y si no está esta contemplado en el plan agrega como pendiente en el plan";
  - G33: "Mensaje junto, OK activo (Recomendado)";
  - G34: "Confirmar, Cancel por defecto (Recomendado)";
  - alcance: "Nombres de tasa del puerto (Recomendado)", "Quitar 9pt de emptyHelp (Recomendado)", "Nombre del volcado hex (Recomendado)" y "Precisión de Bits/Sec";
  - prueba en vivo: "Sí, con teclas (Recomendado)". Solo flechas, Return, Escape, Tab y Backspace, a `ostinato.exe`.
- **G31:** el título y la pista de la vista vacía en inglés los añade Opus. Siguen la decisión "Inglés (Recomendado)" de OST-027 y están en el mismo archivo.
- **Revisión de Opus:** PASS en la primera ronda, y prueba en vivo PASS (V1 a V10).

## Informe del implementer

**Archivos cambiados**
- Nuevos: `client/framelenfeedback.h` y `.cpp`, `client/deletestreamsbox.h`, `client/ratecalc.h`, `tests/tst_streamdialog.cpp`.
- Modificados: `client/streamconfigdialog.cpp`, `.h` y `.ui`; `client/streamswidget.cpp`; `client/portwidget.ui`; `client/portswindow.ui`; `client/CMakeLists.txt` (`framelenfeedback.cpp`; las cabeceras entran por el glob); `tests/tst_accessiblenames.cpp`; `tests/CMakeLists.txt`.

**Decisiones**
- `tests/CMakeLists.txt`: la lista de fuentes de `tst_accessiblenames` pasa a la variable `OST_STREAMDIALOG_UI_SOURCES`, que usan también `tst_accessiblenames` y `tst_streamdialog`. `tst_accessiblenames` añade `portwidget.ui` (no tiene widgets personalizados, no arrastra nada más).
- `FrameLengthFeedback`: como en el brief (filtro `FocusOut` salvo `PopupFocusReason`, `textChanged` y `currentIndexChanged` solo re-comprueban con el mensaje a la vista). El `StreamConfigDialog` lo crea en `setupUiExtra()` tras los validadores y llama a `clear()` al inicio de `LoadCurrentStream()`.
- Tasas: `ExactRate` se rellena antes de `setText` en `LoadCurrentStream` y en `on_leBitsPerSec_textEdited`, porque `setText` ejecuta síncronamente los `textChanged` automáticos. Con `lineBitRate`/`rateForLineBitRate`, un divisor 0 (p. ej. `burstSize` 0 en ráfagas) da tasa 0 en lugar de inf/NaN en Bits/Sec; no cambia nada con valores normales.
- `emptyViewIsEnglish`: NO se hizo. `Ui::PortsWindow` instancia `XTreeView`, `DevicesWidget`, `StreamsWidget` y `PortWidget` y arrastraría media GUI. Queda para la prueba en vivo (título, pista en inglés, enlace sin `9pt`).
- `StreamsWidget::on_actionDelete_Stream_triggered`: tras `exec()`, `return` si el botón pulsado no es `del`.

**Tests**
- Rojo: solo de compilación/configuración. Con los tests y la entrada de CMake escritos pero sin las cabeceras: `cmake --build --preset msvc-release` -> `exit=1`, "CMake Generate step failed" (no existían `client/framelenfeedback.*`, `deletestreamsbox.h` ni `ratecalc.h`). No se vio un rojo de comportamiento.
- Verde Windows: `cmake --build --preset msvc-release` -> `exit=0`, sin `warning C`/`error`. `ctest --preset msvc-release` -> `100% tests passed, 0 tests failed out of 32`. `tst_streamdialog`: 16 passed (7 de `FrameLengthFeedback`, `deleteStreamsBox`, 3 casos de `lineBitRateRoundTrip`, `oneMegabitAt16384`, `zeroDivisor`, `exactRate`); `tst_accessiblenames`: 13 passed (incluye `portWidgetNames` y `packetDumpName`). Salida con `-o out\ost028-sd.txt,txt` y `out\ost028-an.txt,txt`.
- Verde Linux: `cmake --build --preset linux-release` -> `build=0`; `ctest --preset linux-release` -> `100% tests passed, 0 tests failed out of 32`.

**Avisos del build**
- Windows: ninguno. Linux: solo `client/dumpview.cpp:182` y `:191` (`-Wformat`, D39, ya existían). Ningún aviso en archivos tocados.

**Lo que no se ejecutó**
- Prueba en vivo con `ostinato.exe` (aviso al salir del campo, confirmación de Delete Stream con Return/Escape, 1 000 000 Bits/Sec a 16384 bytes al reabrir, vista vacía en inglés sin `9pt`).
- Test `emptyViewIsEnglish` (ver arriba).

**Riesgos y limitaciones**
- `FocusOut` sintético en los tests; el comportamiento real del foco queda para la prueba en vivo.
- Si el usuario cambia la tasa y luego la devuelve exactamente al texto mostrado, se guarda el valor exacto anterior (coincide con lo que se ve).
- `lblPktLenError` oculto no reserva altura en `gbFrameLength`; al aparecer, el grupo puede crecer una fila.

**Hallazgos que no encajan**
- Ninguno nuevo respecto al brief. `client/streamconfigdialog.cpp` (`on_lePacketsPerSec_textChanged`, `on_leBurstsPerSec_textChanged`) sigue mostrando "inf" en la separación con tasa 0 (fuera de alcance, ya anotado).

## Revisión de Opus

**Ronda 1: PASS**, a falta de la prueba en vivo.
- **Diff:**
  - el diff real se limita al alcance del brief, más este brief, y `git diff --check` está limpio;
  - no se tocó nada del About;
  - los `.ui` solo añaden `lblPktLenError`, los nombres y la descripción, cambian los dos textos de la vista vacía y quitan el `9pt`;
  - `tests/CMakeLists.txt` pasa la lista de fuentes a `OST_STREAMDIALOG_UI_SOURCES` sin cambiarla.
- **Rojo:** solo de compilación y configuración, como dice el informe. El brief lo admitía siempre que se dijera.
  - Los tests piden comportamiento que antes no existía: el mensaje al salir del campo, la confirmación y la tasa exacta.
  - `oneMegabitAt16384` documenta el valor de antes: con 7,6201 la ida y vuelta no da 1 000 000.
  - Lo que vive dentro del propio diálogo (`LoadCurrentStream()`, `StoreCurrentStream()` con `ExactRate`) no tiene test, porque ningún test construye `StreamConfigDialog` (punto E42 del plan). Se comprueba en vivo.

### Salidas reales de Opus
- **Windows,** con los 12 archivos de la tarea tocados con `LastWriteTime`:
  - `cmake --build --preset msvc-release` da `build exit=0`, con 22 objetos recompilados y sin `warning` ni `error`;
  - `ctest --preset msvc-release`: `100% tests passed, 0 tests failed out of 32`.
- **WSL,** con `touch` de los mismos archivos:
  - `build=0`, con 22 objetos y sin ningún aviso (`dumpview.cpp` no se recompiló, así que los de D39 no salen);
  - `ctest --preset linux-release`: `100% tests passed, 0 tests failed out of 32`.

### `qt-cpp-review`
- El linter, sobre `client/framelenfeedback.*`, `client/deletestreamsbox.h`, `client/ratecalc.h` y `tests/tst_streamdialog.cpp`, no da ningún hallazgo. En `client/streamswidget.cpp` solo marca los `foreach` de upstream (`:260`, `:288`), fuera de las líneas tocadas.
- **Revisión manual:**
  - `ExactRate` se rellena antes de cada `setText`, porque `setText` ejecuta en el acto los `textChanged` que lo leen.
  - Prev y Next llaman a `clear()` y cargan la tasa del stream nuevo.
  - Con un divisor 0 la tasa es 0, y ya no `inf`.
  - `FrameLengthFeedback` es hijo del diálogo y se destruye después de los campos, cuyo filtro sigue instalado. No es un riesgo real: el diálogo se oculta antes de destruirse (`exec()`, o `close_helper` en `~QWidget`), así que ningún campo tiene ya el foco cuando se borra.
- **Nits, sin corregir:**
  - `const int count = ...selectedRows().size()` convierte `qsizetype` a `int` sin cast explícito (`client/streamswidget.cpp:304`);
  - `packetDumpName` lee la propiedad `accessibleName` y no la interfaz de `QAccessible`, como hacen los demás tests. Lo comprueba la prueba en vivo por UIA.

### `qt-ui-design`
- **WCAG 3.3.1 y 3.3.3:** el error se identifica con texto y dice cómo corregirlo, junto al campo; el color es `statusColor()` (AA en todos los temas) y no es la única pista.
- **WCAG 1.3.1:** el motivo queda además como descripción accesible del campo culpable.
- **Prevención de errores:** Delete Stream confirma con verbo, y la opción segura (Cancel) es la de por defecto. OK sigue activo, así que el aviso con foco de OST-025 funciona desde cualquier pestaña.
- **WCAG 2.5.3:** los nombres nuevos son iguales a las etiquetas visibles. **WCAG 1.4.4:** se quita el `9pt`.
- **Limitación:** el mensaje que aparece no se anuncia como mensaje de estado (WCAG 4.1.3). Cuando aparece, el foco ya está en otro campo; el lector lo lee al volver al campo culpable, y OK lo anuncia con su aviso.
- **A comprobar en vivo:**
  - que el grupo de longitud crece una fila al aparecer el mensaje sin descolocar la pestaña;
  - el contraste del mensaje con el tema que haya.

## Prueba en vivo

El usuario la aprobó con "Sí, con teclas (Recomendado)".
- **Montaje:**
  - código de este diff instalado en `out/live-test/ost028`, fuera de git, en modo portable;
  - drone arrancado por la GUI solo en `127.0.0.1:7878`, con un solo puerto, el loopback (`PortList`);
  - Opus manejó la GUI por UIA (con una acción `props` de solo lectura para valor, nombre y rectángulo), más flechas, Return, Escape, Tab y Backspace por `PostMessage` a ventanas de `ostinato.exe`, nunca texto. Sin Apply: nada llegó a drone.

| Paso | Resultado |
|---|---|
| V1 vista vacía | "Connect a port to get started", "Use File → New Port Group to add a port group, then select a port in the list on the left." y "Quick start guide", este con el tamaño del sistema |
| V2 puerto seleccionado | `averagePacketsPerSec` se llama "Frame Rate" y `averageBitsPerSec` "Bit Rate" |
| V3 New Stream, Fixed "64" con Backspace a "6" | Con el foco aún en el campo no hay mensaje. Tras Tab: "Frame length must be a whole number from 64 to 16384 bytes." debajo del grupo, que pasa de 93 a 129 px de alto. OK sigue activo |
| V4 longitud 128 por UIA | El mensaje desaparece sin salir del campo, y el grupo vuelve a 93 px |
| V5 Random, mínimo 256 y máximo 64 | Los valores puestos por UIA no muestran nada; al pasar el foco de Min a Max sale "Minimum frame length (256 bytes) must not be greater than maximum frame length (64 bytes).". Al volver a Fixed (128) desaparece |
| V6 Packet View | `vwPacketDump` se llama "Packet hex dump" |
| V7 Bits/Sec con 16384 bytes | 7.62013 paquetes/s dan "1,000,005" bits/s. Con Bits/Sec como entrada, un Backspace deja "1,000,00" (100 000), y los paquetes/s se muestran "0.7620". El preflight avisa de tramas jumbo, y se continúa con "Continue Anyway" |
| V8 Edit Stream del stream guardado | Bits/Sec vale **"100,000"**; con el código anterior habría vuelto como 99,999 (0,7620 × 131 232). Se abre en la última pestaña usada (Stream Control), y el radio vuelve a Packets/Sec (pendiente anotado) |
| V9 Delete Stream | Aviso "Delete Streams": "Delete the selected stream?", "You cannot undo this.", "Delete" y "Cancel". Return y Escape conservan el stream; "Delete" por UIA lo borra |
| V10 cierre | `CloseMainWindow()`: sin `ostinato` ni `drone`, y el puerto 7878 libre. Log de 414 líneas, sin `startTransmit`, `startCapture`, avisos, "Unknown color" ni `kRpcError`, y el token como `<redacted>` |

- **No verificado en vivo:**
  - la descripción accesible del campo culpable. Qt la publica como `FullDescription` de UIA 3, que el cliente UIA de .NET no expone, así que la cubre el test unitario;
  - el contraste del mensaje lo da `statusColor()`, con el tema por defecto.
- **Observaciones:**
  - por UIA, `SelectionItem.Select` sobre un elemento de la lista del combo lo resalta sin cambiar el modo, y `SetFocus` no pasa el foco al combo. Se cambió el modo con la lista abierta, Down o Up y Return;
  - el árbol `tvPacketTree` de Packet View no tiene nombre accesible (anotado en el plan).
