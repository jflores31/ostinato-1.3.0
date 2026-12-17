# Brief de implementación — OST-114: escritor Rust, contrato v2 y exportación PCAP/PCAPNG

- **Plan:** `docs/superpowers/plans/2026-12-10-ostinato-next-fase2b-rust-preferred.md`, tarea OST-114 (`:415-491`), contrato v2 (`:147-175`) y mejoras M2-M4 (`:58-60`).
- **Riesgo (§34.7):** alto. Cambia el contrato del bridge (versión 2) y la escritura de todos los archivos PCAP que guarda Ostinato.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase2b`, rama `worktree-next-fase2b`, base `0782460` (OST-111 a OST-113 hechos).

## Objetivo

Guardar streams como PCAP o PCAPNG con un escritor en Rust detrás del bridge (versión 2), que:
- comprueba cada error;
- no corta tramas (M2);
- escribe el PCAP con los mismos bytes que hoy, sea cual sea la importación anterior.

El lector deja de reservar el tamaño declarado de un bloque antes de leerlo (M4), y el escritor tiene su target de fuzzing (M3). Las cinco configuraciones de ctest pasan 43 de 43.

## Comportamiento actual (evidencia del scout y de Opus)

- **`save()`** (`common/pcapfileformat.cpp:804-890`) escribe con el miembro `QDataStream fd_`:
  - cabecera: `kNanoSecondPcapFileMagic` (`:41`), versión 2.4, `thisZone` y `sigfigs` a 0, `snapLen = kMaxSnapLen` = 65535 (`:45`), `network = kDltEthernet`;
  - un registro por stream: `inclLen = importedFrame(s).size()`, **cortado a 65535 sin aviso** (`:855-856`), y `origLen = s.frameLen() - 4`, con un FIXME;
  - tiempos en ns: empiezan en 0 y, tras cada paquete, avanzan `quint64(1e9 / packetRate)` si hay tasa (`:864-875`);
  - `emit status("Writing Packets...")`, `target(n)` y `progress(i)`.
- **Errores:** solo se comprueba `file.open()` ("Unable to open file: %1"). Los `fd_ <<`, `writeRawData` y `close()` se ignoran, y tras abrir siempre devuelve `true`.
- **`fd_` queda apuntando** a un `QFile` local ya destruido.
- **Orden de bytes:** `save()` no fija el de `fd_`. La importación con el importador antiguo lo pasa a little endian al leer una magia invertida (`:492-497`). Un `save()` posterior con el mismo `PcapFileFormat` (el global `pcapFileFormat`, `:48`) escribe entonces en little endian. La ruta Rust no toca `fd_`.
- **Llamadas a `save()`:**
  - `StreamFileFormat::run()` (`common/streamfileformat.cpp:141`), desde `saveAsync()`, que llama `Port::saveStreams()` (`client/port.cpp:698-736`) desde `client/streamswidget.cpp:524`;
  - los tests `tst_pcapimport.cpp:337` y `tst_framediff.cpp:240`.
  - Ningún test compara los bytes guardados.
- **Filtros al guardar** (`common/streamfileformat.cpp:48-65`): `PCAP (*.pcap)`, sin PCAPNG. `streamswidget.cpp:492-496` añade la extensión del filtro, y `fileFormatFromType` reconoce PCAP con `startsWith("PCAP")` (`pcapfileformat.cpp:904-910`).
- **Bridge v1** (`rust/crates/ost-ffi/src/lib.rs`):
  - `CAPTURE_FFI_VERSION = 1` (`:30`);
  - `ErrorCode` 0..=14, con `NoError=0`, `Internal=13` y `OutOfMemory=14` (`:49-65`);
  - `guarded()` con `catch_unwind` (`:165-174`), el estado `Open/Failed` y `poisoned` (`:176-204`);
  - `map_code` exhaustivo (`:212-228`);
  - tests en `:381-523`, entre ellos `version_is_one` (`:404`) y `error_codes_keep_their_numbers` (`:499`).
  - No hay `build.rs`: la cabecera la genera Corrosion (`cmake/OstRust.cmake:34-41`).
- **`ost-capture`:**
  - `ErrorCode` (`src/error.rs:19-34`): 13 variantes, sin `NoError` ni `Internal`;
  - `CaptureError::new` es `pub(crate)` (`:48-60`);
  - no hay módulo de escritura;
  - `#![forbid(unsafe_code)]`.
- **C++:**
  - `common/capture/capturetypes.h:33-49`: `ErrorCode` con 15 valores y `errorCodeName()` (`:54-74`);
  - `rustcapturereader.h:37`: `kFfiVersion = 1`;
  - `rustcapturereader.cpp`:
    - `static_assert` de los enums (`:33-59`);
    - versión comprobada al abrir (`:161-169`);
    - nombres con sustitutos sueltos rechazados (`:171-179`);
    - `rust::Error` capturado como `Internal` (`:191`, `:222`, `:253`).
- **Lector y M4** (`rust/crates/ost-capture/src/reader.rs`):
  - el bloque PCAPNG se valida (`:459-465`, hasta `MAX_BLOCK_BYTES` = 16 MiB);
  - luego `size_buf(total)` (`:250-257`) reserva y llena de ceros el tamaño declarado, y solo después lo lee (`:516-524`);
  - un archivo de 64 bytes que declara 16 121 876 bytes reserva 15,4 MiB (`docs/next/FUZZING_REPORT.md:91`).
- **Fuzzing:**
  - `rust/fuzz/` tiene `read_capture` y `read_gzip`, con `check()` en `rust/fuzz/src/lib.rs:46-67`;
  - `fuzz.yml` usa `nightly-2026-12-09`, cargo-fuzz 0.13.2, 10 minutos por target y `timeout-minutes: 45`;
  - en WSL están instalados `nightly-2026-12-09` y cargo-fuzz 0.13.2 (Opus lo comprobó).

## Comportamiento deseado

### `ost-capture`: `src/writer.rs` (nuevo) y `ErrorCode::InvalidExportPacket`

```rust
pub struct WriterOptions { pub format: Format, pub link_type: u32, pub snaplen: u32 }
pub struct CaptureWriter<W: Write> { /* ... */ }
impl CaptureWriter<BufWriter<File>> {
    pub fn create(path: &Path, options: WriterOptions) -> Result<Self, CaptureError>;
}
impl<W: Write> CaptureWriter<W> {
    pub fn new(out: W, options: WriterOptions) -> Result<Self, CaptureError>; // writes the file header
    pub fn write_packet(&mut self, seconds: i64, nanos: u32, original_len: u32, data: &[u8])
        -> Result<(), CaptureError>;
    pub fn finish(self) -> Result<W, CaptureError>;                            // flushes
}
```

- **Variante nueva:** `ErrorCode::InvalidExportPacket`, al final del enum, exportada en `lib.rs`.
- **Errores pegajosos:** tras el primer error, `write_packet` devuelve ese mismo error.
- **Paquete inválido** (`InvalidExportPacket`, con un mensaje en inglés que dice qué falla), si se da cualquiera de estos casos:
  - `data.len()` > 262144 (`DEFAULT_MAX_PACKET_BYTES`), o mayor que `snaplen` si este no es 0;
  - `seconds` < 0, o `nanos` ≥ 10^9;
  - en PCAP, `seconds` > `u32::MAX`;
  - en PCAPNG, `seconds·10^9 + nanos` no cabe en `u64` (aritmética comprobada).
  - `original_len` no se comprueba, como hoy.
- **Errores de escritura** (`io::Error` del `Write`) dan `Io`, con el texto del sistema.
- **PCAP, en big endian:**
  - magia `0xA1B23C4D` (nanosegundos), versión 2.4, `thisZone` y `sigfigs` a 0, `snaplen` y `link_type`;
  - por paquete: `ts_sec`, `ts_nsec`, `incl_len`, `orig_len` y los datos.
- **PCAPNG, en big endian:**
  - una SHB: magia de orden `0x1A2B3C4D`, versión 1.0, longitud de sección −1 y sin opciones;
  - una IDB: `link_type` como u16, reservado 0, `snaplen`, opción `if_tsresol` (código 9, longitud 1, valor 9, relleno a 4) y `opt_endofopt`;
  - un EPB por paquete: interfaz 0, tiempo en ns partido en alto y bajo, `caplen`, `origlen`, datos rellenos con ceros a 4 bytes y sin opciones.
  - Cada bloque repite su longitud al final.
- **Formato `Unknown`:** `new` y `create` dan `InvalidExportPacket` ("Unknown export format").
- **Dependencias:** ninguna nueva. Sin `unsafe`, `unwrap`, indexado ni aritmética sin comprobar, como el resto del crate.

### `ost-capture`: M4 en `reader.rs`

- **`size_buf()` + `read_into_buf()` del cuerpo de un bloque se sustituyen por una lectura que hace crecer el búfer a medida que llegan bytes:** pasos de 1 MiB como mucho (`const BLOCK_READ_STEP: usize = 1 << 20`), con `try_reserve` en cada paso (`OutOfMemory` si falla), hasta `total` o el fin del archivo.
- **Errores, mensajes y resultados no cambian.** El registro PCAP (`:364`) puede usar la misma función, porque su `caplen` ya está acotado.

### Bridge `ost-ffi`, versión 2

- `CAPTURE_FFI_VERSION = 2`.
- Añadidos, tal como en el plan (`:147-175`):

```rust
#[repr(u32)] enum ErrorCode { /* 0..=14 como en v1 */ InvalidExportPacket = 15 }
struct WriterOptions { format: CaptureFormat, link_type: u32, snaplen: u32 }
struct ExportPacket { ts_seconds: i64, ts_nanos: u32, captured_len: u32, original_len: u32, data_offset: u32 }
extern "Rust" {
    type CaptureWriter;
    fn create_writer(path_utf8: &str, options: &WriterOptions) -> Result<Box<CaptureWriter>>;
    fn writer_error(writer: &CaptureWriter) -> Result<CaptureError>;
    fn write_batch(writer: &mut CaptureWriter, data: &[u8], packets: &[ExportPacket]) -> Result<CaptureError>;
    fn finish_writer(writer: &mut CaptureWriter) -> Result<CaptureError>;
}
```

- **`create_writer`** devuelve siempre un escritor. Si el archivo no se puede crear, `writer_error()` da `Io`.
- **`write_batch` y `finish_writer`** devuelven `NoError` o el primer error, y después repiten siempre ese error.
  - `data_offset + captured_len` fuera de `data` da `InvalidExportPacket`.
  - `finish_writer` vacía el búfer y cierra el archivo; otra llamada después da `NoError`, o el error que hubo.
- **`Err`** (`rust::Error`) solo significa un pánico capturado. Pasa por `guarded()`, el escritor queda envenenado y toda llamada siguiente devuelve `Err`, igual que el lector.
- **Plan B**, si CXX 1.0.206 no admite `&[ExportPacket]`: pasar los campos como varios `&[u32]` / `&[i64]` paralelos. Nunca punteros crudos. Lo dice el informe.

### C++: `common/capture/rustcapturewriter.{h,cpp}` (nuevo) y `capturetypes.h`

- **En `capturetypes.h`:**
  - `constexpr quint32 kCaptureFfiVersion = 2;`
  - `ErrorCode::InvalidExportPacket = 15` y su nombre en `errorCodeName()`;
  - `RustCaptureReader::kFfiVersion` pasa a ser `kCaptureFfiVersion`.

```cpp
class RustCaptureWriter {
public:
    RustCaptureWriter(); ~RustCaptureWriter();        // pimpl, std::unique_ptr<Impl> as in RustCaptureReader
    RustCaptureWriter(const RustCaptureWriter &) = delete;
    RustCaptureWriter &operator=(const RustCaptureWriter &) = delete;
    // Ethernet (link type 1); format Pcap or PcapNg
    bool create(const QString &fileName, OstCapture::Format format, quint32 snapLen, OstCapture::Error &error);
    // Buffers the packet; sends a batch every 1024 packets or 4 MiB
    bool write(qint64 seconds, quint32 nanos, quint32 originalLen, const QByteArray &data, OstCapture::Error &error);
    bool finish(OstCapture::Error &error);           // sends what is left and closes the file
};
```

- **Mismas defensas que el lector:**
  - comprobación de versión en `create()`;
  - nombre con sustitutos sueltos rechazado antes de abrir, con el mismo texto;
  - `rust::Error` capturado como `Internal`;
  - `static_assert` del valor nuevo.
- **Destructor sin `finish()`:** lo que quede en el búfer se pierde. `save()` llama siempre a `finish()`.
- **Inclusiones:** `rustcapturewriter.cpp` y `rustcapturereader.cpp` son los únicos archivos que incluyen la cabecera generada.

### `PcapFileFormat::save()`

- **Formato por la extensión:** `.pcapng`, sin distinguir mayúsculas, da PCAPNG; cualquier otra da PCAP.
- **Primera pasada, solo longitudes** (`StreamBase` + `frameProtocolLength(0)`):
  - si alguna trama pasa de 262144 bytes (`kMaxImportSnapLen`), devuelve false sin tocar el archivo, con un texto que nombra el stream y su longitud;
  - si todas caben en 65535, el snaplen es 65535;
  - si no, 262144 (M2).
- **Segunda pasada:** por stream, un `StreamBase`, `importedFrame(s)`, `origLen = s.frameLen() - 4` (el FIXME se queda) y los tiempos y señales de hoy. Escribe con `RustCaptureWriter`, sin `fd_`.
- **Errores:**
  - si no se puede crear el archivo, el texto de hoy, "Unable to open file: %1", seguido del motivo;
  - un error al escribir o al cerrar devuelve false con "Unable to write %1: %2";
  - tras un fallo después de crear el archivo, `save()` borra el archivo a medias.
- **Lista vacía:** da un archivo válido sin paquetes.
- **Filtro nuevo:** `common/streamfileformat.cpp` añade `PCAPNG (*.pcapng)` a los filtros de guardar, después de `PCAP (*.pcap)`.

## Pasos

1. **Referencia, antes de tocar `save()`.** `tests/tst_pcapexport.cpp` construye 3 streams HexDump fijos:
   - de 60, 61 y 1514 bytes; el byte j del stream k vale `(j*7 + k) & 0xff`;
   - `frame_len` = longitud + 4, `pad_until_end` false, `num_packets` 1;
   - tasas 1000, 2000 y ninguna.

   Con `OST_CORPUS_WRITE_REFERENCES=1`, `pcapOutputIsUnchanged` los guarda con el `save()` de hoy, en un `PcapFileFormat` recién creado, en `tests/corpus/export/streams-3.pcap`. Ese archivo se versiona tal cual. El informe da su SHA-256 y su `xxd | head`.
2. **Tests que fallan** (siguiente sección), y comprobar que fallan.
3. **Implementar:** el escritor y M4, el bridge, el adaptador, `save()` y el filtro.
4. **cargo**, en Windows y en WSL: `fmt --check`, `clippy -D warnings`, `test` y `deny check`. Los avisos de terceros no cambian (sin crates nuevos).
5. **Fuzzing en WSL** (M3 y M4):
   - **target `write_roundtrip`** (`rust/fuzz/fuzz_targets/write_roundtrip.rs` y una función `check_write` en `rust/fuzz/src/lib.rs`):
     - de la entrada salen un formato y una lista de paquetes (tiempos, `original_len` y datos);
     - se escriben en memoria (`CaptureWriter::new(Vec<u8>)`) y se leen con `CaptureReader::from_bytes`;
     - lo que el escritor acepta, el lector lo devuelve igual: datos, `caplen`, `origlen`, segundos y nanosegundos;
     - lo que rechaza da `InvalidExportPacket`;
     - ningún pánico.
   - **Una ejecución local de 1 hora**, en segundo plano.
   - **`fuzz.yml`:** el target nuevo, 10 minutos, y `timeout-minutes` a 60.
   - **M4:** medir el tiempo por ejecución de la entrada de 64 bytes que declara 16 121 876 bytes con el binario de `read_capture`, antes (base `0782460`) y después.
   - **`docs/next/FUZZING_REPORT.md`:** los resultados de M3 y M4.
6. **ctest completo** en `msvc-release`, `msvc-debug`, `linux-release`, `linux-clang-release` y `linux-asan`: 43 de 43.

## Tests

- **Rust, `rust/crates/ost-capture/tests/writer.rs`:**
  - `pcap_round_trip` y `pcapng_round_trip`: 3 paquetes de 60, 61 y 1514 bytes con tiempos en ns, leídos con `CaptureReader::from_bytes`, dan:
    - los mismos datos, `caplen`, `origlen`, `seconds` y `nanos`;
    - `link_type` 1;
    - en PCAPNG, `ts_exponent == 9`.
  - `pcapng_padding_is_zero`;
  - `negative_timestamp_is_rejected` y `oversized_packet_is_rejected` (262145 bytes), los dos con `InvalidExportPacket`;
  - `failed_writer_stays_failed` (un `Write` que falla da `Io`, y la llamada siguiente da el mismo error);
  - `pcap_seconds_above_u32_are_rejected`;
  - `empty_capture_is_valid` (solo la cabecera; el lector da `Eof` con 0 paquetes).
- **Rust, test de unidad en `reader.rs`:** `short_file_with_huge_declared_block_allocates_little`. 64 bytes que declaran un bloque de 16 121 876 bytes dan el mismo error que hoy, y `buf.capacity()` queda en 1 MiB como mucho.
- **Rust, `ost-ffi`:**
  - `version_is_two`, que sustituye a `version_is_one`;
  - `writer_panic_poisons`;
  - `create_in_missing_dir_reports_io`;
  - `write_batch_rejects_offset_out_of_data`;
  - `error_codes_keep_their_numbers`, que incluye `InvalidExportPacket = 15`.
- **C++, `tst_rustffi`:** `versionIsTwo` (sustituye a `versionIsOne`).
- **C++, `tst_pcapexport`** (nuevo, `ost_add_test` como `tst_framediff`, con `OST_CORPUS_DIR`):
  - `pcapOutputIsUnchanged`: los 3 streams dan los bytes de `streams-3.pcap`;
  - `pcapByteOrderDoesNotDependOnLastImport`: el mismo `PcapFileFormat` importa `pcap-le-usec.pcap` con `{ViaPdml:false, DoDiff:false, UseLegacyImporter:true}` y luego guarda los 3 streams; el resultado es igual a `streams-3.pcap`, y hoy falla;
  - `pcapngRoundTrip`: guardar como `.pcapng` y abrir con `{ViaPdml:false}` da `compareStreamLists(...).differing == 0` frente a la vuelta por `.pcap`;
  - `exportToUnwritablePathFails`: una carpeta inexistente da false y el error no está vacío;
  - `exportEmptyStreamListIsValid`: el archivo se abre y tiene 0 streams;
  - `longFrameIsNotCut` (M2): un stream de 70000 bytes guardado como `.pcap` y como `.pcapng` y abierto otra vez tiene sus 70000 bytes, y el snaplen del archivo es 262144 (de `RustCaptureReader::nextBatch()`, `newInterfaces`);
  - `tooLongFrameFails`: un stream de 262145 bytes da false, y el archivo no se crea;
  - `saveFiltersOfferPcapng`: los filtros de guardar contienen `PCAPNG (*.pcapng)`;
  - `unpairedSurrogatePathFails`: el escritor rechaza el nombre y no crea nada.
- **Tests de hoy:** sin cambios, salvo los nombres de versión. En especial `tst_pcapimport::saveAfterFailedImport` y `tst_framediff::importedFrameMatchesSave`.

### Correcciones de la revisi�n de Opus

1. **`writer.rs`: validar antes de crear el archivo.** `CaptureWriter::create()` llamaba a `File::create` antes de que `pcapng_header()` comprobara el tipo de enlace, as� que un PCAPNG con `link_type` > 0xFFFF truncaba un archivo existente y luego fallaba.
   - Una sola funci�n, `file_header(options)`, valida el formato y el tipo de enlace y da los bytes de la cabecera; `create()` la llama antes de `File::create` y `new()` la usa para escribir.
   - El `match` sobre `Format` es exhaustivo (sin `_`).
   - Test `invalid_options_do_not_touch_an_existing_file`: un archivo existente + PCAPNG + `link_type` 0x1_0000 da `InvalidExportPacket` y el archivo conserva sus bytes (rojo antes: el archivo quedaba vac�o).
2. **Bytes exactos de la cabecera.** Test `header_bytes_are_exact`: los 24 bytes de la cabecera PCAP y los 60 de PCAPNG (SHB con longitud de secci�n -1, IDB con `if_tsresol` 9 y `opt_endofopt`), con snaplen 262144 y tipo de enlace 1, comparados con un literal. Sin lector.
3. **Modelo del fuzz.** `rust/fuzz/src/lib.rs` usa el literal 262_144 en vez de importar `DEFAULT_MAX_PACKET_BYTES`.
4. **Adaptador C++: un fallo cierra el archivo.** `RustCaptureWriter::Impl::fail()` suelta tambi�n el escritor Rust (`writer.reset()`) y vac�a el b�fer. Test `failureClosesTheFile` (snapLen 100, un paquete de 200 bytes, `finish()` da false con `InvalidExportPacket`, y `QFile::remove()` da true con el objeto vivo). Nota: `write()` solo guarda el paquete en el b�fer y da true; el rechazo llega al enviar el lote, as� que el test no exige false en `write()`. Ese camino ya cerraba el archivo desde el lado Rust (el estado `Failed` suelta el escritor): el test pasa tambi�n sin el `reset()`; el `reset()` cubre los fallos que solo ocurren en C++ (excepci�n capturada, comprobaci�n propia, "not open"), que un test no puede provocar.
5. **L�mites del snaplen.** `longFrameIsNotCut` pasa a ser guiado por datos: tramas de 65535 (snaplen 65535), 65536, 70000 y 262144 (snaplen 262144), cada una en `.pcap` y `.pcapng`.
6. **`FFI_CONTRACT.md`:** todas las referencias `ruta:l�nea` renumeradas al c�digo actual.
7. **`FUZZING_REPORT.md`:** cifras finales de la hora de `write_roundtrip`.

## Alcance permitido

- **Crear:**
  - `rust/crates/ost-capture/src/writer.rs` y `rust/crates/ost-capture/tests/writer.rs`;
  - `rust/fuzz/fuzz_targets/write_roundtrip.rs`;
  - `common/capture/rustcapturewriter.{h,cpp}`;
  - `tests/tst_pcapexport.cpp` y `tests/corpus/export/streams-3.pcap`.
- **Modificar:**
  - `rust/crates/ost-capture/src/{lib.rs,error.rs,reader.rs}`;
  - `rust/crates/ost-ffi/src/lib.rs`;
  - `rust/fuzz/{Cargo.toml,src/lib.rs}` y `.github/workflows/fuzz.yml`;
  - `common/capture/{capturetypes.h,rustcapturereader.h,rustcapturereader.cpp}`;
  - `common/pcapfileformat.{h,cpp}` (`save()` e includes) y `common/streamfileformat.cpp` (filtro);
  - `common/CMakeLists.txt` y `tests/CMakeLists.txt`;
  - `tests/tst_rustffi.cpp`, `tests/tst_rustcapturereader.cpp` (solo si el nombre de la versión cambia) y `tests/corpus/README.md` (una línea sobre `export/`).
- **Documentos:**
  - en `docs/next/`:
    - `FFI_CONTRACT.md`: la versión 2, el escritor y su semántica;
    - `CAPTURE_FORMAT_SUPPORT.md`: una sección de exportación con lo que no se conserva (comentarios, interfaces y opciones de la captura original, los tiempos originales, que se recalculan con la tasa como hoy, y el FCS);
    - `FINDINGS-1.3.0.md`: F-06 en la exportación, y las referencias desfasadas de su fila (hoy `pcapfileformat.cpp:649` y `:850`);
    - `FUZZING_REPORT.md`;
  - `README.md`: guardar como PCAP o PCAPNG, sin cortar tramas;
  - `CLAUDE.md`: una línea en la nota del lector Rust (el escritor y `save()`).

## Fuera de alcance

- El importador antiguo, `fd_` en la importación y OST-115.
- Los FIXME de `save()`: el índice de trama 0 y el `- 4` de `origLen`.
- Guardar opciones de PCAPNG, varias interfaces o los tiempos originales.
- El aviso de exportación con pérdida (`streamswidget.cpp:509-520`).
- Exportar con cancelación.
- Cambios de PDML o Python.

## Interfaces y compatibilidad

- **Bridge:** versión 2 en los dos lados. Un `ostinato.exe` con un lado viejo falla al abrir o al crear, con "capture library version".
- **PCAP guardado:** mismos bytes que hoy (`pcapOutputIsUnchanged`), ahora también tras una importación little endian.
- **Tramas largas:** si alguna trama pasa de 65535, el snaplen es 262144 y nada se corta. Más de 262144 da error.
- **PCAPNG:** nuevo, solo al guardar. Lo leen el lector propio y tshark.
- **Errores:** un fallo de escritura antes era silencioso; ahora es un error y no deja el archivo a medias.
- **Sin cambios** en protobuf, sesiones, `drone`, dependencias, avisos de terceros ni SBOM.

## Dependencias y licencia

Ninguna nueva. Sin descargas: el nightly y cargo-fuzz ya están en WSL.

## Comandos

- **Builds:** `fase2b-build-win.ps1 -Preset <p> -Tag ost114` y `fase2b-build-linux.sh <p> ost114`, en el scratchpad de la sesión (`<scratchpad>`, fuera del repositorio). Desde Git Bash, el de Linux se lanza con `MSYS_NO_PATHCONV=1 wsl -e bash <scratchpad en /mnt/c>/fase2b-build-linux.sh`.
- **Logs de Windows:** en UTF-16. Se leen con `Get-Content` o `Select-String`, nunca con bucles de `grep`.
- **cargo:** con `CARGO_TARGET_DIR=out/cargo/windows` (o `out/cargo/linux`), las órdenes de `CLAUDE.md`.
- **Fuzzing:** `cargo +nightly-2026-12-09 fuzz run write_roundtrip -- -max_total_time=3600 -max_len=1048576 -rss_limit_mb=2048 -timeout=30`, desde `rust/fuzz`, con `CARGO_TARGET_DIR=out/cargo/fuzz`. En segundo plano y sin bucles de espera.
- **Tests de Windows:** con `C:\Qt\6.12.1\msvc2022_64\bin` en el `PATH` y `-o <archivo>,txt`.

## Criterios de aceptación

- [ ] `pcapOutputIsUnchanged` y `pcapByteOrderDoesNotDependOnLastImport` en PASS: los mismos bytes que el `save()` de hoy.
- [ ] Ninguna trama se corta al guardar. Más de 262144 bytes da error sin crear el archivo.
- [ ] Todo error de escritura sale como false, con el texto.
- [ ] Versión 2 en los dos lados, con sus tests.
- [ ] El bridge sigue sin punteros crudos ni callbacks.
- [ ] M4: `short_file_with_huge_declared_block_allocates_little` en PASS, y la medida en el informe de fuzzing.
- [ ] M3: 1 hora de `write_roundtrip` sin hallazgos, y el target en `fuzz.yml`.
- [ ] cargo limpio en Windows y WSL.
- [ ] 43 de 43 en las cinco configuraciones, y 0 warnings en lo recompilado.
- [ ] Solo archivos del alcance, sin rutas ni datos personales.
- [ ] Comandos exactos y resultados reales en el informe.

## Riesgos y rollback

- **Bytes del PCAP distintos de los de hoy:** lo detecta `pcapOutputIsUnchanged`, con la referencia generada antes del cambio.
- **Coste de la primera pasada de `save()`:** construye un `StreamBase` más por stream, a cambio de no guardar los frames en memoria. El informe mide `save()` de 100 000 streams antes y después (Release, en Windows).
- **CXX y los slices de structs compartidos:** plan B en la sección del bridge.
- **Rollback:** sin commit, basta con descartar los cambios del alcance; la base es `0782460`.

## Aprobaciones

- **Usuario:** aprobó este brief con «Sí, apruebo» (2026-12-16). Hacía falta porque cambia el contrato del bridge (plan, "Aprobaciones", punto 1). El plan y el escritor PCAP en Rust ya los había aprobado con «Sí, apruebo todo», y la tarea con «Sí, OST-114».
- **Revisión de Opus:** pendiente. Con `ecc:rust-review`, `qt-cpp-review` y `ecc:security-review`.
