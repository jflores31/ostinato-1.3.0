# Brief de implementación — OST-004: diferencias de tiempo de 64 bits en TX

- **Plan:** Ostinato Next Plan Maestro, Fase 1, Tarea 4 (§25.5 n.º 7; Review Focus 3).
- **Riesgo (§34.7):** medio. Toca el bucle de TX de drone (temporización entre paquetes) y una cabecera compartida del server. No toca dependencias, red real ni release; los tests son offline.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `7d77fde`.

## Objetivo
En Windows, la duración de una transmisión y las diferencias entre timestamps se calculan en 64 bits:
- Una transmisión de 2200 s informa 2200 s. Hoy, por encima de 2^31 µs (unos 35,8 minutos), el valor se trunca a 32 bits.
- `udiffTimeStamp` no divide por cero y no devuelve un valor absurdo cuando `end` es anterior a `start`.
- Un retardo entre paquetes mayor que lo que cabe en `unsigned long` se espera entero.

Las duraciones y retardos que ya caben en 32 bits dan exactamente los mismos valores que hoy.

## Comportamiento actual (evidencia del scout, verificada por Opus)

### `server/timestamp.h` (solo cabecera, sin `.cpp`)

**Rama de Windows (`:72-91`):**
- `udiffTimeStamp` devuelve `long`, que en MSVC es de 32 bits.
- `(end->QuadPart - start->QuadPart)*long(1e6)/gTicksFreq` se calcula en 64 bits, porque `QuadPart` es `LONGLONG`, pero se trunca al devolverlo. Por encima de 2^31 µs da la vuelta a negativo.
- Si `end < start`, la rama del FIXME (`:87-89`) devuelve `start*1e6/freq`, que es el contador absoluto y no una diferencia.
- `static quint64 gTicksFreq;` (`:74`) tiene una copia por cada unidad de traducción. Solo se inicializa en el constructor de `PcapTxThread` (`server/pcaptxthread.cpp:34-41`). Si `QueryPerformanceFrequency` falla, queda en 0 y hay una división por cero.

**Resto de ramas:**
- **Linux (`:49-70`):** devuelve `long` (64 bits en Linux), con `diff.tv_sec*1e6` en `double`.
- **Otras plataformas (`:92-95`):** devuelve `long` 0.
- **`USE_NSEC_TIMESTAMP` (`:30-48`):** no se define en ningún sitio; es código muerto.

### Llamadores (todos en `server/pcaptxthread.cpp`)
- **Variable `overHead`:**
  - `:273` `long overHead = 0;`
  - `:332-333` `overHead += seq->usecDuration_ - udiffTimeStamp(&ovrStart, &ovrEnd);`: `ulong` menos `long`, en aritmética sin signo de 32 bits.
  - `:356` `qDebug("overHead = %ld", overHead);`
  - `:433-434` y `server/pcaptxthread.h:70-71`: el parámetro `long &overHead`.
  - `:497` `overHead -= udiffTimeStamp(&ovrStart, &ovrEnd);`
- **Variables `usecs` y `usec`:**
  - `:348` `long usecs = seq->usecDelay_ + overHead;`
  - `:368` `long usecs = loopDelay_ + overHead;`
  - `:493-494` `long usec = (hdr->ts.tv_sec - ts.tv_sec) * 1000000 + (hdr->ts.tv_usec - ts.tv_usec);`: el producto es de 32 bits (`tv_sec` es `long` en Winsock y `1000000` es `int`), así que se desborda si dos paquetes están separados más de 2147 s.
- **Duración total:** `:382` `lastTxDuration_ = udiffTimeStamp(&startTime, &endTime)/1e6;`. Es la duración de toda la transmisión, que devuelve `lastTxDuration()` y llega a `server/pcapport.h:79` y `server/pcaptransmitter.cpp:144`.
- **Retardos:** `:350`, `:371` y `:501` `(*udelayFn_)(usecs);`, con `void (*udelayFn_)(unsigned long);` (`pcaptxthread.h:86`). En Windows, `unsigned long` es de 32 bits (máximo 71,6 minutos).
- **Depuración:** `:287-289` `qDebug("... usecDuration = %ld ...", usecDuration_)`.

### `server/packetsequence.h`
- `:57-60` `usecDuration_ += (pktHeader->ts.tv_sec - lastPacket_->ts.tv_sec) * long(1e6);`: el producto es de 32 bits y se desborda con huecos de más de 2147 s.
- `ulong usecDuration_;` (`:90`) da la vuelta a los 4295 s.
- `pcaptxthread.cpp:323` usa `usecDuration_` para elegir la ruta de Windows.

### Corrección al plan
`server/streamtiming.cpp:137-140` **no** se desborda:
- `time_t` es de 64 bits en el UCRT (`corecrt.h:681-684`), y el repo no define `_USE_32BIT_TIME_T`.
- Por eso `diff.tv_sec*long(1e9)` es de 64 bits.

`streamtiming` no cambia; el caso de 3 s del plan queda como test de regresión.

### Entorno de compilación y tests
- drone se compila con `WIN32_LEAN_AND_MEAN` (`server/CMakeLists.txt:58`): `<windows.h>` no trae `struct timeval`, que viene de `<winsock2.h>` (por `pcap.h` o por `streamtiming.h:33`).
- `timevalops.h` (macros de Windows) depende de `Q_OS_WIN32`.
- **Tests:** ninguno cubre `timestamp.h`, `streamtiming`, `pcaptxthread` ni `packetsequence`. `PcapTxThread` (handle pcap) y `PacketSequence` (sendqueue) necesitan Npcap en ejecución, así que no se prueban en unitario.
- **Precedente:** `tst_droneparams` (`tests/CMakeLists.txt:106-113`) compila fuentes de `server/` y define `WIN32_LEAN_AND_MEAN`.

## Comportamiento deseado

### 1. `server/timestamp.h`

**a. Contrato común.**
- `udiffTimeStamp` devuelve `qint64` en todas las ramas: los microsegundos transcurridos de `start` a `end`, y **0 si `end` es anterior a `start`**.
- Un comentario breve encima de cada definición.

**b. Rama de Windows.**
- Se añade `#include <winsock2.h>` (para `struct timeval`) antes de `#include <windows.h>`.
- En `udiffTimeStamp`:
  - si `gTicksFreq == 0` o `end->QuadPart < start->QuadPart`, devuelve 0;
  - si no, con `const qint64 freq = qint64(gTicksFreq);` y `const qint64 ticks = end->QuadPart - start->QuadPart;`, devuelve `(ticks / freq) * 1000000 + (ticks % freq) * 1000000 / freq`.
- La fórmula da el mismo valor (truncado hacia abajo) que hoy para todo lo que hoy no se desborda, y no se desborda con duraciones de años.
- Se elimina la rama del FIXME.

**c. Ramas de Linux y de otras plataformas.**
- **Linux (sin `USE_NSEC_TIMESTAMP`):** devuelve `qint64` con aritmética entera, `qint64(diff.tv_sec) * 1000000 + diff.tv_usec`, y 0 si sale negativo (por ejemplo, porque `gettimeofday` vuelve atrás).
- **Otras plataformas:** devuelve `qint64` 0, y su rama añade `#include <sys/time.h>` para el apartado 1.d.
- La rama `USE_NSEC_TIMESTAMP` no se toca.

**d. Nueva función común**, fuera del bloque de plataformas (después de su `#endif`):
```cpp
// Returns end - start in usecs, computed in 64 bits; negative if end is
// before start (packet timestamps of a capture may go backwards)
static inline qint64 udiffTimeval(const struct timeval &start,
                                  const struct timeval &end)
```
- Calcula `(qint64(end.tv_sec) - start.tv_sec) * 1000000 + (qint64(end.tv_usec) - start.tv_usec)`.
- No limita el resultado a 0: los llamadores conservan su comportamiento actual con timestamps decrecientes.

**e. Nueva función común:**
```cpp
// Calls delayFn for usecs microseconds in chunks of at most
// kMaxUdelayChunk, so that each one fits an unsigned long on every
// platform; does nothing if usecs <= 0
static inline void udelayChunked(void (*delayFn)(unsigned long), qint64 usecs)
```
- Usa `static constexpr qint64 kMaxUdelayChunk = 0x7fffffff;` (2^31 - 1 µs).
- Hace un bucle: `chunk = qMin(usecs, kMaxUdelayChunk); delayFn(static_cast<unsigned long>(chunk)); usecs -= chunk;`.

### 2. `server/packetsequence.h`
- `#include "timestamp.h"` después de `#include "pcapextra.h"`.
- `quint64 usecDuration_;` en vez de `ulong`.
- `:57-60` pasa a `usecDuration_ += udiffTimeval(lastPacket_->ts, pktHeader->ts);`. Con timestamps decrecientes, la suma sin signo de 64 bits da la vuelta igual que la de hoy, que es de 32 bits.

### 3. `server/pcaptxthread.h` y `server/pcaptxthread.cpp`
- **Variable `overHead`:**
  - `:273` `qint64 overHead = 0;`
  - `:332-333` `overHead += qint64(seq->usecDuration_) - udiffTimeStamp(&ovrStart, &ovrEnd);`
  - `:356` `qDebug("overHead = %lld", overHead);` (`qint64` es `long long` en Qt 6).
  - `:433-434` y `pcaptxthread.h:70-71`: `qint64 &overHead`.
- **Variables `usecs` y `usec`:**
  - `:348` `qint64 usecs = seq->usecDelay_ + overHead;`
  - `:368` `qint64 usecs = qint64(loopDelay_) + overHead;`
  - `:493-494` `qint64 usec = udiffTimeval(ts, hdr->ts);`
- **Retardos:** `:350`, `:371` y `:501`: `udelayChunked(udelayFn_, usecs);` (o `usec`) en vez de `(*udelayFn_)(...)`. La condición `> 0` y la asignación de `overHead` se quedan como están.
- **Depuración:** `:287-289`: el formato de `usecDuration` pasa a `%llu` con `qulonglong(...)`.
- **Sin cambios:**
  - `:382`: ya es de 64 bits gracias al apartado 1.
  - Los `Q_ASSERT(overHead <= 0)`.
  - `:323`: comprobar que no da un aviso nuevo de comparación entre tipos con y sin signo. Si lo da, usar `qint64(seq->usecDuration_) <= 1000000`, que da el mismo resultado.

### 4. Estilo
Comentarios en inglés, con el estilo de cada archivo. Sin cabeceras GPL nuevas salvo en el test.

## Alcance permitido
- `server/timestamp.h`
- `server/packetsequence.h`
- `server/pcaptxthread.h` (solo la firma de `sendQueueTransmit`)
- `server/pcaptxthread.cpp` (solo las líneas del apartado 3)
- `tests/tst_timestamp.cpp` (nuevo)
- `tests/CMakeLists.txt` (registro del test)

## Fuera de alcance (se anota, no se toca)
- **`server/streamtiming.*`:** no cambia; solo se prueba.
- **Retardos de repetición y de bucle:**
  - `usecDelay_` (`long`) y su cálculo en `pcaptxthread.cpp:117` y `:143-147` (retardos de más de 2147 s);
  - `loopDelay_` en `:202`, y su comentario "in nanosecs", que es falso: guarda µs (`pcaptxthread.h:84`).
- **`udelay()` y el tipo de `udelayFn_`.**
- **`gTicksFreq`:** que sea `static` en la cabecera, con una copia por unidad de traducción, y su inicialización en el constructor.
- **`timevalops.h`:** su `timercmp`, que tiene una `g(` sobrante y no se usa.
- **Rama `USE_NSEC_TIMESTAMP`, y el reloj de pared de Linux** (`gettimeofday`), que debería ser monotónico: Tarea 9 / OST-406.
- Cualquier otro archivo.

## Interfaces y compatibilidad
- **C++/Qt/API:** `udiffTimeStamp` pasa de `long` a `qint64`. Las funciones nuevas son `udiffTimeval` y `udelayChunked`, ambas `static inline` en `timestamp.h`. `sendQueueTransmit` recibe `qint64 &`. `PacketSequence::usecDuration_` pasa a `quint64`. No hay otros llamadores (comprobarlo con grep).
- **Protobuf, sesiones y PCAP:** sin cambios.
- **Windows:** es el objetivo de la tarea.
- **Linux:** la rama cambia de tipo y no se puede compilar aquí; se verificará en la Tarea 9.
- **Compatibilidad hacia atrás:** los valores que hoy caben en 32 bits no cambian.

## Dependencias y licencia
Ninguna dependencia nueva. No hace falta aprobación.

## Tests
Archivo nuevo `tests/tst_timestamp.cpp`:
- Con la cabecera GPL del repo y `QTEST_GUILESS_MAIN`.
- Incluye, en este orden, `"streamtiming.h"`, `"timestamp.h"` y `<QtTest>`.
- `gTicksFreq` es la copia de la unidad de traducción del test, y cada caso la fija.

**Casos solo de Windows** (`#ifdef Q_OS_WIN32`; si no, `QSKIP`):
- **`windowsLongDurations` (data-driven):**
  - Columnas `freq` (`quint64`), `ticks` (`qint64`) y `expected` (`qint64`).
  - `start.QuadPart = 1000000007` y `end = start + ticks`.
  - Filas:
    - `"1s@10MHz"`: 10000000, 10000000, 1000000;
    - `"2200s@10MHz"`: 10000000, 22000000000, 2200000000;
    - `"30days@10MHz"`: 10000000, 25920000000000, 2592000000000;
    - `"5000s+1000ticks@3579545Hz"`: 3579545, 3579545LL*5000 + 1000, 5000000279.
- **`windowsEndBeforeStartIsZero`:** con `freq` 10 MHz, `start` 5000000 y `end` 4000000, da 0.
- **`windowsZeroFrequencyIsZero`:** con `gTicksFreq = 0` y `ticks` 100, da 0.

**Caso solo de Linux** (`#ifdef Q_OS_LINUX`; si no, `QSKIP`):
- **`linuxDurations`:** `{10, 0}`→`{9, 500000}` da 0, y `{0, 0}`→`{5000, 0}` da 5000000000.

**Casos de todas las plataformas:**
- **`timevalDiff` (data-driven):**
  - `"5000s"`: (0,0)→(5000,0) da 5000000000;
  - `"borrow"`: (100,900000)→(101,100000) da 200000;
  - `"backwards"`: (200,0)→(100,0) da -100000000;
  - `"maxLongSec"`: (0,0)→(2147483647,999999) da 2147483647999999.
- **`udelayChunked` (data-driven):** una función estática del test registra en una lista los argumentos de cada llamada.
  - 0 da `{}`;
  - -5 da `{}`;
  - 1000 da `{1000}`;
  - 5000000000 da `{2147483647, 2147483647, 705032706}`.
- **`streamTimingLatencyAbove2s`** (regresión):
  - Se parte de `StreamTiming::instance()->clear(1);`.
  - Puerto 1, GUID 5:
    - T-Tag 0: TX `{100, 500000000}` y RX `{104, 250000000}` (3,75 s);
    - T-Tag 1: TX `{200, 0}` y RX `{201, 0}` (1 s).
  - `stats(1, 5)` debe dar `latency == 2375000000` y `jitter == 2750000000`.
  - El jitter supera `INT_MAX` y así comprueba la sobrecarga de `abs()`.

**Registro en `tests/CMakeLists.txt`**, siguiendo a `tst_sign` y `tst_droneparams`:
```cmake
ost_add_test(tst_timestamp
    SOURCES linkstubs.cpp ${PROJECT_SOURCE_DIR}/server/streamtiming.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/server
    LIBS ostproto ostversion)
target_compile_definitions(tst_timestamp PRIVATE WIN32_LEAN_AND_MEAN)
```
Si AUTOMOC no encuentra `streamtiming.h`, se añade a `SOURCES`.

**Rojo (TDD), en dos pasos antes de tocar `server/`:**
1. Con solo los casos que usan la API actual (los de Windows y `streamTimingLatencyAbove2s`):
   - fallan `2200s`, `30days`, `5000s+…` y `windowsEndBeforeStartIsZero`;
   - `windowsZeroFrequencyIsZero` se ejecuta aparte (`tst_timestamp.exe windowsZeroFrequencyIsZero`), porque hoy divide por cero y puede abortar el ejecutable;
   - `1s` y `streamTimingLatencyAbove2s` pasan.
2. Después se añaden `timevalDiff` y `udelayChunked`: el test deja de compilar, porque esas funciones aún no existen.

**Verde:** `tst_timestamp` sin fallos y `ctest --preset msvc-release --timeout 60` con 16/16.

Los exe de Qt Test solo dan salida con `-o <archivo>,txt`, con `QT_QPA_PLATFORM=offscreen` y `C:\Qt\6.8.3\msvc2022_64\bin` en `PATH`.

## Criterios de aceptación
- [ ] `tst_timestamp` pasa entero y el informe incluye la salida real del rojo de los pasos 1 y 2.
- [ ] `ctest --preset msvc-release --timeout 60`: 16/16.
- [ ] `drone.exe` compila. Sin ningún `warning C` nuevo en los archivos recompilados (la línea base son 5 avisos en otros archivos); el informe incluye el grep de avisos.
- [ ] `git status --short -uall` muestra solo los archivos del alcance. `git diff --check` está limpio.
- [ ] Sin caracteres no ASCII ni datos personales en los archivos tocados.
- [ ] El informe dice explícitamente lo que no se ejecutó: la rama de Linux y la transmisión real.
- [ ] No se modificó ningún archivo fuera del alcance. Sin commit: lo hace Opus tras revisar.

## Riesgos y rollback
- **Incluir `timestamp.h` en `packetsequence.h`** lo lleva a todas las unidades que incluyen `pcaptxthread.h`. Es una cabecera `static inline` con guardas, y con `WIN32_LEAN_AND_MEAN` incluir `<winsock2.h>` antes de `<windows.h>` es el orden correcto. El build completo de drone lo verifica.
- **Rama de Linux:** sin compilar hasta la Tarea 9.
- **Rollback:** `git checkout -- <archivos>` y borrar `tests/tst_timestamp.cpp` antes del commit, o `git revert` del commit único.

## Aprobaciones
- Revisión de Opus: PASS en la ronda 1 (`qt-cpp-review` con lint y 6 agentes: nada por encima de 80). Opus quitó del test una línea de copyright atribuida a upstream y añadió las filas `maxChunk` y `maxChunk+1` a `udelayChunked`.
- Aprobación del usuario: no hace falta (riesgo medio, sin dependencias, descargas, red real, push ni release).
