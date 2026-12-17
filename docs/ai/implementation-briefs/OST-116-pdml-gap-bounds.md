# Brief de implementación — OST-116: el relleno de huecos de la importación PDML no lee fuera del paquete

- **Origen:** revisión de seguridad automática del push del PR 3 (Fase 2b, parte 1). Opus confirmó el fallo leyendo el código.
- **Riesgo (§34.7):** medio. Es una comprobación de límites en un parser de datos que dependen de la entrada; no cambia nada cuando los datos son coherentes.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase2b`, rama `worktree-next-fase2b`, base `470104b`. El commit va al PR 3.
- **Usuario:** «Sí, corrígela» (2026-12-16), a la pregunta de si se corregía en el PR 3 antes de fusionarlo.

## Comportamiento actual (evidencia)

- **El hueco** (`common/pdmlreader.cpp:332-338`): si un `<proto>` empieza en `pos > expPos_`, `readProto()` rellena con `appendHexDumpProto(expPos_, pos - expPos_)`, que copia `pktBuf_.constData() + offset` y `size` bytes (`:520-531`) sin mirar `pktBuf_.size()`.
- **El único filtro previo** (`:318-323`) compara `pos + size` con `frame_len`. Ese `frame_len` sale de `frame.len` + 4 (`common/pdmlprotocols.cpp:163-169`): la longitud **original** del paquete. `pktBuf_` tiene solo los bytes **capturados** (`source_->next(pktBuf_)`, `:224`).
- **Cómo se llega al fallo:** en una captura recortada (capturado < original), un `<proto>` con `pos` entre las dos longitudes lee más allá de `pktBuf_`.
- **Qué se lee:** memoria ajena, que acaba en el contenido de un stream (y podría transmitirse), o un fallo de la app.
- **Sin `size`:** si el atributo `size` falta, vale −1 y el filtro deja pasar `pos` hasta `frame_len + 1`.
- **Origen:** el código es el de 1.3.0 (`pcap_` en `main`, `:326`); OST-111 solo cambió `pcap_` por `source_`.
- **Las otras dos copias ya están acotadas:** la de un protocolo desconocido (`:356-359`, `pos + size <= pktBuf_.size()`) y la de los bytes finales (`:270-282`, `expPos_ < pktBuf_.size()`).

## Comportamiento deseado

- **`appendHexDumpProto(offset, size)` nunca lee fuera de `pktBuf_`.**
  - Con `offset < 0`, `size <= 0` u `offset >= pktBuf_.size()` no añade nada.
  - Si `offset + size` pasa de `pktBuf_.size()`, recorta `size` a lo que queda.
  - Sin desbordes: la suma se hace en `qsizetype`/`qint64`.
- **El hueco** se rellena solo con los bytes capturados que hay entre `expPos_` y `pos`. `expPos_` pasa a `pos` como hoy.
- **Sin otros cambios:** con datos coherentes (todo `pos` dentro de lo capturado), el resultado es idéntico al de hoy. Lo comprueban los tests y referencias PDML que ya existen.

## Pasos

1. **Test que falla** en `tests/tst_pdmlimport.cpp`: `pdmlGapBeyondCapturedBytes`, con las filas `rust`/`legacy` como los tests vecinos (`cancelStopsTshark_data()`).
   - Copiar `tests/corpus/pdml/pcap-le-usec.pcap.pdml` a un `QTemporaryDir` y cambiar el paquete 1 (60 bytes capturados):
     - `show="60"` de `frame.len` pasa a `show="200"`;
     - después del `</proto>` de `eth`, se añade `<proto name="ostgap" pos="100" size="4" showname="gap"></proto>`.
   - Importar `pcap-le-usec.pcap` con `{ViaPdml:true, DoDiff:false, UseLegacyImporter:!rust}` y faketshark en modo `partial` con ese PDML, como `tsharkWarningKeepsPdml`.
   - **Comprobar:**
     - la importación devuelve true y hay 3 streams;
     - en el stream 1, la suma de los `content` de sus protocolos HexDump es ≤ 60 − 14;
     - el HexDump del hueco es igual a los bytes 14..60 del paquete 1 de la captura (se leen del `.pcap` del corpus o con `RustPacketSource`).
   - **Rojo:** con el código de hoy, el HexDump del hueco tiene 86 bytes. En `linux-asan` puede salir además un `heap-buffer-overflow`.
2. **Arreglo** en `appendHexDumpProto()` (un solo sitio, cubre a todos los llamadores).
3. **Builds y ctest** en las cinco configuraciones (`fase2b-build-win.ps1` / `fase2b-build-linux.sh`, tag `ost116`): 43 de 43. `tst_pdmlimport` con `-o archivo,txt` en Windows y en linux-release.

## Alcance permitido

- **Modificar:** `common/pdmlreader.cpp` y `tests/tst_pdmlimport.cpp`.
- **Documento:** `docs/next/FINDINGS-1.3.0.md`, una fila nueva para este fallo de 1.3.0 con su evidencia y "fixed (OST-116)". Usa el formato de las filas vecinas y el siguiente identificador libre.

## Fuera de alcance

- La heurística de `:318-323`.
- El cálculo de `frame_len` (F-06).
- El resto de `PdmlReader` y los protocolos PDML.

## Criterios de aceptación

- [ ] `pdmlGapBeyondCapturedBytes` falla antes del arreglo y pasa después, en las dos filas.
- [ ] Los tests PDML de hoy (`tst_pdmlimport`, `tst_capturecorpus`) pasan sin cambiar sus referencias.
- [ ] 43 de 43 en las cinco configuraciones, 0 "runtime error" en ASan y 0 warnings.
- [ ] Solo archivos del alcance, sin rutas ni datos personales.
- [ ] Comandos exactos y resultados reales en el informe.

## Rollback

Sin commit, basta con descartar los cambios de los tres archivos; la base es `470104b`.
