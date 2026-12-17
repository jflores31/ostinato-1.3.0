# Brief de implementación — OST-113: comparación interna en lugar del awk y el diff de DoDiff

- **Plan:** `docs/superpowers/plans/2026-12-10-ostinato-next-fase2b-rust-preferred.md`, tarea OST-113.
- **Riesgo (§34.7):** medio. Cambia lo que hace "Do a diff after import" (activa por defecto con Intelligent Import) y quita dos campos de Preferences; sin dependencias nuevas.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase2b`, rama `worktree-next-fase2b`, base `036ab0d` (OST-112 y M7 hechos).

## Objetivo

DoDiff compara dentro de Ostinato, paquete a paquete, los bytes capturados de la captura con los de los streams importados, sin lanzar tshark, awk ni diff. awk y diff desaparecen de `OstProtoLib`, de Preferences y de los settings. Las cinco configuraciones de ctest pasan 42 de 42.

## Comportamiento actual (evidencia del scout y de Opus)

- `common/pcapfileformat.cpp:249-431`, `diffWithOriginal(fileName, streams, error)`:
  - pasa el original por `tshark -P -x` y awk (`kAwkFilter`, `:267-273`, solo quita los tiempos de la línea de resumen);
  - guarda los streams con `save()` en un temporal, que pasa también por tshark y awk;
  - compara los dos textos con `diff -u`.
  - En la práctica compara el número de paquetes y los bytes capturados de cada uno.
  - Si hay diferencias añade a `error` el texto de `:424` ("There is a diff between the original and imported streams. See details to review the diff." y el enlace "possible reasons"), `"\n\n\n\n"` y la salida de diff.
  - Si awk o diff no arrancan deja "Unable to start awk/diff. Check path in Preferences." (`:307`, `:368`, `:410`). Es el aviso que dio la prueba de OST-112 en la app real en un PC sin awk.
- Llamadas: `openPdmlWithRust()` `:484-485` y la ruta antigua `:757-758`, las dos con `fileName` (el original) y solo si `DoDiff`; el valor de retorno se ignora. tshark disecciona `fileName` en las dos.
- `save()` (`:948-1039`):
  - por stream, `StreamBase s; s.setId(i); s.protoDataCopyFrom(...)`;
  - `frameValue(pktBuf, kMaxSnapLen, 0)` y `inclLen = frameProtocolLength(0)`, cortado a `snapLen` (65535);
  - `origLen = frameLen() - 4`.
- `PacketSource` (`common/capture/packetsource.h:32-41`): `bool next(QByteArray &data)` y `QString error()`. `RustPacketSource::open(fileName, OpenOptions, error)` (`:51-52`).
- `LegacyPacketSource` (`pcapfileformat.cpp:53-68`): `next()` devuelve siempre `true`, a propósito (comportamiento de 1.3.0 en `PdmlReader`). No marca el final, así que no sirve para comparar.
- `OstProtoLib::setExternalApplicationPaths(tshark, gzip, diff, awk)` (`common/ostprotolib.h:27-28`, `.cpp:28-35`). `diffPath()` y `awkPath()` solo se usan en `pcapfileformat.cpp:302`, `:363` y `:398`. Hay 11 llamadas:
  - `client/main.cpp:117-121` y `client/preferences.cpp:98-102`;
  - `tests/captureimporttool.cpp:150-153` y `tests/tst_capturecorpus.cpp:149-150`;
  - `tests/tst_captureimport.cpp:510`, `:527`, `:548` y `:566`;
  - `tests/tst_pdmlimport.cpp:180`, `:241`, `:324`, `:354` y `:384`.
- Preferences:
  - `client/preferences.ui`: filas 3 (diff, `:102-125`) y 4 (awk, `:126-149`); tab stops `:199-202`. La etiqueta "'gzip' Path" (`label_5`) tiene de buddy `diffPathEdit` (`:84`), un error de 1.3.0.
  - `client/preferences.cpp`: carga en `:51-54`, guardado en `:95-96`, valores por defecto de Windows en `:31-33` y `:76-77`, slots en `:169-189`.
  - `client/preferences.h`: slots en `:43-44`.
  - `client/settings.h`: `kDiffPathKey`/`kAwkPathKey` y sus valores por defecto en `:59-75`.
- Ningún test usa hoy `DoDiff` true: no hay cobertura del diff.

## Comportamiento deseado

### `common/capture/framediff.{h,cpp}` (nuevos, en `ostprotogui`, junto a `streamlistdiff.*` en `common/CMakeLists.txt:262-265`)

```cpp
// The frame save() writes for a stream, before its snaplen cut:
// frameValue() of frame 0, frameProtocolLength(0) bytes long
QByteArray importedFrame(const OstProto::Stream &stream);

struct FrameDiff { int compared = 0; int differing = 0; QString details; };

// Packet by packet and in order, the captured bytes of original against
// importedFrame() of each stream
FrameDiff compareFrames(PacketSource &original,
                        const OstProto::StreamConfigList &imported);
```

- Mismo espacio de nombres y estilo que `streamlistdiff.h`; cabecera GPL del repo.
- **`compared`:** los pares comparados, el mínimo de los dos recuentos.
- **`differing`:** los pares distintos más los paquetes sin pareja de cualquiera de los dos lados. Así, un stream de menos también cuenta como diferencia.
- **`details`, una línea por par distinto, las 50 primeras:** `packet N: X bytes in the capture, Y imported, first difference at offset Z`.
  - N empieza en 1.
  - Si un frame es prefijo del otro, Z es la longitud del más corto.
- **Si los recuentos difieren, una línea más**, la última. Si sobran paquetes en la captura: `packet N and later: in the capture, not imported (C in the capture, I imported)`. Si sobran streams: `packet N and later: imported, not in the capture (...)`.
- **Cada línea, 300 caracteres como mucho.**
- **Si `original.next()` falla con `error()` no vacío** (no al final), `compareFrames` para ahí. El llamador ve el error en `original.error()`.

### `diffWithOriginal()`

- **Firma nueva:** `diffWithOriginal(const QString &bytesFile, const OstProto::StreamConfigList &streams, QString &error)`.
  - `emit status("Taking diff...")` y `emit target(0)`.
  - Abre un `RustPacketSource` sobre `bytesFile` con `OpenOptions()` y llama a `compareFrames()`.
- **Si abrir o leer falla:** añade `<p>The capture could not be read again for the diff: %1</p>\n` con el error de la fuente.
- **Si `differing > 0`:** añade el texto de hoy de `:424`, sin cambios (enlace incluido), seguido de `details`. El texto ya termina en `"\n\n\n\n"`.
- **Quedan fuera** el filtro de awk, los cuatro `QTemporaryFile` y los `QProcess`.
- **`openPdmlWithRust()`** le pasa `bytesFile`, la misma fuente que leyó `PdmlReader`.
- **La ruta antigua** le pasa el archivo que leyó su lector: `fileName`, o el temporal de gzip o de la conversión con tshark (`file2`) cuando lo usó.
  - Desviación del plan, que decía `LegacyPacketSource`: ese nunca marca el final, y cambiarlo alteraría `PdmlReader` en la ruta de 1.3.0.
  - La ruta antigua se retira en OST-115.

### `save()`

Escribe `importedFrame()` de cada stream, cortado a `snapLen` como hoy. El archivo resultante no cambia ni en un byte; lo comprueba el test `importedFrameMatchesSave`.

### awk y diff fuera

- **`OstProtoLib`:** `setExternalApplicationPaths(QString tsharkPath, QString gzipPath)`. Fuera `diffPath()`, `awkPath()` y sus estáticos. Fuera también el `// TODO` de `ostprotolib.cpp:27`, que ya no aplica.
- **Las 11 llamadas pasan a dos argumentos.**
- **`client/preferences.{ui,cpp,h}`:**
  - fuera las filas de diff y awk, sus botones, slots, cargas, guardados y valores por defecto;
  - las filas que siguen suben;
  - el buddy de `label_5` pasa a `gzipPathEdit`;
  - los tab stops quedan en orden visual.
- **`client/settings.h`:** fuera `kDiffPathKey`, `kAwkPathKey` y sus valores por defecto.
- **`client/main.cpp:117-121`:** dos argumentos.
- **Las claves `DiffPath` y `AwkPath` que el usuario ya tenga guardadas** (registro u `ostinato.ini`) no se borran: dejan de leerse.
- **`tests/corpusdump.h:88`:** fuera `{"awk", "tool-missing"}`, que ningún camino puede producir ya.

## Alcance permitido

- Crear: `common/capture/framediff.{h,cpp}` y `tests/tst_framediff.cpp`.
- Modificar:
  - `common/pcapfileformat.{h,cpp}`: `diffWithOriginal()`, sus dos llamadas, `save()` e includes;
  - `common/CMakeLists.txt`, `common/ostprotolib.{h,cpp}`;
  - `common/mac.cpp`: solo las cuatro escrituras de `protocolFrameValue()` (ver "Ampliación aprobada");
  - `client/preferences.{ui,cpp,h}`, `client/settings.h`, `client/main.cpp`;
  - `tests/CMakeLists.txt`, `tests/corpusdump.h`, `tests/tst_capturecorpus.cpp`, `tests/tst_captureimport.cpp`, `tests/tst_pdmlimport.cpp`, `tests/captureimporttool.cpp`.
- Documentos:
  - `docs/next/SECURITY_MODEL.md`: la fila "External processes" (`:34`), sin awk ni diff, con TShark solo para PDML y la conversión, y los números de línea al día;
  - `README.md`: en la viñeta de la importación PCAP (`:39`), una frase: "Do a diff after import" compara dentro de Ostinato, paquete a paquete, sin awk ni diff;
  - `CLAUDE.md`: solo si algo de lo que dice deja de ser cierto.

### Ampliación aprobada: escrituras sin alinear de `common/mac.cpp`

- **Motivo:** con los tests de DoDiff, `linux-asan` falla en `tst_pdmlimport` y `tst_capturecorpus`. UBSan para en `common/mac.cpp:387` con "store to misaligned address ... for type 'quint32'".
  - `MacProtocol::protocolFrameValue()` (`:385-388`) escribe con `*(quint32*)(p + 6) = ...` sobre un `QByteArray` de 12 bytes.
  - El error es de 1.3.0; ningún test construía antes el frame de un stream PDML con protocolo MAC.
  - Ningún otro archivo de `common/` tiene ese patrón.
- **Cambio:** las cuatro escrituras pasan a `qToBigEndian(valor, p + desplazamiento)`, la sobrecarga de `<QtEndian>` que escribe en un destino sin alinear. Los bytes que resultan no cambian. Nada más de `mac.cpp` se toca.
- **Aprobación del usuario:** «Sí, arregla mac.cpp».
- **Commit aparte**, antes del de OST-113: `fix: write the MAC addresses of a frame without unaligned stores`.

### Correcciones de la revisión de Opus

1. **`save()` usa un solo `StreamBase` por stream.** Hoy construye dos: el suyo y el de `importedFrame()`. Eso cuesta el doble y, con longitud aleatoria, `frameLen()` depende del objeto, así que `origLen` y el frame podían salir de objetos distintos.
   - Nueva sobrecarga `QByteArray importedFrame(const StreamBase &stream)` (en `framediff.h`, con `class StreamBase;` declarada antes).
   - `importedFrame(const OstProto::Stream &)` construye el suyo y llama a la sobrecarga.
   - `save()` pasa su `s`.
2. **`diffWithOriginal()` escapa el error de lectura** con `.toHtmlEscaped()` antes de meterlo en `<p>...</p>`: lleva el nombre del archivo.
3. **`tst_framediff`, `readErrorStopsComparison`:** los streams de `pcap-le-usec.pcap` frente a un `RustPacketSource` de `pcap-trunc-packet-data.pcap`. `compareFrames()` termina y `source.error()` no está vacío.
4. **`tst_capturecorpus::pdmlDiffIsQuiet`, filas también para `pcapng-le-single.pcapng`:** en la ruta antigua esa captura pasa por la conversión de tshark, así que la comparación vuelve a leer el temporal `file2` mientras sigue abierto. Si tshark real da una diferencia, se informa: no se debilita el test.

## Fuera de alcance

- `LegacyPacketSource`, `PdmlReader`, el importador antiguo fuera de la llamada a `diffWithOriginal()`, gzip (sigue para la ruta antigua hasta OST-115).
- Los FIXME de `save()` (`frameIndex` 0 y el FCS fijo de `origLen`).
- El diálogo de opciones (`pcapfileimport.ui`): la casilla "Do a diff after import" se queda como está.
- Cancelar la comparación (es en proceso y lee una vez la captura).
- El escritor Rust y la exportación (OST-114).

## Interfaces y compatibilidad

- **C++:** `importedFrame()`, `FrameDiff` y `compareFrames()` son nuevas. `diffWithOriginal()` cambia de firma (privada). `setExternalApplicationPaths()` pasa de 4 a 2 parámetros (todas las llamadas están en el repo).
- **Protobuf, sesiones, bridge Rust:** sin cambios. PCAP guardado: idéntico.
- **Windows y Linux:** lo mismo. En un PC sin awk desaparece el aviso "Unable to start awk".
- **Hacia atrás:**
  - el texto de cabecera del aviso es el de 1.3.0; los detalles pasan de un diff unificado a una línea por paquete;
  - Preferences pierde dos campos;
  - una captura que el lector Rust no lee y que la ruta antigua convirtió se compara contra la conversión.

## Dependencias y licencia

Ninguna nueva. Sin descargas.

## Tests

Primero en rojo: compila contra la API nueva y falla. Después, verde.

- **`tests/tst_framediff.cpp`, nuevo**, registrado como `tst_captureimport` (`tests/CMakeLists.txt:324-331`, con `OST_CORPUS_DIR`):
  - `identicalFramesHaveNoDiff`: los streams de `importCapture()` sobre `pcap-le-usec.pcap`, frente a un `RustPacketSource` del mismo archivo, dan `compared == 3`, `differing == 0` y `details` vacío;
  - `changedByteIsReported`: con el byte de índice 10 del contenido del stream 2 cambiado, `differing == 1` y `details` contiene "packet 2" y "offset 10";
  - `missingStreamIsReported`: sin el último stream, `compared == 2`, `differing == 1` y `details` contiene "packet 3";
  - `extraStreamIsReported`: con un stream de más (copia del último), `differing == 1` y la última línea contiene "packet 4" e "imported, not in the capture";
  - `detailsAreBounded`: dos PCAP de 3000 paquetes generados en un `QTemporaryDir`, con todos los paquetes distintos, dan `differing == 3000`, como mucho 51 líneas y ninguna de más de 300 caracteres;
  - `importedFrameMatchesSave`: para los streams de `pcap-le-usec.pcap`, `importedFrame()` es igual, byte a byte, a cada paquete del PCAP que escribe `save()`.
- **`tst_pdmlimport`, con el `faketshark` en modo `partial`** (el PDML de `pcap-le-usec.pcap`, sin tshark real), filas `rust` y `legacy` como `tsharkWarningKeepsPdml`:
  - `doDiffQuietWhenEqual`: `{ViaPdml:true, DoDiff:true}` sobre `pcap-le-usec.pcap` da 3 streams, y `error` no contiene "There is a diff" ni "could not be read again";
  - `doDiffReportsChangedByte`: la misma importación sobre una copia en `QTemporaryDir` con un byte cambiado dentro de un campo que el PDML describe (por ejemplo, el TTL de IPv4 del paquete 2) deja en `error` "There is a diff" y "packet 2".
  - Si con ese byte los streams toman el valor de la captura y no del PDML, se elige otro y el informe lo dice.
- **`tst_capturecorpus`, con tshark real** (`QSKIP("tshark not found")` sin él): `pdmlDiffIsQuiet`, filas `rust` y `legacy`, sobre `pcap-le-usec.pcap` con `{ViaPdml:true, DoDiff:true}`, da `ok` y `error` vacío. Si tshark real da una diferencia, se informa con el texto: no se debilita el test.
- **Los tests existentes** solo cambian las llamadas a `setExternalApplicationPaths` (dos argumentos).
- **ctest completo en las cinco configuraciones**, `msvc-release`, `msvc-debug`, `linux-release`, `linux-clang-release` y `linux-asan`: 42 de 42, con tshark en Windows (`C:\Program Files\Wireshark`) y en WSL (4.2.2).
- **Los scripts de build** están en el scratchpad de la sesión: `fase2b-build-win.ps1 -Preset <p> -Tag ost113` y `fase2b-build-linux.sh <p> ost113`. Desde Git Bash el segundo se lanza con `MSYS_NO_PATHCONV=1 wsl -e bash <ruta /mnt/c/...>`. Los logs de Windows están en UTF-16: se leen con `Get-Content`, nunca con bucles de `grep`.
- **Además:**
  - `tst_framediff`, `tst_pdmlimport`, `tst_capturecorpus` y `tst_captureimport` ejecutados con `-o <archivo>,txt`, con sus totales y saltos;
  - 0 `warning C` y 0 `warning:` en lo recompilado.

## Criterios de aceptación

- [ ] DoDiff no lanza procesos. `git grep -n -i "awkPath\|diffPath\|kAwkFilter\|DiffPathKey\|AwkPathKey"` no da nada fuera de `docs/`.
- [ ] El aviso con diferencias conserva el texto de cabecera de 1.3.0 y da las líneas por paquete con sus límites.
- [ ] `save()` escribe los mismos bytes que antes (`importedFrameMatchesSave`).
- [ ] Preferences sin los campos de diff y awk, con el buddy de gzip corregido.
- [ ] 42 de 42 en las cinco configuraciones, y los tests nuevos ejecutados, no saltados, donde hay tshark.
- [ ] Ningún archivo fuera del alcance; sin datos personales ni rutas locales en el diff.
- [ ] Comandos exactos y resultados reales en el informe, y las desviaciones, si las hay.

## Riesgos y rollback

- **PDML que no reproduce los bytes:** si la importación PDML no reproduce los bytes de alguna captura (checksums recalculados, campos que el PDML no da), el aviso aparece. Es lo que buscaba el DoDiff de 1.3.0: no se oculta.
- **Capturas grandes:** la comparación vuelve a leer la captura y genera cada frame. Es del orden de un `save()`.
- **Rollback:** sin commit, basta con descartar los cambios de los archivos del alcance; la base es `036ab0d`.

## Aprobaciones

- Revisión de Opus: pendiente. Revisión con `qt-cpp-review` y `qt-ui-design` (Preferences).
- Aprobación del usuario: no hace falta (riesgo medio, sin dependencias, descargas, `sudo`, red, push ni release). El usuario pidió la tarea con «Sí, OST-113» y aprobó el plan con «Sí, apruebo todo».
