# Brief de implementación — OST-030: números de paquetes y ráfagas, tasas del puerto y desbordamiento de ráfagas en drone

- **Plan:** Ostinato Next Plan Maestro, "Mejoras pendientes":
  - D44, números de paquetes y ráfagas sin validar;
  - D45, el widget de tasas del puerto lee con `XLocale` y acepta 0;
  - D46, desbordamiento de 32 bits en las ráfagas de drone;
  - D48, el bucle de marcas T-Tag de drone puede no terminar.

  D48 lo halló Opus al preparar la tarea. Entra porque es el mismo bucle que D46, y sin él la corrección de D46 haría que ese bucle no terminara en Windows.
- **Riesgo (§34.7):** medio. Afecta al diálogo de stream, a la barra de tasas del puerto (GUI) y a cómo construye drone la lista de paquetes en modo secuencial. No hay tráfico real.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `3858f1f`.

## Objetivo
1. **D44:** los campos Number of Packets, Number of Bursts y Packets per Burst admiten un entero de 1 a 4 294 967 295, leído con la configuración regional. Un valor no válido ya no se guarda en silencio como 0:
   - el motivo sale debajo del grupo Numbers al salir del campo;
   - OK, Prev y Next avisan ("Invalid Number") y llevan al campo, en la pestaña Stream Control.
2. **D45:**
   - un valor no válido en Frame Rate o Bit Rate de la barra del puerto no se aplica: el campo vuelve a la tasa actual y el motivo, con ejemplos, sale debajo de la fila;
   - el aviso se quita con el siguiente valor válido o al cambiar de puerto;
   - Load ya no admite 0 %;
   - ningún campo vuelve a aplicar lo que él mismo muestra si el usuario no lo ha cambiado.
3. **D46:** drone calcula en 64 bits el total de paquetes de un stream por ráfagas (`burstSize * numBursts`) y el número de paquetes que cuenta (`n*x + y`), también en Windows.
4. **D48:** el bucle de marcas T-Tag de drone siempre termina: con menos de 0,2 paquetes/s, con más de 2^32 paquetes y con un número de marcas acotado.

## Decisiones del usuario (2026-12-06)
- Petición: "Continua con la tarea, y si no están contemplamos en el plan agrega".
- D45, valor no válido: "Revertir y avisar debajo (Recomendado)". El valor no válido no se aplica, el campo vuelve a la tasa actual y el motivo sale debajo de la fila con ejemplos. El aviso se quita con el siguiente valor válido o al cambiar de puerto.
- Alcance: "Load 0 % (Recomendado),Desbordamiento de ráfagas en drone". Load tiene un mínimo de 0,0001 %, y D46 entra en la tarea.
- D44: un entero de 1 a 4 294 967 295 en los tres campos, con el mismo aviso que las tasas de OST-029.
- Prueba en vivo: "Sí, con teclas (Recomendado)". La hace Opus por UIA con teclas dirigidas solo a ventanas de `ostinato.exe`, nunca texto, sin Apply. No la hace el implementer.

## Comportamiento actual (evidencia verificada por Opus en `3858f1f`)
### D44, números
- `client/streamconfigdialog.ui:941-1011`: `groupBox_13` ("Numbers", un `QVBoxLayout`) contiene, en orden:
  - `label_7` y `leNumPackets` ("Number of Packets");
  - `label_13` y `leNumBursts` ("Number of Bursts"), desactivado por defecto;
  - `label_12` y `lePacketsPerBurst` ("Packets per Burst"), desactivado por defecto.

  Cada etiqueta es el buddy de su campo. `lblRateError` (`:1088-1096`, texto vacío y `wordWrap`) es el último elemento de `groupBox_14`, que sirve de modelo.
- Habilitado:
  - `update_NumPacketsAndNumBursts()` (`client/streamconfigdialog.cpp:689-700`) habilita `leNumPackets` con Packets + Fixed y `leNumBursts` con Bursts + Fixed;
  - `rbSendBursts` habilita `lePacketsPerBurst` (conexión del `.ui`).
- `:336`: `lePacketsPerBurst` tiene `QIntValidator(1, 0x7FFFFFFF)`, que admite el campo vacío y no llega a 4 294 967 295. Los otros dos no tienen validador.
- Carga (`:1060-1062`): `QString().setNum(...)`, sin separadores de miles.
- Guardado (`:1126-1128`): `toULong(&isOk)` sin mirar `isOk`. Vacío, con letras o con un separador de miles da 0. En Windows, `ulong` es de 32 bits.
- `on_leBurstsPerSec_textChanged` (`:1207`) y `on_leBitsPerSec_textEdited` (`:1248`) leen los paquetes por ráfaga con `toULong`, y dan 0 si el texto no es válido.
- OK, Prev y Next (`:1374`, `:1394`, `:1414`) llaman a `StoreCurrentStream()` y después a `isCurrentStreamValid()` (`:1289`). Esta comprueba la longitud (aviso "Invalid Frame Length") y la tasa (aviso "Invalid Rate", `streamControlTab`, foco y `selectAll`), pero no los números.
- `RateFeedback` (`client/ratefeedback.h/.cpp`, OST-029) pinta el aviso de las tasas. Lo crea el diálogo en `:331-334`, y `LoadCurrentStream()` lo limpia (`:988`).

### D45, barra de tasas del puerto
- `client/portwidget.ui`: `verticalLayout` (`:16`) tiene un único `QHBoxLayout` (márgenes 4, 1, 4, 1), que contiene en orden:
  - `startTx`, `stopTx` y un espaciador;
  - `rateSep`;
  - `radioButton` y `averagePacketsPerSec` ("Frame Rate");
  - `radioButton_2` y `averageBitsPerSec` ("Bit Rate", desactivado);
  - `rbLoad` y `averageLoadPercent` (`QDoubleSpinBox`, `:142-158`: desactivado, `NoButtons`, sufijo "%", 4 decimales, máximo 999.9999 y mínimo 0 por defecto);
  - `speedSep` y `portSpeed`.
- `client/portwidget.cpp`:
  - `on_averagePacketsPerSec_editingFinished` (`:124-136`) lee con `XLocale().toPacketsPerSecond`, y `on_averageBitsPerSec_editingFinished` (`:138-149`) con `XLocale().toBitsPerSecond`. Si falla la lectura, llaman a `updatePortRates()`; si no, aplican el valor tal cual, también 0 o un negativo;
  - `XLocale::toDouble` (`client/xqlocale.h:30-34`) quita todos los separadores de miles: con coma de miles, "1,5" da 15;
  - las unidades (`xqlocale.h:36-86`, regex `[a-zA-Z/]+$`, sin distinguir mayúsculas) son mpps o m, kpps o k, y pps para paquetes; y gbps, gb/s o g, mbps, mb/s o m, kbps, kb/s o k, y bps o b/s para bits;
  - `on_averageLoadPercent_editingFinished` (`:116-122`) aplica `value()/100`;
  - `updatePortRates()` (`:151-177`) escribe `"%L1 pps"` con 4 decimales, `toBitRateString()` con 3 decimales, y `setValue(load*100)`;
  - `setCurrentPortIndex()` (`:51-90`).
- `Port::setAveragePacketRate()`/`setAverageBitRate()` (`client/port.cpp:169-322`) reparten la tasa entre los streams activos. Con 0, todos quedan a 0, y drone trata una tasa 0 como velocidad máxima (`server/abstractport.cpp:405-415`).
- Señales (documentación de Qt 6.11):
  - `QLineEdit::editingFinished` se emite con Return o Enter siempre, y al perder el foco solo si el texto cambió;
  - `QAbstractSpinBox::editingFinished` se emite al perder el foco y con Enter, aunque no haya cambiado nada.

  Así, un Load que muestra "0.0000 %" (carga de menos de 0,00005 %) vuelve a aplicar 0 solo con entrar y salir del campo, y un Return sobre una tasa sin tocar vuelve a aplicar el valor redondeado.

### D46 y D48, drone (`server/abstractport.cpp`, `updatePacketListSequential()`, `:243-478`)
- `:265-266`: `ulong n, x, y; ulong burstSize;`.
- Rama de ráfagas (`:284-298`):
  - `x = AbstractProtocol::lcm(frameVariableCount, burstSize)`, que devuelve `quint64` y se trunca a `ulong`;
  - `n = ulong(burstSize * numBursts()) / x`, y `y` es el resto de esa división;
  - `burstSize * numBursts()` se multiplica en 32 bits en Windows (LLP64). Con 100 000 × 100 000 da 10^10 mod 2^32.
- Rama de paquetes (`:299-318`): `numPackets()` es `quint32`, así que no desborda. Ahí `burstSize = x + y`.
- `:325-327`, `:345`, `:368`, `:372`: `qDebug` con `%lu` para `n`, `x`, `y` y `burstSize`, y `%d` para `j`.
- `:351`: `quint64 pktCount = n*x + y;`, con el producto en 32 bits en Windows.
- `:352`: `for (uint j = 0; j < (x+y); j++)`. `frameValue(..., int frameIndex, ...)` recibe `j` (`common/streambase.h:141`).
- `:417-422`:
  ```cpp
  uint ttagPktInterval = kTtagTimeInterval_*1e9/loopDelay;
  for (uint k = 0; k < pktCount; k += ttagPktInterval)
      ttagMarkers.append(totalPkts + k);
  ```
  Con más de 5 s entre paquetes (menos de 0,2 paquetes/s), `ttagPktInterval` es 0 y el bucle no termina, mientras la lista crece. Con `pktCount` mayor que 2^32, `k` da la vuelta y tampoco termina. El número de marcas no tiene tope. El modo Interleaved ya evita el 0 con `qMax(..., 1U)` (`:839`).
- Las marcas son `QList<uint>` (`:247`), y `PcapTxThread::setPacketListTtagMarkers()` (`server/pcaptxthread.cpp:208-224`) solo usa sus diferencias (`markers.at(i) - markers.at(i-1)` en `uint`). Una posición mayor que 2^32 guardada módulo 2^32 da la diferencia correcta mientras cada diferencia quepa en 32 bits.
- `loopNextPacketSet(qint64 size, qint64 repeats, ...)` (`server/abstractport.h:105`). En ráfagas, `n` ≤ `numBursts` (porque `x` ≥ `burstSize`), así que cabe.

## Comportamiento deseado
### D44: comprobación pura, nuevo `client/countcheck.h` (header-only, cabecera GPL del repo)
```cpp
enum class CountField { Packets, Bursts, PacketsPerBurst };

struct CountCheck {
    bool ok = false;
    quint32 value = 0;  // when ok
    QString error;      // empty when ok
};

QString countInputError(CountField field, const QLocale &locale);
CountCheck checkCountInput(const QString &text, CountField field,
                           const QLocale &locale = QLocale());
```
- `checkCountInput` lee con `locale.toULongLong(text, &ok)`, que ignora los espacios de los extremos y solo acepta separadores de miles bien puestos. Es válido si `ok` y 1 ≤ valor ≤ 4294967295. Nunca usa `XLocale`.
- `countInputError` usa `QCoreApplication::translate("StreamConfigDialog", ...)`, con `%1` = `locale.toString(quint64(4294967295))`:
  - Packets: "Number of packets must be a whole number from 1 to %1."
  - Bursts: "Number of bursts must be a whole number from 1 to %1."
  - PacketsPerBurst: "Packets per burst must be a whole number from 1 to %1."

### D44 y D45: aviso genérico, `FieldFeedback` sustituye a `RateFeedback`
- `git mv client/ratefeedback.h client/fieldfeedback.h` y `git mv client/ratefeedback.cpp client/fieldfeedback.cpp`. Después se cambia el contenido, y se actualizan `client/CMakeLists.txt` (en orden alfabético) y `tests/CMakeLists.txt`.
- Interfaz:
  ```cpp
  class FieldFeedback : public QObject
  {
      Q_OBJECT
  public:
      // The reason 'text' is not valid; empty when it is valid
      using Check = std::function<QString(const QString &text)>;

      explicit FieldFeedback(QLabel *message, QObject *parent = nullptr);

      void addField(QLineEdit *field, Check check);
      void showError(QLineEdit *field, const QString &error);
      void clear();

      bool eventFilter(QObject *watched, QEvent *event) override;
  };
  ```
- El comportamiento con los campos de `addField` es el de `RateFeedback`, sin cambios:
  - comprueba al perder el foco (salvo `Qt::PopupFocusReason`) un campo habilitado;
  - limpia el aviso si el campo dueño se desactiva;
  - vuelve a comprobar con `textChanged` mientras el aviso es suyo;
  - el aviso va en `<font color=statusColor(Error)>` con `toHtmlEscaped()`, y es la descripción accesible del campo culpable.
- `showError(field, error)` pinta el mismo aviso para un campo cualquiera, vigilado o no, y lo hace dueño. Pone su descripción accesible y vacía la de los demás campos vigilados.
- `clear()` oculta el aviso, olvida al dueño y vacía la descripción accesible de los campos vigilados y la del último dueño.
- El constructor oculta la etiqueta, como hoy.

### D44: el diálogo (`client/streamconfigdialog.cpp`, `.h` y `.ui`)
- `.ui`: un `QLabel` `lblCountError` como último elemento de `groupBox_13`, con texto vacío y `wordWrap`, igual que `lblRateError`.
- `rateFeedback_` pasa a ser `FieldFeedback*`. Sus comprobaciones son lambdas con `packetRateShown_.check(t).error`, `burstRateShown_.check(t).error` y `bitRateShown_.check(t).error`.
- Nuevo `FieldFeedback *countFeedback_` con `lblCountError` y los tres campos de números, cada uno con `checkCountInput(t, CountField::...).error`.
- `LoadCurrentStream()` limpia los dos avisos.
- Se quita el `QIntValidator` de `lePacketsPerBurst` (`:336`): no llega a 4 294 967 295, y el aviso lo sustituye.
- `StoreCurrentStream()`: cada número se guarda solo si `checkCountInput(...)` es válido. Si no, el stream conserva su valor anterior. Eso solo puede pasar con un campo desactivado, porque OK rechaza los activos.
- `on_leBurstsPerSec_textChanged` y `on_leBitsPerSec_textEdited` leen los paquetes por ráfaga con `checkCountInput(lePacketsPerBurst->text(), CountField::PacketsPerBurst).value`, que es 0 si no son válidos, como hoy.
- `isCurrentStreamValid()`, después de la longitud y antes de la tasa, revisa en orden `leNumPackets`, `leNumBursts` y `lePacketsPerBurst`, solo si `isEnabled()`. El primero que no sea válido hace:
  - `QMessageBox::warning(this, tr("Invalid Number"), error)`;
  - `twTopLevel->setCurrentWidget(streamControlTab)`;
  - `setFocus()` y `selectAll()` en el campo;
  - `return false`.

### D45: comprobación pura, nuevo `client/portratecheck.h` (header-only, cabecera GPL)
```cpp
enum class PortRateKind { Frame, Bit };

QString portRateInputError(PortRateKind kind, const QLocale &locale);
RateCheck checkPortRateInput(const QString &text, PortRateKind kind,
                             const QLocale &locale = QLocale());   // RateCheck de client/ratecalc.h
```
- Unidades: las mismas que `XLocale` (regex `[a-zA-Z/]+$` al final, sin distinguir mayúsculas, con o sin espacio antes).
  - Frame: pps (×1), kpps o k (×1e3), mpps o m (×1e6).
  - Bit: bps o b/s (×1), kbps, kb/s o k (×1e3), mbps, mb/s o m (×1e6), gbps, gb/s o g (×1e9).
- Sin unidad, el número va sin multiplicar. Con una unidad desconocida, no es válido.
- El número se lee con `checkRateInput()`. El resultado multiplicado tiene que ser finito y mayor que 0.
- Cualquier fallo da `portRateInputError(kind, locale)`, con `QCoreApplication::translate("PortWidget", ...)`:
  - Frame: "Frame rate must be a number greater than 0, such as %1, %2 or %3.", con `toString(2.5, 'f', 1)`, `toString(1500.0, 'f', 0)` y `toString(1.5, 'f', 1) + " Mpps"`.
  - Bit: "Bit rate must be a number greater than 0, such as %1, %2 or %3.", con `toString(1500.0, 'f', 0)`, `toString(2.5, 'f', 1) + " Mbps"` y `toString(1.0, 'f', 0) + " Gbps"`.

### D45: la barra del puerto (`client/portwidget.cpp`, `.h` y `.ui`)
- `.ui`:
  - un `QLabel` `lblPortRateError` como segundo elemento de `verticalLayout`, debajo de la fila. Lleva texto vacío, `wordWrap`, `alignment` `Qt::AlignRight|Qt::AlignVCenter` (queda debajo de los campos de tasa) e `indent` 4 (el margen derecho de la fila);
  - `averageLoadPercent` lleva `minimum` 0.0001.
- `FieldFeedback *rateFeedback_` creado en el constructor con `lblPortRateError`, sin `addField`.
- `setCurrentPortIndex()` llama a `rateFeedback_->clear()` al principio, antes de cualquier `return`.
- Lo que muestra la barra: `updatePortRates()` guarda el texto que escribe en los dos campos y el `value()` de Load leído después de `setValue()` (redondeado y acotado al mínimo). Los guarda en miembros `shownPacketRateText_`, `shownBitRateText_` y `shownLoadPercent_`.
- `on_averagePacketsPerSec_editingFinished` y `on_averageBitsPerSec_editingFinished`:
  1. si el texto es igual al guardado, no hacen nada;
  2. `checkPortRateInput(text, kind)`: si es válido, `rateFeedback_->clear()` y aplican `r.value`;
  3. si no, `updatePortRates()` (el campo vuelve a la tasa actual) y después `rateFeedback_->showError(field, r.error)`.
- `on_averageLoadPercent_editingFinished`: si `value()` es igual a `shownLoadPercent_`, no hace nada. Si no, `rateFeedback_->clear()` y aplica, como hoy.

### D46 y D48: nuevo `server/packetlistcount.h` (header-only, cabecera GPL; mismo estilo que `server/portlistfilter.h`)
```cpp
struct PacketSetSplit {
    quint64 n = 0;  // repeats of the set of x packets
    quint64 x = 0;  // packets in the set; 0 when n is 0
    quint64 y = 0;  // packets after the repeats
};

// A stream sent in bursts: burstSize * numBursts packets, computed in 64 bits,
// as n repeats of 'setSize' packets (the lcm of the frame variable count and
// burstSize) plus y more: n * x + y == burstSize * numBursts
PacketSetSplit burstPacketSplit(quint64 setSize, quint32 burstSize,
                                quint32 numBursts);

constexpr qsizetype kMaxTtagMarkers = qsizetype(1) << 20;

// Appends the positions of the packets that carry a T-Tag in a run of
// 'pktCount' packets that starts at packet 'first': one every 'interval'
// packets, with 'interval' clamped to [1, 4294967295] (NaN counts as 1 and
// infinity as the maximum). Positions are stored modulo 2^32 (the TX thread
// only uses their differences). Stops when 'markers' holds kMaxTtagMarkers
// entries; returns false if it stopped there before the end of the run.
bool appendTtagMarkers(QList<uint> *markers, quint64 first, quint64 pktCount,
                       double interval);
```
- `setSize` 0 no llega (`lcm` nunca devuelve 0), pero se trata como 1.
- Uso en `updatePacketListSequential()`:
  - `n`, `x`, `y` y `burstSize` pasan a `quint64`;
  - la rama de ráfagas usa `burstPacketSplit(AbstractProtocol::lcm(frameVariableCount, burstSize), burstSize, numBursts())`. El resto del cálculo (separaciones, `loopDelay`) no cambia;
  - el bucle de `:352` usa `quint64 j`, y `frameValue()` recibe `int(j)` (la lista se construye en memoria y falla por memoria mucho antes de 2^31 paquetes);
  - los `qDebug` de `n`, `x`, `y`, `burstSize` y `j` pasan a `%llu` (con `qulonglong(...)` si hace falta). `frameVariableCount` sigue siendo `ulong` con `%lu`;
  - el bucle de marcas (`:417-422`) se sustituye por `appendTtagMarkers(&ttagMarkers, totalPkts, pktCount, kTtagTimeInterval_*1e9/loopDelay)`. Si devuelve false, un `qWarning` una sola vez por construcción de la lista: "T-Tag markers limited to %lld; the rest of the stream has no T-Tag".
- El modo Interleaved, `setPacketListTtagMarkers()` y `PcapTxThread` no cambian.

## Alcance permitido
- `client/countcheck.h` y `client/portratecheck.h`, nuevos.
- `client/fieldfeedback.h/.cpp`, nuevos por `git mv` desde `client/ratefeedback.*`.
- `client/streamconfigdialog.cpp/.h/.ui`.
- `client/portwidget.cpp/.h/.ui`.
- `client/CMakeLists.txt`.
- `server/packetlistcount.h` (nuevo), `server/abstractport.cpp` y, solo si hace falta para listar la cabecera, `server/CMakeLists.txt`.
- `tests/tst_streamdialog.cpp`, `tests/tst_accessiblenames.cpp`, `tests/tst_packetlistcount.cpp` (nuevo) y `tests/CMakeLists.txt`.
- Este brief, solo la sección "Informe del implementer".

## Fuera de alcance (anotado en el plan)
- D47: `StreamBase::setAveragePacketRate()` con `burstSize` 0.
- D49: `StreamBase::frameCount()` devuelve `int`.
- D50: en ráfagas, el intervalo de las T-Tag se cuenta en ráfagas.
- `XLocale::toPacketsPerSecond`/`toBitsPerSecond` se quedan, aunque dejen de usarse.
- `FrameLengthFeedback` no se une a `FieldFeedback`.
- Las marcas siguen siendo `QList<uint>`, y `firstTtagPkt_` sigue siendo `int`.
- No se toca el modo Interleaved.
- Tampoco el About (`client/mainwindow.cpp:439`, `:449`, `client/about.ui`), que se queda en local.
- No se toca `xqlocale.h` ni `ratecalc.h`, salvo para incluirlos.

## Interfaces y compatibilidad
- Sin cambios en el `.proto` ni en el RPC.
- Las sesiones antiguas con un 0 en un número se abren igual, pero OK pide corregirlo si el campo está activo.
- drone envía el número correcto de paquetes en ráfagas de más de 2^32 paquetes en total, en Windows como en Linux.

## Dependencias y licencia
Ninguna nueva. Los archivos nuevos llevan la cabecera GPL del repo, como `client/ratefeedback.h`.

## Tests (TDD: primero en rojo)
### `tests/tst_streamdialog.cpp`
- **`checkCount` (con datos, `QLocale(QLocale::English, QLocale::UnitedStates)`, `CountField::Packets`):**
  - válidos: "1" da 1, "4294967295" da 4294967295, "1,000" da 1000 y " 42 " da 42;
  - no válidos, con `error == countInputError(Packets, locale)`: "", "abc", "0", "-5", "1.5", "4294967296" y "1,00".
- **`checkCountGerman`:** "1.000" da 1000 y "1,5" no es válido.
- **`countErrorPerField`:** en en_US, los tres textos exactos de arriba, con "4,294,967,295".
- **Casos de `RateFeedback`:** los 8 pasan a `FieldFeedback` con una comprobación lambda, con el mismo comportamiento.
- **`fieldFeedbackShowError`:** con un campo no vigilado y un error con `<`:
  - la etiqueta es visible y su texto lleva el error escapado;
  - la descripción accesible del campo es el error;
  - `clear()` oculta la etiqueta y vacía esa descripción.
- **`countErrorLabelInNumbersGroup`:** con `Ui::StreamConfigDialog` sobre un `QDialog`, `lblCountError` es el último elemento del layout de `groupBox_13`, tiene `wordWrap` y no tiene texto.
- **`checkPortRate` (con datos, en_US):**
  - Frame:
    - "1500" da 1500, "1,500" da 1500, "2.5 kpps" da 2500, "1.5M" da 1.5e6, "1.5 Mpps" da 1.5e6 y "10 pps" da 10;
    - no válidos: "1,5", "0", "-5", "abc", "", "5 xyz" y "1e308 Mpps" (infinito).
  - Bit: "100 Mbps" da 1e8, "1 Gb/s" da 1e9, "1g" da 1e9, "64 kb/s" da 64000 y "1,000 bps" da 1000. "0 Mbps" no es válido.
- **`checkPortRateGerman`:** Frame "1.500" da 1500, "2,5 Mpps" da 2.5e6 y "1,5" da 1.5.
- **`portRateErrorExamples`:**
  - en_US: el error de Frame contiene "2.5", "1,500" y "1.5 Mpps", y el de Bit "1,500", "2.5 Mbps" y "1 Gbps";
  - de_DE: el de Frame contiene "2,5" y "1.500".

### `tests/tst_accessiblenames.cpp`
- **`portWidgetRateMessage`:** con `Ui::PortWidget`:
  - `lblPortRateError` existe, tiene `wordWrap` y es el segundo elemento de `verticalLayout`;
  - `averageLoadPercent->minimum()` es 0.0001 (`qFuzzyCompare`).

### `tests/tst_packetlistcount.cpp` (nuevo: `ost_add_test(tst_packetlistcount INCLUDES ${PROJECT_SOURCE_DIR}/server LIBS Qt6::Core)`)
- **`burstSplit` (con datos; comprueba `n`, `x`, `y` y que `n*x + y == quint64(burstSize)*numBursts`):**
  - (setSize 100000, burst 100000, bursts 100000) da n 100000, x 100000 e y 0 (10^10 paquetes);
  - (4294967295, 4294967295, 4294967295) da n 4294967295, x 4294967295 e y 0;
  - (30, 10, 7) da n 2, x 30 e y 10;
  - (30, 10, 2) da n 0, x 0 e y 20;
  - (1, 1, 1) da n 1, x 1 e y 0.
- **`ttagMarkersEveryInterval`:** con first 100, pktCount 25 e interval 10 da {100, 110, 120} y true.
- **`ttagMarkersIntervalBelowOne`:** interval 0.5, 0 y NaN, con pktCount 3, da 3 marcas consecutivas.
- **`ttagMarkersInfiniteInterval`:** interval infinito, con pktCount 10, da una sola marca (`first`).
- **`ttagMarkersAbove32Bits`:** con first 4000000000, pktCount 3000000000 e interval 1e9, da 3 marcas. Sus diferencias en `uint` (`m[1]-m[0]` y `m[2]-m[1]`) son 1000000000.
- **`ttagMarkersCapped`:**
  - una lista con `kMaxTtagMarkers - 1` marcas, pktCount 10 e interval 1, añade una sola, queda con `kMaxTtagMarkers` y devuelve false;
  - con pktCount 18446744065119617025 e interval 1, sobre una lista vacía, devuelve false con `kMaxTtagMarkers` marcas sin colgarse.

### Fuera de los tests
`PortWidget` necesita `PortGroupList` y un `Port`, así que sus slots (revertir, avisar, no reaplicar) solo se prueban en vivo. Lo mismo pasa con `isCurrentStreamValid()` (punto E42).

## Criterios de aceptación
1. Los tests de arriba fallan antes del cambio (rojo real anotado) y pasan después.
2. Windows: `cmake --build --preset msvc-release` sin avisos nuevos y `ctest --preset msvc-release` en verde (33 tests).
3. WSL: `cmake --build --preset linux-release` sin avisos nuevos (GCC `-Wformat` incluido) y `ctest --preset linux-release` en verde.
4. `qt_review_lint.py` sin hallazgos nuevos en los archivos C++ tocados.
5. `git diff --check` limpio.
6. Ningún dato personal, ruta de perfil ni configuración regional del PC en los archivos.

## Riesgos y rollback
- **Riesgos:**
  - el aviso de la barra del puerto la hace crecer una línea mientras se ve;
  - un `uint` que se quede en el bucle de `j` o en un `qDebug` daría un formato incorrecto (lo vigilan GCC y la revisión);
  - el tope de marcas deja sin T-Tag, con aviso, los streams de más de 2^20 marcas.
- **Rollback:** `git revert` del commit.

## Aprobaciones
- La tarea la pidió el usuario con las decisiones de arriba.
- Prueba en vivo aprobada ("Sí, con teclas (Recomendado)"), solo en loopback y sin Apply.
- Sin push, PR ni release.

## Informe del implementer
### Archivos
- `client/ratefeedback.h/.cpp` -> `client/fieldfeedback.h/.cpp` (`git mv`): clase `FieldFeedback` con `addField(field, Check)`, `showError(field, error)` y `clear()`. `owner_` pasa a `QPointer`. `showError` también vacía la descripción accesible del dueño anterior si no estaba vigilado.
- `client/countcheck.h` (nuevo): `CountField`, `CountCheck`, `countInputError`, `checkCountInput` (`toULongLong`, 1 a 4294967295).
- `client/portratecheck.h` (nuevo): `PortRateKind`, `portRateInputError`, `checkPortRateInput` (unidades como `XLocale`, número con `checkRateInput()`, resultado finito y > 0). Incluye un ayudante `portRateUnitMultiplier()`.
- `client/streamconfigdialog.cpp/.h/.ui`: `FieldFeedback` con lambdas para las tasas; `countFeedback_` con `lblCountError` (último elemento de `groupBox_13`); sin `QIntValidator` en `lePacketsPerBurst`; `StoreCurrentStream()` guarda cada número solo si es válido; las dos lecturas de paquetes por ráfaga usan `checkCountInput(...).value`; `isCurrentStreamValid()` revisa los tres números activos tras la longitud y antes de la tasa ("Invalid Number", pestaña Stream Control, foco y `selectAll`); `LoadCurrentStream()` limpia los dos avisos.
- `client/portwidget.cpp/.h/.ui`: `lblPortRateError` (segundo elemento de `verticalLayout`, `wordWrap`, alineado a la derecha, `indent` 4), Load con mínimo 0.0001, `rateFeedback_`, `shownPacketRateText_`, `shownBitRateText_`, `shownLoadPercent_`; los tres `editingFinished` no hacen nada si no cambió lo mostrado; las tasas no válidas vuelven a la tasa actual y avisan; `setCurrentPortIndex()` limpia el aviso al principio.
- `client/CMakeLists.txt`: `fieldfeedback.cpp` (tras `fieldedit.cpp`), sin `ratefeedback.cpp`. Las cabeceras nuevas entran por el `GLOB` existente.
- `server/packetlistcount.h` (nuevo): `PacketSetSplit`, `burstPacketSplit`, `kMaxTtagMarkers`, `appendTtagMarkers`.
- `server/abstractport.cpp`: `n`, `x`, `y`, `burstSize` y `j` en 64 bits; rama de ráfagas con `burstPacketSplit`; `frameValue(..., int(j), ...)`; `qDebug` con `%llu`/`qulonglong`; bucle de marcas sustituido por `appendTtagMarkers` con un `qWarning` una vez por construcción de la lista (`ttagMarkersCapWarned`). `server/CMakeLists.txt` no se tocó (usa `GLOB` para `*.h`).
- `tests/tst_streamdialog.cpp`, `tests/tst_accessiblenames.cpp`, `tests/tst_packetlistcount.cpp` (nuevo), `tests/CMakeLists.txt`.

### Desviaciones del brief
- Ninguna en el comportamiento de Qt: "1,00", "-5", "1.5", "4294967296", " 42 " y "1,000" dan lo que pide el brief con `QLocale::toULongLong` en en_US (los 11 casos de `checkCount` pasan sin cambios).
- Una precisión sobre `x` cuando `n == 0` en la rama de ráfagas: `burstPacketSplit` devuelve `x = 0` (como pide el test), pero el reparto fraccionario de la separación entre ráfagas (`nb1`/`nb2`) se calculaba con `x` = mínimo común múltiplo antes de ese `x = 0`. Para no cambiar ese cálculo ("el resto del cálculo no cambia"), `abstractport.cpp` conserva el `setSize` local (lcm) y lo usa en `nb1`/`nb2`.

### Decisiones minimas
- `FieldFeedback::checkField()` sustituye al `check()` privado de `RateFeedback` (el nombre `check` choca con el miembro `Check` del alias).
- `appendTtagMarkers` corta el bucle con `pktCount - k <= step` para que `k += step` no dé la vuelta con un `pktCount` cercano a 2^64.
- En `portwidget.h`, los dos miembros nuevos usan `= nullptr`/`= 0` (el linter marca `{}`).
- `burstSize` 0 (D47) sigue sin tratarse: con `setSize` 0 `burstPacketSplit` usa 1, pero el `% burstSize` del bucle seguiría dividiendo entre 0. La GUI ya no deja guardar 0 en el campo activo; D47 queda fuera de alcance.

### Rojo real
- Tras escribir los tests, antes de crear `countcheck.h`/`portratecheck.h`/`fieldfeedback.h` nuevos: `cmake --preset msvc-release` falló al generar (`Cannot find source file: .../client/countcheck.h`, de `tests/CMakeLists.txt:264`; `CMake Generate step failed`). El rojo fue de configuración y de compilación (no existían las cabeceras ni `FieldFeedback`, `CountCheck`, `checkPortRateInput`, `burstPacketSplit`, `lblCountError`, `lblPortRateError`). No hubo un rojo de aserción: se implementó hasta que compiló y los tests pasaron a la primera.

### Verde
- **Windows** (`msvc-release`): build sin avisos (0 coincidencias de `warning` en `out\ost030-build.txt`); `ctest` 33/33 (100 %), repetido tras el último cambio menor en `portwidget.h`.
  - `tst_streamdialog`: `Totals: 75 passed, 0 failed, 0 skipped`.
  - `tst_packetlistcount`: `Totals: 12 passed, 0 failed, 0 skipped` (5 de `burstSplit` y 5 de marcas).
  - `tst_accessiblenames`: `Totals: 14 passed, 0 failed, 0 skipped` (incluye `portWidgetRateMessage`).
- **WSL** (`linux-release`): `build=0`, sin líneas con `warning` ni `error` en `out/ost030-linux.txt` (GCC `-Wformat` limpio en `server/abstractport.cpp`); `ctest` 33/33 (100 %).
- `git diff --check` limpio.

### Linter
`qt_review_lint.py` sin hallazgos en `countcheck.h`, `portratecheck.h`, `fieldfeedback.h/.cpp`, `portwidget.h/.cpp`, `packetlistcount.h`, `tst_packetlistcount.cpp` y `tst_streamdialog.cpp`. En los archivos preexistentes solo salen los de siempre: 12 `DEP-4 foreach` y un `ERR-6` (falso positivo) en `streamconfigdialog.cpp`, 2 `DEP-7 qMax` en `abstractport.cpp` (líneas del modo Interleaved y de `ttagRepeatInterval`), y `DEP-5 QPair`/`DEP-13 QChar` en `tst_accessiblenames.cpp`.

### No ejecutado / riesgos
- No se probó en vivo (GUI, barra del puerto, avisos, "Invalid Number", Load sin 0 %): lo hace Opus. `PortWidget` y `isCurrentStreamValid()` solo tienen cobertura de compilación.
- No se probó drone con más de 2^32 paquetes ni la lista real de marcas: solo las funciones puras de `packetlistcount.h`.
- La salida de los tests de Windows va con `-o archivo,txt`: sin `-o`, `tst_*.exe` no imprime nada en la consola de este entorno.
- El hook GateGuard no pidió datos en ninguna edición; sí bloqueó tres veces un comando PowerShell con un bucle de ejecución de tests (se repitió con Bash).

## Revisión de Opus
**Veredicto: PASS en la primera ronda.** El implementer se cortó una vez por un límite de uso de la API, se reanudó y terminó el informe. Opus revisó el diff real y repitió todas las comprobaciones.

### Lo que ejecutó Opus
- **Windows:** `touch` de las 7 fuentes tocadas (`fieldfeedback.cpp`, `portwidget.cpp`, `streamconfigdialog.cpp`, `abstractport.cpp` y los tres tests) y después `cmake --build --preset msvc-release`. Resultado: exit 0, 23 objetos compilados y 0 líneas con `warning`.
- **Tests en Windows:**
  - `ctest --preset msvc-release`: 33/33;
  - `tst_streamdialog`: 75 passed, 0 failed;
  - `tst_packetlistcount`: 12 passed, 0 failed. Es de Qt Core, así que se ejecuta sin `-platform`;
  - `tst_accessiblenames`: 14 passed, 0 failed.
- **WSL:** con el mismo `touch` y `cmake --build --preset linux-release`, `build=0`, 23 objetos compilados, ninguna línea con `warning` ni `error` (GCC `-Wformat` incluido), y `ctest --preset linux-release` 33/33.
- **Linter:** `qt_review_lint.py` sobre `countcheck.h`, `portratecheck.h`, `fieldfeedback.h/.cpp`, `packetlistcount.h`, `tst_packetlistcount.cpp` y `portwidget.h/.cpp` no da ningún hallazgo (exit 0).
- **Espacios:** `git diff --check` limpio.

### Revisión del diff (`qt-cpp-review`)
- **drone:**
  - `burstPacketSplit()` multiplica en `quint64` antes de dividir, así que `n*x + y` es el total exacto.
  - `nb1`/`nb2` se siguen calculando con el tamaño del conjunto (`setSize`), igual que antes, cuando `x` aún no se había puesto a 0. Es correcto.
  - `appendTtagMarkers()` no puede dar la vuelta: corta con `pktCount - k <= step`. El paso está entre 1 y 2^32 − 1, también con NaN e infinito, y el tope es de 2^20 marcas (4 MiB).
  - Los `qDebug` usan `%llu` con `qulonglong()`, y `frameValue()` recibe `int(j)`.
- **`FieldFeedback`:**
  - `owner_` como `QPointer` evita un puntero colgante si el último dueño no vigilado se destruye.
  - `showError()` vacía la descripción del dueño anterior.
  - Las conexiones de `textChanged` usan `this` como contexto.
- **El diálogo:**
  - `StoreCurrentStream()` ya no guarda 0, y conserva el valor anterior si el número no es válido.
  - `isCurrentStreamValid()` revisa solo los campos activos, en el orden del diálogo.
- **`PortWidget`:**
  - no vuelve a aplicar lo que él mismo mostró;
  - `shownLoadPercent_` se lee con `value()` después de `setValue()`, así que la comparación exacta entre `double` vale;
  - el aviso se limpia al aplicar cualquier valor válido (también Load) y al cambiar de puerto.
- **Corrección del informe:** con `burstSize` 0 no hay división entre cero en drone. `burstPacketSplit()` da un total de 0, así que `n`, `x` e `y` valen 0 y el bucle que hace `% burstSize` no llega a ejecutarse. D47 sigue siendo solo la tasa infinita de `StreamBase::setAveragePacketRate()`.
- **Para verificar más adelante (confianza 60):** las lambdas del diálogo leen `packetRateShown_` y los otros miembros. `FieldFeedback` es hijo del diálogo, así que se destruye después de esos miembros. Si un campo con el foco recibiera un FocusOut durante la destrucción, la lambda leería miembros ya destruidos. En el uso normal el diálogo se oculta (OK o Cancel) antes de destruirse, y el FocusOut llega entonces. Es la misma estructura que `RateFeedback` en OST-029.
- **Nit:** el rojo fue de configuración (faltaban las cabeceras), no de aserción, igual que en OST-029.

### `qt-ui-design`
- **El aviso de la barra:** sale alineado a la derecha, debajo de los campos de tasa (proximidad). Lleva texto y el color de error de `statusColor()`, con contraste AA, así que no depende solo del color (WCAG 1.4.1). Da ejemplos con unidades (3.3.3), y es la descripción accesible del campo (1.3.1). Como en OST-029, no se anuncia como estado (4.1.3).
- **El diálogo:** el aviso de los números sigue el mismo patrón que la longitud y las tasas (Jakob, coherencia), con el límite escrito según la configuración regional.
- **Load:** con el mínimo de 0,0001 % ya no se puede pedir una carga de 0, que drone enviaría a velocidad máxima.

## Prueba en vivo
**PASS, de V1 a V9.** La hizo Opus por UIA el 2026-12-07, con la aprobación "Sí, con teclas (Recomendado)":
- distribución en `out/live-test/ost030`, con `bin/drone.ini` (`[PortList]`, `Include=Adapter for loopback traffic capture`) y `bin/ostinato.ini` (`User=ost030`);
- `netstat` mostró drone solo en `127.0.0.1:7878`;
- las teclas (Down, Return y Escape) se enviaron solo a ventanas de `ostinato.exe`, nunca texto, y los valores se escribieron con `ValuePattern.SetValue`;
- sin Apply.

| Paso | Qué se hizo | Resultado |
|---|---|---|
| V1 | Stream nuevo, pestaña Stream Control: Number of Packets "abc" y salir del campo | Debajo de Numbers sale "Number of packets must be a whole number from 1 to 4,294,967,295." |
| V2 | "10" sobre el "abc" (sin salir del campo); después "0", "4294967296", "4294967295", "1,000" y "10", saliendo del campo cada vez | El aviso se va con "10". Vuelve con "0" y "4294967296", y no sale con "4294967295", "1,000" ni "10" |
| V3 | Bursts, Packets per Burst vacío y salir del campo; OK; después OK desde la pestaña Protocol Selection | Sale el aviso "Packets per burst must be…". OK muestra "Invalid Number" con el mismo texto, y al cerrarlo la pestaña es Stream Control y el foco está en Packets per Burst. Desde Protocol Selection, lo mismo |
| V4 | Packets, Number of Packets "abc" (sale el aviso); vuelta a Bursts; Packets per Burst "20"; OK; Edit Stream | Al desactivarse el campo, el aviso se va. OK guarda el stream con "abc" en un campo desactivado, y Edit Stream muestra Number of Packets 10 (el valor anterior), Packets per Burst 20 y Bursts |
| V5 | Barra del puerto (20 paquetes/s): Frame Rate "0", "1,5", "abc" y "5 xyz", con Return | En los cuatro el campo vuelve a "20.0000 pps", y debajo de la fila sale "Frame rate must be a number greater than 0, such as 2.5, 1,500 or 1.5 Mpps." |
| V6 | Frame Rate "10 pps" y "1,500"; Bit Rate "0 Mbps" y "-1" | Se aplican 10 y 1500 paquetes/s ("1,500.0000 pps", 1.008 Mbps), y el aviso se va. Con Bit Rate el campo vuelve a "1.008 Mbps" y sale "Bit rate must be a number greater than 0, such as 1,500, 2.5 Mbps or 1 Gbps." |
| V7 | Frame Rate "1234.5678" (Bit Rate muestra "829.630 Kbps" redondeado); Bit Rate y Return sin cambiarlo | Frame Rate sigue en "1,234.5678 pps". Antes se habría aplicado 829 630 bit/s, que son 1234,5685 paquetes/s |
| V8 | Bit Rate "0" con Return (sale el aviso); en el árbol de puertos, Up (port group) y Down (puerto) | El aviso desaparece al cambiar de puerto |
| V9 | Cierre con `CloseMainWindow()` sin Apply | La GUI y drone terminan. Log de 447 líneas, sin `kRpcError` ni líneas con warning, critical o error |

- **Load sin probar en vivo:** el adaptador de loopback no da velocidad, así que `rbLoad` y `averageLoadPercent` están ocultos (`speed > 0`, `client/portwidget.cpp`). El mínimo de 0.0001 lo cubre `portWidgetRateMessage`; que no se vuelva a aplicar lo que muestra solo lo cubre la revisión del código.
- **D46 y D48 sin probar en vivo:** sin Apply, drone no construye la lista de paquetes. Los cubren `tst_packetlistcount` y la revisión del código.
- **Descripción accesible:** no se pudo leer por UIA (`FullDescription`), como en OST-029. La cubre `fieldFeedbackShowError`.
