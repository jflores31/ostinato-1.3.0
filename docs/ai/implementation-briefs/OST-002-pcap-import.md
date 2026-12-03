# Brief de implementación — OST-002: importador PCAP robusto

- **Plan:** Ostinato Next Plan Maestro, Fase 1, Tarea 2 (§28 F-01, F-03, F-04, F-05).
- **Riesgo (§34.7):** medio. Es un parser de archivos externos y cambia cómo falla la importación; no toca dependencias, red ni release.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `9aae9ea`.

## Objetivo
Que un PCAP truncado o corrupto haga fallar la importación con un mensaje claro, sin lecturas fuera del buffer, sin reservas de hasta 4 GiB y sin tasas absurdas. Los archivos válidos deben importarse exactamente igual que hoy.

## Comportamiento actual (evidencia del scout, verificada por Opus)
Todo en `common/pcapfileformat.cpp`:
- **`:235`:** `pktBuf.resize(fileHdr.snapLen)`, sin cota. `snapLen` es `quint32`, así que puede pedir hasta 4 GiB.
- **`readPacket` (`:617-642`):**
  - no comprueba `fd_.status()` (los TODO de `:621` y `:629`);
  - redimensiona a `inclLen` sin cota (`:632-633`);
  - `len` es `quint32` frente al `int` que devuelve `readRawData`, de modo que un -1 da 0xFFFFFFFF;
  - el `Q_ASSERT(len == inclLen)` de `:638` desaparece en Release;
  - siempre devuelve `true`.
- **`open()`, bucle directo (`:480-520`):**
  - añade el stream antes de leer el paquete;
  - ignora el retorno de `readPacket` (`:489`);
  - `Q_ASSERT(inclLen <= snapLen)` en `:492`;
  - `hexDump->set_content(pktBuf.data(), pktHdr.inclLen)` en `:494` lee más allá del buffer si la lectura fue corta.
- **Tasa (`:506-512`):** `quint64 delta = xsec - lastXsec`. Con timestamps decrecientes la resta da la vuelta y fija `packets_per_sec` ≈ 5e-14. El stream N-1 recibe la tasa del intervalo N-1→N por la copia de `:514-515`.
- **Cabecera global:**
  - el magic se lee en `:162` y los campos en `:217-222`, sin comprobar el estado;
  - un archivo de menos de 24 bytes acaba en "PCAP version 0.0";
  - la etiqueta `_err_truncated` ("%1 is too short") está desactivada con `#if 0`.
- **`fd_` es un miembro (`pcapfileformat.h:82`)** de la instancia global `pcapFileFormat` (`:43`), que se reutiliza en cada importación. Un `QDataStream` mantiene `ReadPastEnd` hasta `resetStatus()`.
- **Linktype:** solo DLT 1. Con DLT 105, `open()` ya devuelve false con "...non-ethernet encapsulation (105)..." (`:229-233`, `:536-540`).
- **Opciones:** `importOptions_` es privado. `ViaPdml=true` y `DoDiff=true` por defecto (`:79-80`), y solo `openOptionsDialog()` los cambia. La ruta directa (`ViaPdml=false`) no se puede probar sin un setter.
- **`PdmlReader`** (`common/pdmlreader.cpp:237`) llama a `readPacket(pktHdr, pktBuf_)` e ignora el retorno.
- **No hay ningún test** del importador.

## Comportamiento deseado
1. **`common/pcapfileformat.h`:** en la parte pública de `PcapFileFormat`:
   - `static const quint32 kMaxImportSnapLen = 262144;`, con un comentario: es el tamaño máximo de paquete aceptado al importar y el límite del buffer reservado a partir del `snapLen`; es el snaplen estándar máximo, como en Wireshark;
   - `void setImportOptions(const QVariantMap &options);`, que sustituye `importOptions_` (claves `ViaPdml` y `DoDiff`, las mismas que fija `openOptionsDialog()`). Además de los tests, lo necesitará la CLI sin GUI de la Fase 3.
2. **`common/pcapfileformat.h`, `readPacket`:** la firma pasa a `bool readPacket(PcapPacketHeader &pktHdr, QByteArray &pktBuf, QString *error = nullptr);`. `PdmlReader` sigue compilando sin cambios.
3. **`readPacket`** en `common/pcapfileformat.cpp`:
   - Lee los 4 campos de la cabecera. Si `fd_.status() != QDataStream::Ok`, el error es "Truncated packet header" y devuelve false.
   - Si `inclLen > kMaxImportSnapLen`, el error es "Captured length %1 exceeds the maximum of %2 bytes" y devuelve false, sin redimensionar nada.
   - Redimensiona si hace falta y lee con `int len = fd_.readRawData(...)`. Si `len != int(inclLen)`:
     - `pktBuf.resize(qMax(len, 0))`, para que el buffer nunca sea mayor que lo leído;
     - error "Truncated packet data (%1 of %2 bytes)";
     - devuelve false.
   - En el caso correcto, `pktBuf.resize(len)` y devuelve true.
   - Se quita el `Q_ASSERT` de `:638`. `error` puede ser `nullptr`.
4. **`open()`:**
   - **a.** Justo después de la etiqueta `_retry:` (antes de `fd_ >> magic`), `fd_.resetStatus();`.
   - **b.** Tras leer el magic, y tras leer los 6 campos de la cabecera global, si `fd_.status() != QDataStream::Ok` va a `_err_truncated`, que se reactiva ("%1 is too short").
   - **c.** `pktBuf.resize(qMin(fileHdr.snapLen, kMaxImportSnapLen))`.
   - **d.** En el bucle directo:
     - leer el paquete **antes** de `streams.add_stream()`; si `readPacket` devuelve false, error `"%1: packet %2: %3"` (nombre del archivo con `QFileInfo(fileName).fileName()`, `pktCount` y el texto de `readPacket`) y salir con `isOk = false`;
     - después, si `fileHdr.snapLen != 0 && inclLen > fileHdr.snapLen`, error `"%1: packet %2: captured length %3 exceeds the snapshot length %4"` y salir con false. Así se sustituye el `Q_ASSERT` de `:492`. Un `snapLen` 0 no limita por sí solo: solo cuenta `kMaxImportSnapLen`.
   - **e.** Tasa con signo:
     - `const qint64 kXsecsInSec = nsecResolution ? 1000000000 : 1000000;`
     - `qint64 xsec = qint64(pktHdr.tsSec) * kXsecsInSec + pktHdr.tsUsec;`
     - `lastXsec` pasa a `qint64`;
     - `qint64 delta = xsec - lastXsec;`
     - `packets_per_sec` solo se fija si `pktCount != 1 && delta > 0`.

     La copia a `prevStream` no cambia.
   - **f.** `frame_len = inclLen + 4` no cambia.
   - **g.** Los locales nuevos se declaran al principio de `open()`, junto a los demás: hay `goto` que no pueden saltarse inicializaciones (MSVC C2362).
5. **Mensajes** en inglés con `tr()` y el estilo de las etiquetas `_err_*` existentes (`error = QString(tr(...)).arg(...)`).

## Alcance permitido
- `common/pcapfileformat.h`
- `common/pcapfileformat.cpp`
- `tests/tst_pcapimport.cpp` (nuevo)
- `tests/CMakeLists.txt` (registro del test)

## Fuera de alcance
- `common/pdmlreader.cpp`: sigue ignorando el retorno de `readPacket`. Es un riesgo residual que resuelve OST-111 (interfaz `PacketSource`).
- `QProcess` (gzip, TShark, diff) y `convertToStandardPcap`.
- `save()` y `isMyFileFormat()`.
- Los `error = ...` que sobrescriben mensajes anteriores (`:206`).
- La ruta PDML y el diálogo de opciones.
- Cualquier otro archivo.

## Interfaces y compatibilidad
- **C++/Qt/API:**
  - `readPacket` gana un parámetro opcional;
  - `PcapFileFormat` gana `kMaxImportSnapLen` y `setImportOptions()`;
  - los llamadores actuales no cambian.
- **Protobuf:** sin cambios de esquema. Ante un timestamp decreciente, `packets_per_sec` queda sin fijar (valor por defecto 1).
- **Sesiones y PCAP:** los PCAP válidos dan los mismos streams. Ahora fallan con mensaje los archivos con paquete o cabecera truncados, con `inclLen > snapLen` (si `snapLen` no es 0) o con `inclLen` > 256 KiB. Antes se importaban con datos basura o lecturas fuera de límites.
- **Windows y Linux:** código portable (Qt y C++17); sin nada específico de MSVC.

## Dependencias y licencia
Ninguna nueva.

## Tests: `tests/tst_pcapimport.cpp` (Qt Test)
**Formato:** como los tests existentes, con un comentario inicial que describe qué cubre (sin cabecera GPL, igual que `tests/tst_streamrandom.cpp`), clase `TestPcapImport`, `QTEST_GUILESS_MAIN` y `#include "tst_pcapimport.moc"` si hace falta.

**Fixtures:** se generan en un `QTemporaryDir` con un helper que escribe la cabecera global (magic, versión 2.4, `thisZone` 0, `sigfigs` 0, `snapLen`, `network`) y los registros (`tsSec`, `tsUsec`, `inclLen`, `origLen`, bytes), con `QDataStream` en el orden de bytes indicado. Cada test usa su propio `PcapFileFormat fmt;` con `fmt.setImportOptions({{"ViaPdml", false}, {"DoDiff", false}})`. Si `open()` necesita `OstProtocolManager`, se inicializa en `initTestCase()` como en `tests/tst_streamrandom.cpp:23`.

**Casos.** Los nombres son exactos; el texto de error se comprueba con `QVERIFY2(error.contains(...), qPrintable(error))`:
1. **`validLittleEndianUsec`:**
   - magic µs, little endian, `snapLen` 65535, DLT 1;
   - 2 paquetes de 60 y 70 bytes con ts 1.000000 y 1.001000;
   - `open` devuelve true;
   - `stream_size() == 2`;
   - `frame_len` 64 y 74;
   - el `content` del hexDump es igual a los bytes escritos;
   - `stream(0).control().packets_per_sec() == 1000.0`.
2. **`validBigEndianNsec`:**
   - magic ns, big endian;
   - 2 paquetes con ts 1.000000000 y 1.000500000;
   - true;
   - `stream(0).control().packets_per_sec() == 2000.0`;
   - `frame_len` correcto.
3. **`truncatedFileHeader`:** un archivo de 10 bytes (magic µs más 6 bytes); false; el error contiene "too short".
4. **`truncatedPacketHeader`:** cabecera global válida más 8 bytes de un registro; false; el error contiene "Truncated packet header".
5. **`truncatedPacketData`:** un registro con `inclLen` 100 y solo 40 bytes de datos; false; el error contiene "Truncated packet data".
6. **`inclLenAboveSnapLen`:** `snapLen` 64 y un paquete con `inclLen` 100 (datos completos); false; el error contiene "snapshot length".
7. **`hugeSnapLen`:** `snapLen` 0xFFFFFFFF y un paquete de 60 bytes; true; `frame_len` 64.
8. **`packetAboveMaxImportSnapLen`:** `snapLen` 0xFFFFFFFF y un registro con `inclLen` = `PcapFileFormat::kMaxImportSnapLen + 1` (no hace falta escribir los datos); false; el error contiene "maximum".
9. **`decreasingTimestamps`:**
   - 3 paquetes con ts 10.000000, 5.000000 y 5.000500;
   - true;
   - `!stream(0).control().has_packets_per_sec()`;
   - `stream(1).control().packets_per_sec() == 2000.0`.
10. **`unsupportedLinktype`:** DLT 105; false; el error contiene "105". Fija el comportamiento actual.
11. **`reopenAfterTruncatedFile`:** con la misma instancia `fmt`, primero el archivo del caso 5 (false) y después el del caso 1 (true, 2 streams). Cubre el `resetStatus()` del punto 4a.

**Registro en `tests/CMakeLists.txt`**, después de `tst_streamrandom`:
```cmake
ost_add_test(tst_pcapimport
    SOURCES linkstubs.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/common
    LIBS ostprotogui ostproto ostversion Qt6::Widgets)
```
Ajusta `SOURCES` y `LIBS` solo si el enlace lo exige, y explícalo en el informe.

**TDD:**
1. Escribir el test, compilarlo y ejecutarlo contra el código actual (solo con el setter añadido, que el test necesita para compilar). Copiar en el informe qué casos fallan. Se espera que fallen al menos 3, 4, 5, 6, 8 y 9, o que el test se cuelgue o caiga, cosa que también hay que anotar.
2. Implementar.
3. Volver a ejecutar.

## Criterios de aceptación
- [ ] Los 11 casos de `tst_pcapimport` pasan.
- [ ] `ctest --preset msvc-release --timeout 60` en verde: 14 tests.
- [ ] Sin avisos nuevos del compilador. La línea base tiene 5 avisos únicos: `client/streamconfigdialog.cpp(857)`, `common/nativefileformat.cpp(497)` y `(531)`, `server/portmanager.cpp(40)` y `(42)`.
- [ ] Solo se modificaron los 4 archivos del alcance.
- [ ] El informe incluye la salida de la ejecución en rojo (antes) y en verde (después).

## Riesgos y rollback
- **Riesgo:** algún PCAP real con `inclLen > snapLen` y `snapLen` distinto de 0 que antes se importaba y ahora falla. Es aceptable según el plan (§28); el mensaje lo explica.
- **Riesgo:** el enlace de `ostprotogui` en el test puede arrastrar símbolos del cliente. Si pasa, documentarlo y usar el mínimo de `SOURCES`.
- **Rollback:** `git checkout -- common/pcapfileformat.h common/pcapfileformat.cpp tests/CMakeLists.txt` y borrar `tests/tst_pcapimport.cpp`.

## Aprobaciones
- Revisión de Opus: aprobada.
- Aprobación del usuario: no hace falta (riesgo medio, sin dependencias, red ni release; plan aprobado el 2026-12-02).

## Ronda 2: corrección tras la revisión de Opus (FAIL)
La ronda 1 pasa build y ctest (14/14), y `qt-cpp-review` no da hallazgos por encima de 80. Pero la revisión confirma en el código un fallo de 78 y pide cubrir dos ramas sin test. Esta ronda solo corrige eso; no rehagas lo demás.

**Cambio de alcance:** `save()` entra en el alcance, para una sola línea (punto 1). Lo demás de "Fuera de alcance" sigue igual; `pdmlreader.cpp` sigue fuera y es de OST-111.

1. **`save()` tras una importación fallida** (`common/pcapfileformat.cpp:698`).
   - El problema: `fd_` es miembro y la instancia global `pcapFileFormat` se reutiliza. Una importación fallida deja `fd_` en `ReadPastEnd`. `save()` llama a `fd_.setDevice(&file)`, que no limpia el estado, y con el estado distinto de `Ok` `QDataStream` no escribe nada. Resultado: `save()` devuelve true y deja un archivo vacío.
   - Corrección: `fd_.resetStatus();` justo después de `fd_.setDevice(&file);` en `save()`, con un comentario corto que explique por qué.
2. **Comentarios.**
   - En `readPacket`, el comentario `// XXX: should never be required, but we play safe` ya no es cierto: `readPacket` deja el buffer en `inclLen`, así que crece siempre que un paquete es mayor que el anterior. Sustitúyelo por uno que diga eso y que `inclLen` ya está limitado a `kMaxImportSnapLen`.
   - En `pcapfileformat.h`, sobre `setImportOptions`, una línea: `open()` lee las opciones en el hilo de trabajo, así que solo se llama con el hilo parado (antes de `openAsync()`).
3. **Tests nuevos en `tests/tst_pcapimport.cpp`**, con los mismos helpers y estilo (los 11 existentes no cambian):
   - **`saveAfterFailedImport`:**
     - con la misma instancia `fmt`, importa el archivo bueno del caso 1 (true, 2 streams) a `good`;
     - importa el truncado del caso 5 (false);
     - `fmt.save(good, out, error)` devuelve true;
     - con un `PcapFileFormat` nuevo, importa `out`: true, `stream_size() == 2`, `frame_len` 64 y 74, y el `content` de cada stream es igual a los bytes originales.

     Debe fallar en rojo **antes** del punto 1. Si el `content` no coincide por una razón ajena a este fallo (relleno del hexDump, por ejemplo), no debilites la aserción: anótalo en el informe con la salida real.
   - **`zeroSnapLen`:** `snapLen` 0 y 2 paquetes válidos de 60 y 70 bytes; true, 2 streams, `frame_len` 64 y 74. Fija la rama `snapLen != 0`; puede pasar a la primera, y entonces lo dices.
   - **`truncatedMagic`:** un archivo de 2 bytes que no sean el magic de gzip (`0xa1 0xb2`, por ejemplo); false; el error contiene "too short". Fija la comprobación de estado tras leer el magic.

**TDD:** primero los tests (rojo, copia la salida), después los puntos 1 y 2, y verde.

**Aceptación de la ronda 2:**
- [ ] Los 14 casos de `tst_pcapimport` pasan.
- [ ] `ctest --preset msvc-release --timeout 60` en verde: 14 tests.
- [ ] Sin avisos nuevos del compilador (la misma línea base de 5).
- [ ] Solo cambian `common/pcapfileformat.h`, `common/pcapfileformat.cpp` y `tests/tst_pcapimport.cpp`.
- [ ] El informe incluye la salida en rojo y en verde.
