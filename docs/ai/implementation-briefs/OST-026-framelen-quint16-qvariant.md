# Brief de implementación — OST-026: longitud de trama por encima de 65535 y aviso de `QVariant::type()`

- **Plan:** Ostinato Next Plan Maestro, "Mejoras pendientes", puntos D36 y D37 (pequeños; van juntos).
- **Riesgo (§34.7):** bajo. Revisado desde medio: con la propuesta del plan, drone rechazaba streams; ahora no rechaza nada. Solo cambia el valor que leen tres accessors cuando el campo del proto pasa de 65535, y el texto de un aviso.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `fd1b8cf`.

## Objetivo
1. Una longitud de trama de más de 65535 en el proto se lee como 65535, no como sus 16 bits bajos.
2. El build de GCC deja de avisar de `QVariant::type()` en `common/streambase.cpp`.

## Comportamiento actual (evidencia del scout, verificada por Opus)
- `common/protocol.proto:60-62`: `frame_len`, `frame_len_min` y `frame_len_max` son `uint32`.
- `common/streambase.h:97-104` y `common/streambase.cpp:218-300`: `frameLen()`, `frameLenMin()` y `frameLenMax()` devuelven `quint16`. En modo Fixed, `pktLen = mCore->frame_len()` (`:226`) y el `return pktLen` (`:272`) se queda con los 16 bits bajos. `frameLenMin()` (`:283`) y `frameLenMax()` (`:294`) devuelven el campo truncado. Ejemplos: 70000 da 4464, 65536 da 0 y 65636 da 100.
- `common/streambase.cpp:576-622` (`frameValue()`): `pktLen = frameLen(i) - 4`; si `pktLen <= 0` devuelve 0 (drone omite el paquete en silencio, `server/abstractport.cpp:362` y `:789`); si no, `maxSize = qMin(pktLen, bufMaxSize)`. El buffer de drone es `kMaxPktSize = 16384` (`server/abstractport.h:178`), así que de 16385 a 65535 ya sale un paquete de 16384 bytes, sin error.
- Quién crea esas longitudes:
  - `common/pcapfileformat.cpp:515`: `set_frame_len(pktHdr.inclLen + 4)`, con `inclLen <= kMaxImportSnapLen = 262144` (`common/pcapfileformat.h:63`, `:660`). Una captura con paquetes grandes (GRO o TSO) da streams de más de 65535;
  - otro cliente por RPC: `server/myservice.cpp:389` copia el stream con `protoDataCopyFrom()` (`common/streambase.cpp:96`, `mCore->CopyFrom`) sin mirar las longitudes;
  - un archivo de sesión o de streams.

  El diálogo del stream ya limita a 64..16384 (`client/streamconfigdialog.cpp:323-325` y `checkFrameLengthInput()`, OST-025).
- `common/streambase.cpp:678` (`protocolFieldReplace()`):
  - el código es `qWarning("Unknown find/replace type %d", findValue.type());`, y GCC avisa de que `QVariant::type()` está obsoleto;
  - a esa línea solo se llega si `fieldBitSize` no es ≤ 64 ni 128 (`:669-676`), así que el tipo del `QVariant` no dice por qué falló; el tamaño sí;
  - no hay ningún otro uso de `QVariant::type()` en `common/`, `client/`, `server/`, `rpc/` ni `tests/` (scout, punto 2);
  - los llamadores son `client/streamswidget.cpp:341` y `:361`.

## Por qué no se rechaza en drone (la propuesta del plan para D37)
- La importación PCAP crea esas longitudes a propósito. Rechazarlas haría fallar el Apply de esas capturas, que hoy se envían cortadas a 16384 bytes.
- Drone ya corta en silencio todo lo que pasa de 16384. Saturar a 65535 hace que un valor de más de 65535 se comporte igual que uno de 16385 a 65535, en lugar de dar una longitud arbitraria y más corta.
- Que drone corte en silencio a 16384 bytes queda como punto nuevo del plan (D38), fuera de esta tarea.

## Comportamiento deseado
### D37, `common/streambase.cpp`
- Un helper local, en un espacio de nombres anónimo o `static`, convierte el `uint32` del proto a `quint16` saturando: un valor > 65535 da 65535 (`std::numeric_limits<quint16>::max()`).
- Lo usan:
  - la rama Fixed de `frameLen()`;
  - `frameLenMin()`;
  - `frameLenMax()`.
- Los modos Increment, Decrement y Random usan `frameLenMin()` y `frameLenMax()`, así que quedan cubiertos sin más cambios.
- No cambian los tipos de la API (`quint16`) ni los setters.

### D36, `common/streambase.cpp:678`
- El aviso dice el tamaño, que es la causa: `qWarning("Unknown find/replace field size %d bits", fieldBitSize);`.
- Ya no se llama a `QVariant::type()`.

## Alcance permitido
- `common/streambase.cpp`
- `tests/tst_framelen.cpp`
- Este brief: solo la sección "Informe del implementer", que se añade al final.

## Fuera de alcance
- Que drone valide o rechace streams (`server/myservice.cpp`).
- Los tipos de `frameLen()`, `frameLenMin()`, `frameLenMax()`, `frameLenAvg()` y de los setters.
- La importación PCAP y PDML, `preflightCheck()`, el diálogo del stream y el resto de la GUI.
- Avisar de que drone corta a 16384 bytes (D38).
- `tests/CMakeLists.txt`: `tst_framelen` ya enlaza `ostproto` y `ostversion`.

## Interfaces y compatibilidad
- **C++/Qt/API:** sin cambios de firma.
- **Protobuf:** sin cambios. El valor del proto no se toca: solo se satura al leerlo.
- **Sesiones y PCAP:** un stream importado de más de 65535 bytes se envía como hoy uno de 16385 a 65535: cortado a 16384 bytes. El diálogo lo muestra como 65535 (antes, los 16 bits bajos), y OK lo rechaza hasta que se corrija (OST-025). La exportación a PCAP (`common/pcapfileformat.cpp:737`, `origLen = s.frameLen() - 4`) escribe 65531 en lugar de los 16 bits bajos menos 4.
- **Windows y Linux:** el mismo código.
- **Compatibilidad hacia atrás:** solo cambia para valores > 65535, que hoy dan una longitud sin sentido.

## Dependencias y licencia
- Ninguna dependencia nueva. No hace falta aprobación.

## Tests
- **Unitarios, en `tests/tst_framelen.cpp`, con los campos fijados mediante un `OstProto::Stream` y `StreamBase::protoDataCopyFrom()`, porque los setters toman `quint16`:**
  - `lengthAboveQuint16Saturates` (tabla):
    - Fixed `frame_len` 70000 da `frameLen() == 65535`;
    - Fixed 65536 da 65535;
    - Fixed 65535 da 65535;
    - Fixed 16384 da 16384;
    - `frame_len_min` 65536 y `frame_len_max` 70000 dan `frameLenMin() == frameLenMax() == 65535`.
  - `rangeAboveQuint16StaysInRange` (tabla con Increment, Decrement y Random): mínimo 65530 y máximo 70000; para `i` de 0 a 19, `frameLen(i)` está en [65530, 65535]. Hoy el máximo se lee como 4464, el mínimo queda por encima y todas valen 65530; el test debe fallar antes del cambio en al menos una fila. Si alguna fila pasa ya antes, el informe lo dice.
  - `frameValueOfLongFrameFillsBuffer`:
    - Fixed `frame_len` 70000 da `frameValue(buf, 16384, 0) == 16384`; hoy da 4460;
    - Fixed 20000 da 16384, como regresión;
    - Fixed 65536 da 16384; hoy da 0.
  - `frameLenAvgAboveQuint16`: Random con mínimo 70000 y máximo 80000 da `frameLenAvg() == 65535`.
  - `unknownFindReplaceSizeWarns`:
    - `QTest::ignoreMessage(QtWarningMsg, "Unknown find/replace field size 96 bits")`;
    - `QCOMPARE(stream.protocolFieldReplace(0, 0, 96, QVariant(), QVariant(), QVariant(), QVariant()), 0)`;
    - debe fallar antes del cambio porque el mensaje no coincide.
- **Regresión:** los demás casos de `tst_framelen` y el resto de `ctest` siguen en verde.
- **Windows:** `cmake --build --preset msvc-release` sin avisos nuevos, y `ctest --preset msvc-release`.
- **Linux (WSL):**
  - primero `touch common/streambase.cpp tests/tst_framelen.cpp`;
  - después `cmake --build --preset linux-release` y `ctest --preset linux-release`;
  - `grep -n warning` del log del build no da ya `streambase.cpp:678`.
- **Fixtures:** nada de red ni de archivos externos.

## Criterios de aceptación
- [ ] Los tests nuevos fallan antes del cambio, y el informe copia la salida roja real. Si alguno no falla, el informe dice cuál y por qué.
- [ ] Con el cambio, `tst_framelen` pasa entero.
- [ ] `ctest` en verde en Windows y en WSL.
- [ ] El build de Windows no da ningún aviso nuevo, y el de WSL ya no avisa de `QVariant::type()`.
- [ ] Solo cambian `common/streambase.cpp`, `tests/tst_framelen.cpp` y la sección del informe en este brief.
- [ ] El informe trae los comandos exactos y sus resultados reales.

## Riesgos y rollback
- **Riesgo:** un llamador que contara con la truncación. No hay ninguno: todos usan la longitud como tamaño o para mostrarla (scout, punto 1).
- **Rollback:** `git revert` del commit de la tarea.

## Aprobaciones
- Revisión de Opus: PASS en una ronda (ver "Revisión de Opus").
- Aprobación del usuario: no hace falta, porque el riesgo es bajo. El usuario pidió la tarea: "Si continua con OST-026".

## Informe del implementer

### Archivos cambiados
- `common/streambase.cpp`: helper `static quint16 saturateToQuint16(quint32)` (con `<limits>`), usado en la rama Fixed de `frameLen()`, en `frameLenMin()` y en `frameLenMax()`; el aviso de `protocolFieldReplace()` pasa a `"Unknown find/replace field size %d bits"` con `fieldBitSize` (ya no se llama a `QVariant::type()`).
- `tests/tst_framelen.cpp`: 5 tests nuevos (con sus tablas) y el helper `setLengths()`, que fija los campos uint32 mediante `OstProto::Stream` y `protoDataCopyFrom()`.
- Este brief: esta sección.

### Decisiones
- Nombre del helper: `saturateToQuint16`, `static` en `streambase.cpp`.
- `protoDataCopyFrom()` con un `OstProto::Stream` sin protocolos deja la lista de protocolos vacía, así que `frameValue()` rellena con ceros hasta `maxSize`.
- `rangeAboveQuint16StaysInRange` reutiliza la tabla de `minOneAboveMaxDoesNotDivide_data()` (increment, decrement, random).

### Tests añadidos
`lengthAboveQuint16Saturates` (5 filas), `rangeAboveQuint16StaysInRange` (3 filas), `frameValueOfLongFrameFillsBuffer` (3 filas), `frameLenAvgAboveQuint16`, `unknownFindReplaceSizeWarns`.

### Rojo (antes del cambio en streambase.cpp)
Comandos: `cmake --build --preset msvc-release` (sin avisos ni errores) y `ctest --preset msvc-release -R tst_framelen` (dio `Failed`); el detalle sale de `tst_framelen.exe -o red.txt,txt`. Salida real:
```
FAIL!  : TestFrameLen::lengthAboveQuint16Saturates(fixed 70000)  Actual (stream.frameLen(0)): 4464   Expected (expLen): 65535
FAIL!  : TestFrameLen::lengthAboveQuint16Saturates(fixed 65536)  Actual: 0   Expected: 65535
FAIL!  : TestFrameLen::lengthAboveQuint16Saturates(min and max above)  Actual (stream.frameLenMin()): 0   Expected (expMin): 65535
FAIL!  : TestFrameLen::frameValueOfLongFrameFillsBuffer(70000)  Actual: 4460   Expected: 16384
FAIL!  : TestFrameLen::frameValueOfLongFrameFillsBuffer(65536)  Actual: 0   Expected: 16384
FAIL!  : TestFrameLen::frameLenAvgAboveQuint16()  Actual (stream.frameLenAvg()): 9464   Expected: 65535
FAIL!  : TestFrameLen::unknownFindReplaceSizeWarns() Not all expected messages were received
Totals: 33 passed, 7 failed, 0 skipped, 0 blacklisted
```
Filas que ya pasaban antes: las 3 de `rangeAboveQuint16StaysInRange` (increment, decrement, random). Motivo: el máximo se leía como 4464, el rango salía <= 0 y todas las longitudes valían el mínimo 65530, que está dentro de [65530, 65535]; el test no detecta el bug previo, solo protege que el rango no se salga. También pasaban `lengthAboveQuint16Saturates` (fixed 65535 y fixed 16384) y `frameValueOfLongFrameFillsBuffer(20000)` (regresión, como indica el brief).

### Verde (después del cambio)
- Windows: `cmake --build --preset msvc-release`: exit 0, sin líneas `warning|error|FAILED`. `ctest --preset msvc-release -R tst_framelen`: Passed. `ctest --preset msvc-release`: 100% tests passed, 0 tests failed out of 30.
- WSL: `touch common/streambase.cpp tests/tst_framelen.cpp`, `cmake --build --preset linux-release`: build=0; `grep -n warning out/ost026-build-linux.txt`: sin salida (ya no aparece el aviso de `streambase.cpp:678`); `ctest --preset linux-release`: 100% tests passed, 0 tests failed out of 30.

### No se ejecutó
- Nada del brief quedó sin ejecutar. No se arrancó `ostinato.exe` ni `drone.exe`; no se hizo ninguna operación git que cambie estado.

### Riesgos y limitaciones
- El diálogo y la exportación PCAP pasan a ver 65535 (y 65531 al exportar) en streams importados de más de 65535, como dice el brief.
- Los tests cubren los accessors, no la importación PCAP real.

## Revisión de Opus

**Veredicto: PASS en una ronda.**

### Diff
- El diff real se limita a `common/streambase.cpp` (+12/−3) y `tests/tst_framelen.cpp`, más este brief. `git diff --check` está limpio.
- `saturateToQuint16()` se usa en los tres puntos que pide el brief. La API, los setters y el proto no cambian.
- Inc, Dec y Random quedan cubiertos a través de `frameLenMin()` y `frameLenMax()`.
- El aviso nuevo imprime `fieldBitSize`, la causa real de llegar a esa línea (`:678` antes, `:687` ahora).

### Salidas reales de Opus, con los dos archivos recompilados
Antes de cada build, Opus tocó los dos archivos con `LastWriteTime` en Windows y con `touch` en WSL.
- **Windows:**
  - `cmake --build --preset msvc-release`: recompila `streambase.cpp.obj` y `tst_framelen.cpp.obj`, `build exit=0`, sin `warning` ni `error`;
  - `ctest --preset msvc-release`: `100% tests passed, 0 tests failed out of 30`;
  - `tst_framelen.exe` a mano: `Totals: 40 passed, 0 failed`, con las 13 filas nuevas en `PASS`.
- **WSL:**
  - `cmake --build --preset linux-release`: `build=0`, recompila `streambase.cpp.o` y `tst_framelen.cpp.o`;
  - `grep -n warning` sin salida: ya no sale el aviso de `QVariant::type()` (D36);
  - `ctest --preset linux-release`: `100% tests passed, 0 tests failed out of 30`.
- **Rojo:** la salida del informe es coherente con el código anterior. 70000 & 0xFFFF = 4464, y `frameValue()` da 4464 − 4 = 4460. La media 9464 sale de (70000 & 0xFFFF + 80000 & 0xFFFF) / 2 = (4464 + 14464) / 2.

### `qt-cpp-review`
- El linter, sobre los dos archivos, solo marca una línea nueva: **HDR-3** en `common/streambase.cpp:38`, por `std::numeric_limits<quint16>::max()` sin paréntesis. Solo fallaría al compilar si esa unidad incluyera algún día `windows.h` sin `NOMINMAX`; hoy MSVC compila. Queda como nit.
- Lo demás que marca (DEP-4 y DEP-7 en `:135`, `:160`, `:511-614`; TRN-3 en `:837`) son líneas de upstream que no tocó la tarea.
- Revisión manual:
  - `qMin<quint32>` sigue el estilo del archivo;
  - `QTest::addColumn<quint16>` es válido;
  - `setLengths()` fija los campos `uint32` por el proto, el único camino posible, porque los setters toman `quint16`.

### `security-review`
- La longitud que llega de otro cliente por RPC, o de un archivo, ya no se trunca a una longitud arbitraria (70000 daba 4464; 65536 daba 0 y el paquete se omitía).
- No hay superficie nueva: los límites del buffer no cambian (`frameValue()` sigue cortando a `bufMaxSize`).

### Nits y riesgos abiertos
- **Nit:** HDR-3, ya explicado.
- **Nit:** `rangeAboveQuint16StaysInRange` ya pasaba antes del cambio, como dice el informe. La saturación del máximo la prueba la fila "min and max above".
- **D38 (nuevo):** drone sigue cortando en silencio a 16384 bytes cualquier longitud mayor (`kMaxPktSize`, `server/abstractport.h:178`), y las tasas se calculan con la longitud configurada, no con la enviada.
