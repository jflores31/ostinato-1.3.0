# Brief de implementación — OST-029: tasas válidas en el diálogo de stream y modo de longitud por índice

- **Plan:** Ostinato Next Plan Maestro, "Mejoras pendientes", puntos D40 (tasas sin validar) y D41 (el modo de longitud se habilita por el texto del combo), hallados por el scout de OST-028.
- **Riesgo (§34.7):** bajo, revisado como medio. Es el diálogo de stream de la GUI, sin red ni drone, pero cambia qué tasas acepta OK y cómo se leen los números.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `08b14c9`.

## Objetivo
1. **D40:** una tasa vacía, con letras, de 0 o menos, o con el separador de miles mal puesto ("1,5" con coma de miles) ya no se guarda en silencio:
   - el motivo sale debajo del grupo de tasas al salir del campo;
   - OK, Prev y Next avisan y llevan al campo, en la pestaña Stream Control;
   - la separación entre paquetes y ráfagas queda vacía en vez de "inf".
2. **D41:** los campos de longitud se habilitan según el índice del combo de modo (`StreamBase::FrameLengthMode`), no según su texto.

## Decisiones del usuario (2026-12-06)
- Aviso: "Mensaje junto, como la longitud (Recomendado)", el mismo patrón que OST-028.
- Tasa 0: "Rechazar 0 (Recomendado)". La tasa tiene que ser mayor que 0. Una sesión guardada con tasa 0 se abre igual, pero OK pide corregirla.
- Alcance: "\"1,5\" como error (Recomendado)". **No** eligió los números de paquetes y ráfagas: se anotan como pendiente en el plan y quedan fuera.
- Prueba en vivo: "Sí, con teclas (Recomendado)". La hace Opus, no el implementer.

## Comportamiento actual (evidencia del scout, verificada por Opus)
### D40, tasas
- `client/streamconfigdialog.ui:1012-1088`: `groupBox_14` ("Rate", un `QVBoxLayout`) contiene en orden:
  - `rbPacketsPerSec` y `lePacketsPerSec` ("Packets/Sec");
  - `rbBurstsPerSec` y `leBurstsPerSec` ("Bursts/Sec"), desactivados por defecto;
  - `rbBitsPerSec` y `leBitsPerSec` ("Bits/Sec"), desactivados por defecto.

  Cada radio habilita su campo (conexiones del `.ui`, `:1529-1576`). La pestaña "Stream Control" es el `QWidget` `streamControlTab` (`:909`). Corregido en la revisión: el scout la confundió con `tab` (`:899`), que es "Variable Fields".
- `client/streamconfigdialog.cpp:323-330`: ninguno de los tres campos tiene validador.
- `on_lePacketsPerSec_textChanged` (`:1186-1203`) y `on_leBurstsPerSec_textChanged` (`:1205-1225`):
  - leen con `xxxRateShown_.toStore(text, XLocale().toDouble(text, &isOk))` y no miran `isOk`;
  - escriben los bits con `"%L1"` y `'f', 0` si el radio de paquetes o ráfagas está marcado;
  - escriben la separación con `QString("%L1").arg(1/double(rate), 0, 'f', 9)` (`:1201`, `:1221`). Con tasa 0 sale "inf".
- `on_leBitsPerSec_textEdited` (`:1227-1254`): convierte con `rateForLineBitRate(XLocale().toDouble(text, &isOk), ...)`, que da 0 con un texto no válido, y escribe `"0.0000"` en el campo de paquetes o ráfagas.
- `StoreCurrentStream` (`:1148-1153`): guarda `toStore(...)` de los dos campos sin mirar `isOk`. Con texto vacío o no numérico se guarda 0.
- `isCurrentStreamValid()` (`:1256-1305`) solo comprueba la longitud (`checkFrameLengthInput`, aviso "Invalid Frame Length", `packetConfigTab`, foco y `selectAll`).
- `client/xqlocale.h:30-34`: `XLocale::toDouble` **quita todos los separadores de miles** antes de `QLocale::toDouble`. La configuración regional de este PC usa punto decimal y coma de miles, así que "1,5" se lee como 15 sin error. `QLocale::toDouble` por sí sola solo acepta separadores de miles bien colocados (documentación de Qt 6.11, `QLocale::NumberOption`: "The default is to accept numbers containing correctly placed group separators").
- drone no cae con una tasa 0: `server/abstractport.cpp:289`, `:307`, `:548` y `:560` comprueban `> 0` (upstream), y con 0 no hay pausa entre paquetes. `common/streambase.cpp:401-416` no valida, y `preflightCheck()` no mira las tasas (`:811-830` está en `#if 0`).
- `client/ratecalc.h:45-56`: `ExactRate { QString shownText; double value; double toStore(const QString &fieldText, double parsedFieldText) const; }`. Es el valor exacto mientras el campo muestra el texto que puso el diálogo (OST-028).

### D41, modo de longitud
- `client/streamconfigdialog.cpp:415-451`: `on_cmbPktLenMode_currentTextChanged(const QString &mode)` compara con "Fixed", "Increment", "Decrement", "Random" e "IMIX":
  - Fixed: `lePktLen` activo y `lePktLenMin`/`lePktLenMax` no;
  - Increment, Decrement y Random: al revés;
  - IMIX: ninguno activo;
  - otro texto: solo un `qWarning`.
- Lo declara `client/streamconfigdialog.h:123`. Los ítems del combo (`.ui:94-118`) están en el orden del enum `StreamBase::FrameLengthMode` (`common/streambase.h:51-57`: `e_fl_fixed` = 0 … `e_fl_imix` = 4). `StoreCurrentStream` (`:1111`) y `checkFrameLengthInput` (`client/framelencheck.h:58-69`) ya usan el índice.
- Upstream conectaba `currentIndexChanged(QString)`; pasó a `currentTextChanged` en el port a Qt 6 (`43a87c3`).

## Comportamiento deseado
### D40: comprobación pura, en `client/ratecalc.h`
```cpp
struct RateCheck {
    bool ok = false;
    double value = 0;   // the rate when ok
    QString error;      // empty when ok
};

// The reason shown for a rate that is not valid, with examples in 'locale'
QString rateInputError(const QLocale &locale);

// A rate typed in a field: a number in 'locale' (QLocale::toDouble, which only
// accepts correctly placed group separators; never XLocale), finite and > 0
RateCheck checkRateInput(const QString &text, const QLocale &locale = QLocale());
```
- **`rateInputError`:** con `QCoreApplication::translate("StreamConfigDialog", ...)`, el texto literal es "Rate must be a number greater than 0, such as %1 or %2.". `%1` es `locale.toString(2.5, 'f', 1)` y `%2` es `locale.toString(1500.0, 'f', 0)`: en este PC salen "2.5" y "1,500", y en alemán "2,5" y "1.500".
- **`checkRateInput`:** `ok` solo si `locale.toDouble(text, &ok)` da `ok`, el valor es finito (`std::isfinite`) y es mayor que 0. Si no, `ok = false`, `value = 0` y `error = rateInputError(locale)`.
- **`ExactRate` gana un método:**
  ```cpp
  // The check of what the field shows: the exact value if the field still
  // shows the dialog's text (ok if > 0 and finite), else checkRateInput()
  RateCheck check(const QString &fieldText, const QLocale &locale = QLocale()) const;
  ```
  `toStore` se queda como está, porque lo usa `tst_streamdialog`.

### D40: aviso junto a los campos, clase nueva `RateFeedback`
En `client/ratefeedback.h` y `.cpp`, con la cabecera GPL del repo y `Q_OBJECT`, como `FrameLengthFeedback`:
```cpp
RateFeedback(QLabel *message, QObject *parent = nullptr);
// Watches 'field'; 'shown' holds the text the dialog put there and the exact
// value behind it, and must outlive this object
void addField(QLineEdit *field, const ExactRate *shown);
void clear();   // hides the message and empties the accessible descriptions
bool eventFilter(QObject *watched, QEvent *event) override;
```
- **Cuándo comprueba:**
  - En un `QEvent::FocusOut` de un campo vigilado que esté habilitado, salvo por `Qt::PopupFocusReason`, comprueba ese campo con `shown->check(field->text())`.
  - Si hay error, el mensaje pasa a ser de ese campo. Si no lo hay y el mensaje era de ese campo, llama a `clear()`.
  - Mientras el mensaje está a la vista, cada `textChanged` del campo dueño del mensaje lo vuelve a comprobar, y lo quita en cuanto es válido.
  - Si el campo dueño del mensaje se desactiva (`QEvent::EnabledChange` con el campo ya desactivado, por ejemplo al cambiar de radio), llama a `clear()`.
- **Qué muestra:**
  - **Error:** como `FrameLengthFeedback`: `message` con el error escapado (`toHtmlEscaped()`) dentro de `<font color="...">` con `statusColor(StatusColor::Error, message).name()`. El error va también como `accessibleDescription` del campo dueño, y las de los otros campos quedan vacías.
  - **Al construirse y en `clear()`:** `message` oculto y todas las descripciones vacías.
- **`client/streamconfigdialog.ui`:**
  - `QLabel` nuevo, `lblRateError`, como último elemento de `groupBox_14`, con `wordWrap` a true y sin texto;
  - la pestaña no cambia de nombre: ya se llama `streamControlTab`. Corregido en la revisión; el brief pedía renombrar `tab`, que es otra pestaña.

### D40: el diálogo (`client/streamconfigdialog.cpp` y `.h`)
- **Miembros nuevos:** `ExactRate bitRateShown_` (el texto de bits que puso el diálogo y los bits exactos detrás) y `RateFeedback *rateFeedback_`.
- **`setupUiExtra()`:** después del `FrameLengthFeedback`, crea `rateFeedback_ = new RateFeedback(lblRateError, this)` y añade `lePacketsPerSec` con `&packetRateShown_`, `leBurstsPerSec` con `&burstRateShown_` y `leBitsPerSec` con `&bitRateShown_`.
- **`LoadCurrentStream()`:** llama a `rateFeedback_->clear()` junto a `frameLenFeedback_->clear()`.
- **`on_lePacketsPerSec_textChanged(text)`,** solo con `rbSendPackets`, como hoy. `r = packetRateShown_.check(text)`:
  - **Con `r.ok`:** `bits = lineBitRate(r.value, frameLen)`. Si `rbPacketsPerSec` está marcado, `bitsText = QString("%L1").arg(bits, 0, 'f', 0)`, guarda `bitRateShown_ = {bitsText, bits}` **antes** de `leBitsPerSec->setText(bitsText)`. Luego `leGapIbg` "0.0" y `leGapIpg` con `1/r.value`, como hoy.
  - **Sin `r.ok`:** si `rbPacketsPerSec` está marcado, `bitRateShown_ = {}` y `leBitsPerSec->clear()`. Luego `leGapIbg` "0.0" y `leGapIpg->clear()`, sin "inf".
- **`on_leBurstsPerSec_textChanged(text)`:** igual con `burstRateShown_`, `rbSendBursts`, `rbBurstsPerSec` y `lineBitRate(r.value, frameLen, burstSize)`. Sin `r.ok`, `leGapIbg->clear()`, y `leGapIpg` sigue en "0.0". `burstSize` se sigue leyendo como hoy.
- **`on_leBitsPerSec_textEdited(text)`:** `b = bitRateShown_.check(text)`.
  - **Con `b.ok`:** como hoy, con `b.value` en lugar de `XLocale().toDouble(...)`: tasa exacta, texto con 4 decimales y el `ExactRate` de paquetes o ráfagas fijado antes de `setText`.
  - **Sin `b.ok`:** el `ExactRate` de paquetes o ráfagas pasa a `{}` antes de `setText(QString())`, así que ese campo queda vacío, y la separación también, por su `textChanged`.
- **`StoreCurrentStream()`:** `setPacketRate(packetRateShown_.check(lePacketsPerSec->text()).value)` y lo mismo con las ráfagas. Ya no se usa `XLocale` para las tasas en el diálogo.
- **`isCurrentStreamValid()`,** después de la comprobación de longitud y antes de los avisos de preflight:
  - **Qué comprueba:** con `rbSendPackets`, `packetRateShown_.check(lePacketsPerSec->text())`; con `rbSendBursts`, `burstRateShown_.check(leBurstsPerSec->text())`.
  - **Campo culpable:** `leBitsPerSec` si `rbBitsPerSec` está marcado; si no, `lePacketsPerSec` o `leBurstsPerSec`.
  - **Si falla:**
    1. `QMessageBox::warning(this, tr("Invalid Rate"), check.error)`;
    2. `twTopLevel->setCurrentWidget(streamControlTab)`;
    3. `setFocus()` y `selectAll()` en el campo culpable;
    4. `return false`.

### D41
- **En `client/framelencheck.h`:**
  ```cpp
  struct FrameLengthFieldsEnabled { bool len = false; bool min = false; bool max = false; };
  // Which frame length fields the mode 'lenMode' (a StreamBase::FrameLengthMode
  // value) uses; none for an unknown mode
  inline FrameLengthFieldsEnabled frameLengthFieldsEnabled(int lenMode);
  ```
  - `e_fl_fixed` da `{true, false, false}`;
  - `e_fl_inc`, `e_fl_dec` y `e_fl_random` dan `{false, true, true}`;
  - `e_fl_imix` y cualquier otro valor dan `{false, false, false}`.
- **En el diálogo:** `on_cmbPktLenMode_currentTextChanged` se sustituye por `void on_cmbPktLenMode_currentIndexChanged(int index)`, que se conecta por nombre igual que hoy. Aplica `frameLengthFieldsEnabled(index)` a los tres campos con `setEnabled`. Si `index` no es ningún `StreamBase::FrameLengthMode`, además `qWarning("Unhandled/Unknown PktLenMode = %d", index)`.

## Alcance permitido
- **Nuevos:**
  - `client/ratefeedback.h` y `.cpp`;
  - este brief, solo la sección del informe.
- **Modificados:**
  - `client/ratecalc.h` y `client/framelencheck.h`;
  - `client/streamconfigdialog.cpp`, `.h` y `.ui`;
  - `client/CMakeLists.txt` (la fuente nueva);
  - `tests/tst_streamdialog.cpp`, `tests/tst_framelen.cpp`, `tests/tst_accessiblenames.cpp` (solo si hace falta por el cambio de nombre de la pestaña) y `tests/CMakeLists.txt`.

## Fuera de alcance
Se anota en el plan como pendiente:
- `leNumPackets`, `leNumBursts` y `lePacketsPerBurst`: vacío o con letras se guarda como 0 y el stream no envía nada, sin aviso. drone no cae: `AbstractProtocol::lcm` corrige el 0 a 1, `common/abstractprotocol.cpp:1115-1118`;
- el widget del puerto (`client/portwidget.cpp:124-149`) también lee con `XLocale` ("1,5" da 15) y acepta 0, que pone a 0 la tasa de todos los streams (`client/port.cpp:169-205`).

No se cambia:
- `XLocale` (`client/xqlocale.h`): lo siguen usando otros sitios;
- el radio de tasa, que sigue sin recordarse al reabrir (pendiente de OST-028);
- drone, el proto, `StreamBase`, `preflightCheck()` y el aviso de preflight;
- el About: `client/mainwindow.cpp:439` y `:449` ni `client/about.ui`.

## Interfaces y compatibilidad
- **C++ y Qt:**
  - `checkRateInput`, `rateInputError`, `RateCheck`, `ExactRate::check`, `frameLengthFieldsEnabled` y `RateFeedback` son nuevos;
  - de `StreamConfigDialog` cambian solo miembros privados y un slot privado.
- **Protobuf, sesiones y PCAP:** sin cambios.
- **Compatibilidad hacia atrás:** un stream guardado con tasa 0 se abre igual, con la separación vacía. OK, Prev y Next piden corregirla antes de seguir. Una tasa válida que el usuario no toca conserva su valor exacto, como desde OST-028.
- **Windows y Linux:** igual en los dos. Los tests fijan la locale de forma explícita y no dependen de la del sistema.

## Dependencias y licencia
Ninguna nueva.

## Tests (TDD: primero en rojo)
### `tests/tst_streamdialog.cpp`
Todos con locales explícitas: `QLocale(QLocale::English, QLocale::UnitedStates)` y `QLocale(QLocale::German, QLocale::Germany)`.
- **`checkRate_data` / `checkRate`,** con en_US:
  - válidos (con su valor): "1" → 1, "2.5" → 2.5, "1,500.5" → 1500.5, " 7 " → 7;
  - no válidos, con `value` 0 y `error == rateInputError(locale)`: "", "abc", "0", "-3", "1,5", "1e400" e "inf".
- **`checkRateGerman`:** "1,5" da 1.5.
- **`rateErrorExamples`:** con en_US, el error contiene "2.5" y "1,500"; con de_DE, "2,5" y "1.500".
- **`exactRateCheck`:**
  - `{"0.0000", 7.6e-6}` con "0.0000" da `ok` y 7.6e-6 (una tasa exacta pequeña no se rechaza);
  - `{"0.0000", 0}` con "0.0000" no es `ok` y trae el error;
  - con otro texto, el resultado es igual que `checkRateInput`.
- **`RateFeedback`,** sobre los widgets de `Ui::StreamConfigDialog`, con `ui.lblRateError`, `leBurstsPerSec` y `leBitsPerSec` habilitados en `init()`, y un `ExactRate` por campo. El foco perdido se simula con `QFocusEvent` y `sendEvent`, como en los casos de longitud. Casos:
  - `rateMessageOnFocusOut`: "abc" en `lePacketsPerSec` y FocusOut muestran el mensaje con el color de `statusColor`. El texto plano es `rateInputError(QLocale())` y coincide con la descripción del campo.
  - `noRateMessageWhileTyping`: `setText` sin FocusOut no muestra nada.
  - `rateMessageClearsWhenFixed`: tras el error, `setText("5")` lo quita y vacía la descripción.
  - `rateMessageMovesToField`: con el error en `lePacketsPerSec`, un FocusOut con error en `leBitsPerSec` deja la descripción solo en `leBitsPerSec`.
  - `rateMessageClearsWhenDisabled`: con el error a la vista, `setEnabled(false)` del campo dueño lo quita.
  - `ratePopupFocusIgnored`: FocusOut por `Qt::PopupFocusReason` no muestra nada.
  - `rateExactTextAccepted`: con `shownText` "0.0000" y valor 7.6e-6, FocusOut con ese texto no muestra nada.
  - `rateClearHides`: `clear()` oculta el mensaje y vacía las tres descripciones.
- **`streamControlTabName`:** `ui.streamControlTab` existe y es la pestaña de `twTopLevel` con título "Stream Control".

### `tests/tst_framelen.cpp`
- `fieldsEnabledPerMode_data` / `fieldsEnabledPerMode`: los cinco modos, -1 y 5, con los valores de "Comportamiento deseado".

### Fuera de los tests
`StreamConfigDialog` entero sigue sin test (E42). Los slots, OK, Prev y Next se comprueban en la prueba en vivo de Opus.

## Criterios de aceptación
- [ ] Los tests nuevos fallan antes del cambio (anotar el rojo real) y pasan después.
- [ ] `cmake --build --preset msvc-release` sin avisos nuevos en los archivos tocados y `ctest --preset msvc-release` en verde.
- [ ] En WSL, `cmake --build --preset linux-release` sin avisos en los archivos tocados y `ctest --preset linux-release` en verde.
- [ ] `git diff --check` limpio.
- [ ] Ninguna división `1/double(...)` del diálogo puede dar "inf": solo se calcula con una tasa válida.
- [ ] No queda ninguna comparación con el texto del combo de modo.
- [ ] No se modificó ningún archivo fuera del alcance, ni el About.
- [ ] Comandos de test exactos y resultados reales en el informe.

## Riesgos y rollback
- **Separador de miles:** un usuario que escribía "1,5" con coma decimal obtenía 15 sin saberlo; ahora ve el aviso. Es lo que eligió el usuario.
- **Separación vacía:** con una tasa no válida, la separación queda vacía en vez de "inf". Son campos de solo lectura.
- **Rollback:** `git revert` del commit de la tarea.

## Aprobaciones
- Revisión de Opus: PASS en la primera ronda (ver "Revisión de Opus").
- Aprobación del usuario: no hace falta (riesgo bajo o medio, sin dependencias, red ni push). Las decisiones de diseño y la prueba en vivo están aprobadas arriba.

## Informe del implementer
### Archivos
- Nuevos: `client/ratefeedback.h`, `client/ratefeedback.cpp`.
- Modificados: `client/ratecalc.h`, `client/framelencheck.h`, `client/streamconfigdialog.cpp`, `.h`, `.ui`, `client/CMakeLists.txt`, `tests/tst_streamdialog.cpp`, `tests/tst_framelen.cpp`, `tests/CMakeLists.txt`. `tst_accessiblenames.cpp` no hizo falta.

### Desviación del brief
- **Pestaña `tab`/`streamControlTab`:** el brief dice que la pestaña "Stream Control" es `tab` (`.ui:899`) y que hay que renombrarla. Es incorrecto: `tab` (`:899`) es "Variable Fields"; la pestaña "Stream Control" ya se llama `streamControlTab` (`.ui:909`, ya en HEAD). Mi primer intento de renombrar creó un duplicado y lo deshice: **el `.ui` solo gana `lblRateError`**. `isCurrentStreamValid()` usa `streamControlTab` tal cual. El test `streamControlTabName` pasa sin cambio de nombre, así que no tuvo rojo.

### Decisiones menores
- `rateInputError`, `checkRateInput`, `ExactRate::check` y `frameLengthFieldsEnabled` van `inline` en las cabeceras (`ratecalc.h` ahora incluye `QCoreApplication`, `QLocale`, `<cmath>`).
- `RateFeedback` guarda el campo dueño del mensaje (`owner_`) y conecta `textChanged` de cada campo con una lambda.
- `on_cmbPktLenMode_currentIndexChanged`: el `qWarning` sale con `index < e_fl_fixed || index > e_fl_imix`.
- `StoreCurrentStream` guarda `check(...).value` (0 con una tasa no válida); `isCurrentStreamValid()` lo rechaza después. Se quitó `#include "xqlocale.h"` del diálogo (ya no se usa).
- En `isCurrentStreamValid()`, si no está marcado ni `rbSendPackets` ni `rbSendBursts` no se comprueba ninguna tasa.

### Rojo real (paso 2)
`cmake --preset msvc-release` tras escribir los tests y antes del código:
```
CMake Error at C:/Program Files (x86)/Microsoft Visual Studio/18/BuildTools/VC/vcpkg/scripts/buildsystems/vcpkg.cmake:615 (_add_executable):
  Cannot find source file:
    D:/Proyectos/ostinato-1.3.0/.claude/worktrees/next-fase1/client/ratefeedback.h
  tests/CMakeLists.txt:257 (ost_add_test)
CMake Generate step failed.
```
y `cmake --build out/build/msvc-release --target tst_framelen` -> `ninja: error: rebuilding 'build.ninja': subcommand failed`. No se pudo compilar el test (las funciones y la clase no existían), que es el rojo esperado.

### Verde
Windows (una llamada: VsDevShell, PATH de Qt, `cmake --preset msvc-release`, `cmake --build --preset msvc-release 2>&1 | Select-String -Pattern 'warning|error|FAILED'`, `ctest --preset msvc-release`):
- Build: el `Select-String` no devolvió ninguna línea (sin avisos ni errores).
- ctest: `100% tests passed, 0 tests failed out of 32`; `tst_framelen` y `tst_streamdialog` Passed. Con `-o ...,txt`: `tst_streamdialog` `Totals: 39 passed, 0 failed`, `tst_framelen` `Totals: 47 passed, 0 failed` (incluye todos los casos nuevos).

WSL (`cmake --preset linux-release`, `cmake --build --preset linux-release > out/ost029-linux.txt`, `ctest --preset linux-release`):
- Configure y build OK (`[61/61] Linking CXX executable tst_streamdialog`); `grep -E "warning|error"` sobre `out/ost029-linux.txt`: sin coincidencias.
- ctest: `100% tests passed, 0 tests failed out of 32`.

`git diff --check`: sin salida (limpio).

### Linter (`qt_review_lint.py` sobre los 8 archivos C++ tocados o nuevos)
Solo salen 11 `DEP-4 Q_FOREACH/foreach` en `streamconfigdialog.cpp` (líneas 65, 120, 128, 238, 256, 276, 290, 301, 360, 495, 746) y un `ERR-6` en `:991` (`QString("%1 [%2]").arg(...).arg(...)` encadenado: falso positivo). Todo es código preexistente que no toqué. Nada en `ratefeedback.*`, `ratecalc.h`, `framelencheck.h` ni los tests.

### No ejecutado / riesgos
- No arranqué la GUI ni drone: los slots, OK, Prev y Next quedan para la prueba en vivo de Opus (`StreamConfigDialog` sigue sin test).
- `ExactRate::check` y `checkRateInput` usan `QLocale()` por defecto (la del sistema), como el resto de la GUI; los tests fijan la locale.
- Una tasa válida muy pequeña que el diálogo mostró como "0.0000" se acepta mientras el campo no cambia (test `rateExactTextAccepted`).

## Revisión de Opus
**Veredicto: PASS en la primera ronda.**

### Lo que ejecutó Opus
- **Windows,** con las fechas de las 4 fuentes tocadas puestas al día para forzar la recompilación (`client/streamconfigdialog.cpp`, `client/ratefeedback.cpp`, `tests/tst_streamdialog.cpp` y `tests/tst_framelen.cpp`):
  - `cmake --build --preset msvc-release`: 21 objetos, ningún aviso ni error, salida 0;
  - `ctest --preset msvc-release`: `100% tests passed, 0 tests failed out of 32`;
  - `tst_streamdialog.exe -platform offscreen -o out\ost029-tst.txt,txt`: `Totals: 39 passed, 0 failed`, con los 11 casos de `checkRate` (incluido `misplaced group`, "1,5" en en_US), `checkRateGerman`, `rateErrorExamples`, `exactRateCheck`, los 8 de `RateFeedback` y `streamControlTabName`.
- **WSL,** con el script `scratchpad\ost029\wsl-review.sh` (mismos `touch`): `build=0`, 21 compilados, ninguna línea con `warning` ni `error`, y `ctest --preset linux-release` 32/32.
- **Linter `qt_review_lint.py`** sobre `client/ratefeedback.h/.cpp`, `client/ratecalc.h`, `client/framelencheck.h`, `tests/tst_streamdialog.cpp` y `tests/tst_framelen.cpp`: sin hallazgos. En `streamconfigdialog.cpp` solo salen los `foreach` de upstream.
- **`git diff --check`:** limpio.

### Revisión del diff (`qt-cpp-review`)
- **D41:** `on_cmbPktLenMode_currentIndexChanged(int)` aplica `frameLengthFieldsEnabled(index)`, y ya no queda ninguna comparación con el texto del combo. La conexión por nombre sigue funcionando, porque `QComboBox` tiene `currentIndexChanged(int)`. El estado inicial no cambia: lo da el `.ui`, igual que antes.
- **D40:**
  - Las dos divisiones `1/...` solo se calculan con `r.ok`, es decir, con una tasa finita y mayor que 0. Sin tasa válida, la separación y los bits quedan vacíos.
  - `on_leBitsPerSec_textEdited` deja vacío el campo de paquetes o ráfagas con un `ExactRate` vacío. `check("")` coincide con `shownText` "" y da valor 0, así que OK lo rechaza.
  - `isCurrentStreamValid()` enfoca `leBitsPerSec` cuando es el campo que escribe el usuario.
  - `StoreCurrentStream` guarda 0 con una tasa no válida. No llega a drone: OK, Prev y Next lo rechazan antes de cerrar o de cambiar de stream.
- **`RateFeedback`:**
  - Recorre `fields_` con `std::as_const` y no lo modifica mientras recorre, ni siquiera cuando `clear()` se llama desde `eventFilter`.
  - Sigue la misma pauta de `statusColor` y `toHtmlEscaped` que `FrameLengthFeedback`.
- **Nits, sin corregir:**
  - `ratefeedback.cpp` queda entre `params.cpp` y `port.cpp` en `client/CMakeLists.txt`, aunque la lista ya no estaba ordenada del todo;
  - `RateFeedback` y `FrameLengthFeedback` repiten la forma de pintar el mensaje.

### `qt-ui-design`
Cumple WCAG 2.2:
- 3.3.1 (identificación del error, con texto y color);
- 3.3.3 (sugerencia: ejemplos en la locale del usuario, "2.5" y "1,500" en este PC);
- 1.4.1 (el color no es la única señal);
- 1.3.1 (el error queda como `accessibleDescription` del campo).

Igual que en OST-028, el mensaje no se anuncia como mensaje de estado (4.1.3).

### Corrección del brief
El scout confundió la pestaña: `tab` (`.ui:899`) es "Variable Fields", y "Stream Control" ya era `streamControlTab` (`:909`). El implementer lo vio, deshizo su intento de renombrarla y lo dejó escrito. Las secciones afectadas del brief ya están corregidas. Por eso `streamControlTabName` no tuvo rojo; el resto del rojo fue de configuración (CMake no encontraba `ratefeedback.h`).

## Prueba en vivo
El usuario la aprobó con "Sí, con teclas (Recomendado)".
- **Montaje:**
  - el código de este diff, instalado en `out/live-test/ost029` (fuera de git) en modo portable;
  - drone, arrancado por la GUI, escucha solo en `127.0.0.1:7878`, con un único puerto: el loopback (`PortList`);
  - Opus manejó la GUI por UIA, con `SetValue` para los valores, más flechas, Return, Escape, Tab y Backspace enviados con `PostMessage` solo a ventanas de `ostinato.exe`. Nunca texto;
  - sin Apply: nada llegó a drone.

| Paso | Resultado |
|---|---|
| V1 D41, modo de longitud | Fixed: solo "Frame length" activo. Increment, Decrement y Random: solo Min y Max. IMIX: ninguno |
| V2 Stream Control de un stream nuevo | 1.0000 paquetes/s, 672 bits/s, IPG 1.000000000 y sin mensaje |
| V3 "abc" en Packets/Sec | Con el foco aún en el campo, sin mensaje, y Bits/Sec e IPG vacíos (antes 0 e "inf"). Tras Tab sale "Rate must be a number greater than 0, such as 2.5 or 1,500." debajo del grupo, con los ejemplos en la configuración regional del PC |
| V4 "1,5" | El mensaje sigue y Bits/Sec e IPG siguen vacíos; antes se leía como 15 |
| V5 "2.5" | El mensaje desaparece sin salir del campo; 1,680 bits/s e IPG 0.400000000 |
| V6 "0", pestaña Protocol Selection y OK | IPG vacío; aviso "Invalid Rate" con el mismo texto |
| V7 Return en el aviso | El diálogo sigue abierto, en Stream Control, con el foco en Packets/Sec |
| V8 Bits/Sec como entrada, "abcd" y Backspace | Packets/Sec e IPG vacíos (antes "0.0000" e "inf") |
| V9 Tab y OK | El mensaje sale en Bits/Sec; aviso "Invalid Rate"; tras Return, el foco vuelve a Bits/Sec |
| V10 "1000000" y Backspace (100000), y OK | 148.8095 paquetes/s, IPG 0.006720000 y sin mensaje. OK guarda el stream sin aviso de preflight |
| V11 Edit Stream del stream guardado | 148.8095 paquetes/s y "100,000" bits/s, sin mensaje. Pasar por Packets/Sec con Tab sin cambiarlo no avisa (`ExactRate`). Escape cancela |
| V12 cierre | `CloseMainWindow()`: sin `ostinato` ni `drone`, y el 7878 libre. El log tiene 405 líneas, sin `startTransmit`, `startCapture`, avisos, `Unhandled/Unknown PktLenMode`, `kRpcError`, `addStream` ni `modifyStream`. El token sale como `<redacted>` |

- **No verificado en vivo:** la descripción accesible del campo culpable. Qt la publica como `FullDescription` de UIA 3, que el cliente .NET no expone; la cubren los tests unitarios.
- **Observación:** con el mensaje a la vista, el grupo Rate crece (`lblRateError` mide 124 × 60 px, en tres líneas) y empuja hacia abajo el grupo de separaciones (IPG pasa de y = 562 a 628). El grupo de longitud de OST-028 hace lo mismo. No se corrige.
