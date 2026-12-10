# Brief de implementación — OST-103: crate `ost-capture`, lector PCAP/PCAPNG/gzip en lotes acotados

- **Plan:** `docs/superpowers/plans/2026-12-10-ostinato-next-fase2-rust-capture.md`, tarea OST-103 (backlog CAP-001 a CAP-006).
- **Riesgo (§34.7):** alto. Es el primer código que lee archivos que da el usuario (entrada no confiable) y entra una dependencia nueva, `flate2`.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase2`, rama `worktree-next-fase2`, base `d6659bd`.

## Objetivo

Un crate Rust puro, `rust/crates/ost-capture`, sin `unsafe`, que:
- lee PCAP, PCAPNG y los dos comprimidos con gzip;
- entrega los paquetes en lotes acotados;
- reproduce exactamente los 44 `.expect` del corpus de OST-102.

Todavía no lo enlaza nada: lo usará el bridge en OST-105.

## Decisión del usuario: lector propio, sin `pcap-parser`

El plan preveía usar `pcap-parser` 0.17.0. El scout y Opus leyeron su código, y tiene cinco problemas:

1. **Resolución binaria:** `build_ts_resolution` (`pcapng/time.rs:8-26`) compara con 63 el byte entero de `if_tsresol`, con el bit 0x80 incluido. Por eso `0x94` (2^-20) da `None`, y fallaría `pcapng-tsresol-binary`.
2. **`if_tsoffset` en big-endian:** se lee siempre con `i64::from_le_bytes` (`time.rs:62-64`), así que en un archivo big-endian sale mal.
3. **`if_fcslen`:** la crate no lo lee.
4. **El lector en streaming no encaja:**
   - lee la cabecera con un solo `read` (`capture.rs:41`, `pcap/reader.rs:98`), lo que falla con un decodificador gzip que devuelve lecturas cortas;
   - no limita el tamaño de bloque;
   - mezcla `Incomplete`, `BufferTooSmall` y `UnexpectedEof` (`pcap/reader.rs:154-165`), con lo que no se distinguen los códigos de error del corpus.
5. **Lo que queda tras resolver eso es poco:** en SHB, IDB, EPB y SPB solo hay unos pocos campos de longitud fija, más las opciones TLV.

El 2026-12-10 el usuario eligió "Lector propio (Recomendado)". Con eso:
- `pcap-parser` y sus dependencias (`nom`, `memchr`, `circular`, `rusticata-macros`) no entran;
- `flate2` se queda para gzip;
- el fuzzing de OST-104 cubrirá todo el código del lector.

## Comportamiento actual (evidencia)

- **El workspace:** `rust/Cargo.toml` tiene un solo miembro, `crates/ost-ffi` (`:3`), y los lints del workspace (`:19-26`). `rust/deny.toml:12` permite MIT, Apache-2.0, Zlib y Unicode-3.0.
- **La verdad del corpus es el generador:** el formato `.expect` está en `tests/corpus/README.md:30-71`, y los casos en `tools/capture-corpus/make_corpus.py`:
  - PCAP: `:113-158` y `:486-547`;
  - PCAPNG: `:165-395`;
  - gzip: `:567-592`.
- **De los 44 `.expect`, 29 terminan en `end eof` y 15 en `end error`.** Ninguno usa `DecompressedLimit`, que se prueba en memoria.
- **Textos del importador actual que se conservan:**
  - `common/pcapfileformat.cpp:656`: `Truncated packet header`;
  - `:662-664`: `Captured length %1 exceeds the maximum of %2 bytes`;
  - `:678-679`: `Truncated packet data (%1 of %2 bytes)`;
  - `:580-583`: `captured length %3 exceeds the snapshot length %4`;
  - `kMaxImportSnapLen = 262144`: `common/pcapfileformat.h:63`.
- **flate2 1.1.11** (`src/gz/bufread.rs`, `mod.rs`):
  - `bufread::MultiGzDecoder::new(r)` no puede fallar (`bufread.rs:420-426`), y `get_ref`/`get_mut` dan el lector interno (`:436`, `:447`);
  - un stream truncado da `io::ErrorKind::UnexpectedEof` (`mod.rs:252-255`);
  - una CRC32 o un ISIZE malos dan `InvalidInput` con "corrupt gzip stream does not have a matching checksum" (`mod.rs:292-297`);
  - basura tras un miembro da "invalid gzip header" (`mod.rs:138-149`);
  - tras un error, las lecturas siguientes devuelven `Ok(0)` (`bufread.rs:354-359`).
- **Lo que trae `flate2`, sin red** (`cargo tree` de una prueba con `default-features = false, features = ["rust_backend"]`): `crc32fast` 1.5.6, `cfg-if` 1.0.x, `miniz_oxide` 0.9.1, `adler2` 2.0.1 y `simd-adler32` 0.3.10.
  - `flate2` activa la feature `simd` de `miniz_oxide` y no se puede quitar (`flate2-1.1.11/Cargo.toml:255-258`).
  - `cargo deny check`, con `rust/deny.toml` sobre ese grafo más `cxx`: `advisories ok, bans ok, licenses ok, sources ok`.
  - La versión mínima de Rust de todas es ≤ 1.88.

## Comportamiento deseado

`CaptureReader` lee un archivo, o unos bytes en memoria, y entrega lotes con:
- los datos de los paquetes, concatenados;
- los metadatos de cada paquete;
- las interfaces nuevas que se leyeron al producir el lote.

Para cada uno de los 44 archivos del corpus:
- `FileInfo` coincide con las líneas `format`, `gzip` y `header`;
- las interfaces y los paquetes coinciden, en orden, con las líneas `interface` y `packet`;
- el final coincide con `end`: `Eof`, o `Failed` con su código y su índice de paquete.

## Alcance permitido

**Crear:**
- `rust/crates/ost-capture/Cargo.toml`;
- `src/lib.rs`, `src/error.rs`, `src/model.rs`, `src/source.rs`, `src/time.rs`, `src/pcap.rs`, `src/pcapng.rs` y `src/reader.rs`;
- `tests/corpus.rs`, `tests/limits.rs`, `tests/formats.rs`, `tests/timestamps.rs` y `tests/support/mod.rs`.

**Modificar:**
- `rust/Cargo.toml`: el miembro nuevo y `flate2` en `[workspace.dependencies]`;
- `rust/Cargo.lock`: solo con paquetes añadidos;
- `.github/workflows/rust.yml`: `tests/corpus/**` en los dos `paths:`;
- `docs/next/DEPENDENCIES.md`.

## Fuera de alcance

- `ost-ffi`, el bridge, CMake, C++ y `common/` (OST-105).
- El fuzzing (OST-104).
- `examples/scan.rs` y el rendimiento (OST-107).
- El corpus y su generador: no se tocan, son la verdad.
- **El Packet Block obsoleto (tipo 2):** se salta como bloque desconocido; OST-107 lo documenta.
- **Más instalaciones:** ninguna. La única red es la de cargo, que añade `flate2` y sus dependencias fijadas al lock.

## Diseño

### Dependencias

- **En `rust/Cargo.toml`:**
  - `members = ["crates/ost-ffi", "crates/ost-capture"]`;
  - en `[workspace.dependencies]`: `flate2 = { version = "=1.1.11", default-features = false, features = ["rust_backend"] }`.
- **En `ost-capture/Cargo.toml`:**
  - los campos de `[workspace.package]` con `.workspace = true`, como en `ost-ffi`;
  - `[lib] doctest = false`;
  - `[dependencies] flate2.workspace = true`;
  - `[lints] workspace = true`;
  - sin `[dev-dependencies]`. Los tests construyen sus capturas, y su gzip con `flate2::write::GzEncoder`.
- **`src/lib.rs`:** lleva `#![forbid(unsafe_code)]` y la cabecera GPL como comentario `//`, copiada de `rust/crates/ost-ffi/src/lib.rs:1-14`, igual que los demás `.rs` nuevos.

### API pública (la usan OST-104 y OST-105)

```rust
pub const DEFAULT_MAX_PACKET_BYTES: u32 = 262_144;       // = kMaxImportSnapLen
pub const DEFAULT_MAX_DECOMPRESSED_BYTES: u64 = 4 << 30;
pub const MAX_BLOCK_BYTES: u32 = 16 << 20;               // largest PCAPNG block accepted
pub const MAX_BATCH_PACKETS: u32 = 65_536;
pub const MAX_BATCH_BYTES: u32 = 64 << 20;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct OpenOptions { pub max_packet_bytes: u32, pub max_decompressed_bytes: u64 } // Default = the DEFAULT_*

#[derive(Clone, Copy, Debug, PartialEq, Eq)] pub enum Format { Unknown, Pcap, PcapNg }
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Header { pub version_major: u16, pub version_minor: u16, pub big_endian: bool }
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct FileInfo { pub format: Format, pub gzip: bool, pub file_size: u64, pub header: Option<Header> }

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Interface { pub section_index: u32, pub interface_id: u32, pub link_type: u32, pub snaplen: u32,
                       pub ts_base: u8, pub ts_exponent: u8, pub ts_offset_seconds: i64,
                       pub fcs_len: Option<u8>, pub name: String }
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Timestamp { pub ticks: u64, pub seconds: i64, pub nanos: u32 }
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct PacketMeta { pub packet_index: u64, pub section_index: u32, pub interface_id: u32,
                        pub captured_len: u32, pub original_len: u32,
                        pub timestamp: Option<Timestamp>, pub data_offset: u32 }

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ErrorCode { Io, NoMagic, TruncatedFileHeader, NotACapture, UnsupportedVersion,
                     TruncatedPacketHeader, TruncatedPacketData, PacketTooLarge,
                     CapturedAboveSnapLen, MalformedBlock, DecompressedLimit, CorruptCompressed,
                     OutOfMemory }
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct CaptureError { pub code: ErrorCode, pub message: String, pub packet_index: u64, pub byte_offset: u64 }
// impl Display (the message) and std::error::Error

#[derive(Clone, Debug, PartialEq, Eq)] pub enum BatchEnd { More, Eof, Failed(CaptureError) }
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Batch { pub data: Vec<u8>, pub packets: Vec<PacketMeta>, pub new_interfaces: Vec<Interface>,
                   pub file_offset: u64, pub end: BatchEnd }
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Counts { pub sections: u32, pub interfaces: u32, pub packets: u64 }

impl CaptureReader {          // CaptureReader: Send
    pub fn open(path: &Path, options: OpenOptions) -> Result<CaptureReader, CaptureError>;
    pub fn from_bytes(bytes: Vec<u8>, options: OpenOptions) -> CaptureReader;
    pub fn info(&self) -> &FileInfo;
    pub fn error(&self) -> Option<&CaptureError>;
    pub fn counts(&self) -> Counts;
    pub fn next_batch(&mut self, max_packets: u32, max_bytes: u32) -> Batch;
}
```

Los nombres de las variantes de `ErrorCode` coinciden con los del `.expect`. El test los compara con `format!("{:?}", code)`.

### Apertura y detección

- **`open` y `from_bytes` leen la cabecera en el acto,** así que `info()` queda completa enseguida.
- **`open` solo devuelve `Err` con `ErrorCode::Io`,** cuando no puede abrir el archivo o leer sus metadatos. Cualquier otro error de cabecera:
  - queda en `error()`;
  - deja en `info()` lo que se llegó a leer;
  - hace que el primer `next_batch` devuelva `Failed`, sin paquetes, con `packet_index` 0.
- **`file_size`** es el tamaño en disco; con `from_bytes`, la longitud.
- **Límites de las opciones:** `max_packet_bytes` se recorta a `MAX_BLOCK_BYTES` como mucho. `max_decompressed_bytes` solo se aplica a gzip.
- **gzip:** si los dos primeros bytes del archivo son `1f 8b`, `gzip = true` y todo lo demás se lee de `flate2::bufread::MultiGzDecoder`, que lee todos los miembros.
- **Lecturas cortas:** el lector nunca supone que un `read` llena el buffer. Una función de ayuda repite `read` hasta llenarlo o hasta el fin del stream, y devuelve cuántos bytes leyó.
- **Detección,** sobre el stream ya descomprimido:

  | Bytes leídos (hasta 4) | Resultado | `format` |
  |---|---|---|
  | menos de 2 | `NoMagic` | `Unknown` |
  | 2 o 3 | `TruncatedFileHeader` | `Unknown` |
  | `A1B2C3D4` o `A1B23C4D`, en cualquier orden de bytes (µs o ns) | PCAP | `Pcap` |
  | `0A0D0D0A` | PCAPNG | `PcapNg` |
  | cualquier otra cosa, incluido el formato modificado `A1B2CD34` | `NotACapture` | `Unknown` |

- **PCAP:**
  - necesita 24 bytes; si faltan, `TruncatedFileHeader`, con `format = Pcap` y `header = None`;
  - `header` lleva la versión y el orden de bytes;
  - si la versión no es 2.4, `UnsupportedVersion`, con `header` rellenado y sin interfaz.
  - **Interfaz sintética:** si la versión es buena, la interfaz (sección 0, id 0) sale en el primer lote:
    - `link_type` es el campo `network` entero;
    - `snaplen` es el de la cabecera;
    - la resolución es `10^6`, o `10^9` con la magia de ns;
    - `ts_offset_seconds = 0`;
    - `fcs_len = Some(2 * (network >> 29))` si `network & 0x1000_0000`, y si no `None`;
    - `name` vacío.
- **PCAPNG:**
  - **BOM:** lee la longitud y el BOM (12 bytes). Si faltan, `TruncatedFileHeader`. Un BOM `1A2B3C4D` en LE o BE fija el orden de bytes de la sección; otro valor es `NotACapture`, con `format = Unknown`.
  - **La primera SHB** se valida como cualquier bloque (ver abajo). Si está incompleta, es `TruncatedFileHeader`, no `TruncatedPacketData`.
  - **Versión:** una versión mayor distinta de 1 es `UnsupportedVersion`. `header` es la versión y el orden de bytes de la primera SHB.

### Lectura de registros y bloques

Toda la aritmética es comprobada (`checked_*` o `saturating_*`), y toda lectura de campos usa `get(..)` más `from_le_bytes`/`from_be_bytes`: lo exigen los lints del workspace. `byte_offset` es la posición del comienzo del registro o bloque en el stream descomprimido. `packet_index` es el número de paquetes válidos anteriores.

**Registro PCAP:**
1. **Cabecera de 16 bytes:** 0 bytes es `Eof`; de 1 a 15 bytes, `TruncatedPacketHeader` con el mensaje `Truncated packet header`.
2. **`caplen > max_packet_bytes`:** `PacketTooLarge`, con `Captured length {caplen} exceeds the maximum of {max} bytes`.
3. **`snaplen != 0 && caplen > snaplen`:** `CapturedAboveSnapLen`, con `captured length {caplen} exceeds the snapshot length {snaplen}`.
4. **`caplen` bytes:** si faltan, `TruncatedPacketData`, con `Truncated packet data ({leídos} of {caplen} bytes)`.
5. **Tiempo:** `ticks = ts_sec * units + ts_frac`, sin validar `ts_frac`, como el importador actual. `origlen` no se valida.

**Bloque PCAPNG**, tras la primera SHB:
1. **Tipo y longitud (8 bytes):** 0 bytes es `Eof`; de 1 a 7 bytes, `TruncatedPacketHeader`.
2. **Una SHB nueva:**
   - lee 4 bytes más, el BOM; si faltan, `TruncatedPacketData`; un BOM no válido es `MalformedBlock`;
   - la longitud se reinterpreta con el orden de bytes nuevo;
   - la sección siguiente empieza con su tabla de interfaces vacía.
3. **Longitud no válida:** `len < 12`, `len % 4 != 0` o `len > MAX_BLOCK_BYTES` es `MalformedBlock`, sin reservar memoria. Eso cubre `pcapng-bad-block-length` (13) y `0xFFFF_FFF0`.
4. **El resto del bloque:** si falta, `TruncatedPacketData` con `Truncated packet data ({leídos} of {len} bytes)`. Si la longitud final no es igual a la inicial, `MalformedBlock`.
   - Los bloques que se saltan se descartan sin guardarlos.
   - Los demás se leen en un buffer reutilizable que crece con `try_reserve`. Un fallo de reserva es `OutOfMemory`, nunca un abort.
5. **Según el tipo:**
   - **SHB (`0x0A0D0D0A`):**
     - el cuerpo mide ≥ 16 bytes, o es `MalformedBlock`;
     - una versión mayor distinta de 1 es `UnsupportedVersion`;
     - incrementa `section_index`.
   - **IDB (1):**
     - el cuerpo mide ≥ 8 bytes: `linktype` (u16), un campo reservado (u16) y `snaplen`;
     - **opciones:** son TLV (código u16, longitud u16 y valor con relleno a 4 bytes) y terminan en el código 0 o al acabar el cuerpo. Una opción que se sale del cuerpo es `MalformedBlock`;
     - **opciones que se leen:**
       - `if_name` (2): `name`, en UTF-8 con sustitución de bytes no válidos;
       - `if_tsresol` (9): el primer byte;
       - `if_fcslen` (13): el primer byte;
       - `if_tsoffset` (14): solo si mide 8 bytes, como `i64` en el orden de bytes de la sección;
       - las demás se ignoran;
     - **resolución:** sin bit alto, `10^v` con `v ≤ 19`; con bit alto, `2^(v & 0x7F)` con exponente ≤ 63; si no, `MalformedBlock`. Sin la opción, `10^6`;
     - la interfaz se añade a la tabla de su sección y al lote en curso.
   - **EPB (6):**
     - el cuerpo mide ≥ 20 bytes;
     - un `if_id` que no está en la tabla de la sección es `MalformedBlock`;
     - `caplen > cuerpo − 20` es `MalformedBlock`;
     - después, `PacketTooLarge` y `CapturedAboveSnapLen` (con el `snaplen` de la interfaz), como en PCAP;
     - `ticks = (ts_high << 32) | ts_low`;
     - **los datos son los `caplen` primeros bytes, sin el relleno.**
   - **SPB (3):**
     - necesita la interfaz 0 de la sección; si no está, `MalformedBlock`;
     - el cuerpo mide ≥ 4 bytes;
     - `captured_len = min(origlen, cuerpo − 4, snaplen si snaplen != 0)`;
     - `PacketTooLarge` si supera `max_packet_bytes`;
     - `timestamp = None`.
   - **Cualquier otro tipo** (NRB, ISB, custom, Packet Block obsoleto, desconocido): se salta.

### Tiempos (`src/time.rs`)

- `units` es `10^e` o `2^e` y siempre cabe en un `u64`.
- `seconds = i64::try_from(ticks / units)?.checked_add(offset)?`. Si no cabe, es `MalformedBlock`, en el paquete.
- `nanos = ((ticks % units) as u128 * 1_000_000_000 / units as u128)`, truncado. Siempre es < 10^9.
- Estas reglas son las de `README.md:52-55`.

### gzip y límites (`src/source.rs`)

- **Bytes comprimidos:** un lector que cuenta los bytes leídos del archivo en disco va dentro del `BufReader` que lee `MultiGzDecoder`. `file_offset` se lee con `get_ref()`, sin `Rc`, para que `CaptureReader` sea `Send`. Sin gzip, `file_offset` cuenta los bytes del archivo.
- **`DecompressedLimit`:** otro lector cuenta los bytes que entrega el decodificador. Si la suma pasa de `max_decompressed_bytes`, devuelve un error propio, que se reconoce con `downcast` y se convierte en `DecompressedLimit` (`Decompressed data exceeds the limit of {n} bytes`).
- **Cualquier otro error de lectura con gzip** es `CorruptCompressed` (`Corrupt gzip data: {error}`). Con eso:
  - un gzip truncado no se confunde con un paquete truncado;
  - `trunc.pcap.gz` y `bad-crc.pcap.gz` dan `CorruptCompressed 3`.
- **Sin gzip,** un error de lectura es `Io`.

### Lotes (`next_batch`)

- **Recortes:** `max_packets` se recorta a `1..=MAX_BATCH_PACKETS`, y `max_bytes` a `[max_packet_bytes, MAX_BATCH_BYTES]`. Así un paquete siempre cabe en un lote.
- **Fin del lote:** el lote termina al llegar a `max_packets` (`More`), o cuando el paquete siguiente no cabe en `max_bytes` (`More`). En ese caso el paquete leído queda pendiente para el lote siguiente: no se pierde ni se relee.
- **Otros finales:** también termina con `Eof` o con `Failed`. Con `Failed`, el lote trae los paquetes válidos anteriores al error.
- **Después de `Failed`,** cada llamada devuelve `Failed` con el mismo error y sin datos. **Después de `Eof`,** cada llamada devuelve `Eof` vacío.
- **`data`:** se reserva con `try_reserve`. `data_offset` es la posición del paquete en `data`.
- **`new_interfaces`:** las interfaces leídas al producir el lote, en orden.

## Interfaces y compatibilidad

- No hay superficie C++ ni FFI en esta tarea. La API de arriba la consumen OST-104 (`from_bytes`, `next_batch`) y OST-105, que la traduce al contrato del bridge:
  - `Format::Unknown` es el 0 del contrato;
  - `header` da `version_*` y `big_endian`;
  - `OutOfMemory` es un valor nuevo, el 14, que OST-105 añade al enum del bridge.
- `ostinato.exe`, `drone.exe` y el build de CMake no cambian: Corrosion solo importa `ost-ffi` (`cmake/OstRust.cmake:28-32`).
- Protobuf, sesiones y PCAP del importador actual: sin cambios.

## Dependencias y licencia

| Crate | Versión | Licencia | Tipo | Notas |
|---|---|---|---|---|
| `flate2` | 1.1.11 (`=`) | MIT OR Apache-2.0 | directa | `default-features = false`, `rust_backend` |
| `miniz_oxide` | 0.9.1 | MIT OR Zlib OR Apache-2.0 | transitiva | backend Rust puro |
| `adler2` | 2.0.1 | 0BSD OR MIT OR Apache-2.0 | transitiva | |
| `simd-adler32` | 0.3.10 | MIT | transitiva | usa `unsafe` con SIMD y detección en tiempo de ejecución; lo exige la feature `simd` que activa `flate2` |
| `crc32fast` | 1.5.6 | MIT OR Apache-2.0 | transitiva | |
| `cfg-if` | 1.0.x | MIT OR Apache-2.0 | transitiva | |

Ninguna se enlaza en un ejecutable hasta OST-105: por ahora solo las usa `cargo test`. La lista de licencias permitidas no cambia.

## Desviaciones del plan (las aprueba el usuario con este brief)

1. **Lector propio en lugar de `pcap-parser`.** Lo decidió el usuario el 2026-12-10; ver arriba.
2. **`FileInfo`:** `format` es `Format::Unknown | Pcap | PcapNg`, y `header: Option<Header>` sustituye a los campos de versión sueltos. Hace falta para los `.expect` con `format unknown` o sin línea `header`.
3. **`open`** solo falla con `Io`. Los errores de formato van por `error()` y por el primer lote, como pide el contrato de OST-105. Por eso se añade `error()`.
4. **`ErrorCode::OutOfMemory`,** para los fallos de `try_reserve`.
5. **`max_bytes` sube hasta `max_packet_bytes`,** así que un paquete siempre cabe. El test `single_packet_larger_than_max_bytes_comes_alone` del plan pasa a llamarse `max_bytes_is_raised_to_max_packet_bytes`.
6. **Resolución de tiempo:** `units` debe caber en `u64` (decimal ≤ 19, binario ≤ 63) en lugar de "128 bits". La aritmética sigue siendo de 128 bits.
7. **`tests/corpus.rs`** compara por partes: cabecera, lista de interfaces, lista de paquetes y `end`. Un lote no conserva el orden entre una IDB y los paquetes de otra interfaz del mismo lote.
8. **`rust.yml`** se dispara también con `tests/corpus/**`.

## Tests

Primero el rojo: los tests escritos antes que el código, con `cargo test -p ost-capture` fallando (no compila o falla). Guarda esa salida.

**`tests/support/mod.rs`:**
- FNV-1a 64;
- constructores en memoria de PCAP (LE/BE, µs/ns, versión, `network`, `snaplen`, registros con cualquier `caplen` y datos) y de PCAPNG (SHB LE/BE, IDB con opciones, EPB, SPB, bloques crudos);
- gzip con `flate2::write::GzEncoder`;
- el lector de `.expect` y la ruta del corpus: `concat!(env!("CARGO_MANIFEST_DIR"), "/../../../tests/corpus")`.

**`tests/corpus.rs`:**
- **`corpus_matches_expectations`:** para cada `*.expect` de primer nivel (deben ser 44, y el test lo comprueba), abre la captura con `OpenOptions::default()`, la lee con lotes `(7, 300_000)` y compara:
  - `format`, `gzip` y `header` con `info()`;
  - cada línea `interface` con las interfaces recibidas, en orden (`fcs=-1` es `None`);
  - cada línea `packet` con su `PacketMeta`: `ts=none` es `None`, y `fnv` es el de `data[off..off+caplen]`;
  - `end` con el final.

  El fallo nombra el archivo y la primera línea distinta.
- **`batch_shape_does_not_change_the_result`:** con los lotes `(1, 0)`, `(7, 300_000)` y `(65_536, u32::MAX)`, cada archivo da las mismas interfaces, paquetes, bytes y final.

**`tests/limits.rs`:**
- **`batch_respects_limits`:** 10 000 paquetes de 1500 bytes y `max_packet_bytes = 2000`, con lotes `(100, 65_536)`. En cada lote, `packets.len() <= 100` y `data.len() <= 65_536`; al final, la concatenación es igual a la entrada.
- **`max_bytes_is_raised_to_max_packet_bytes`:** `max_bytes = 100`, `max_packet_bytes = 2000` y paquetes de 1500 dan un paquete por lote y ninguno perdido.
- **`pending_packet_is_not_lost`:** un lote que se corta por bytes y el lote siguiente empieza con el paquete que no cupo.
- **`packet_above_max_packet_bytes_fails`:** 262 145 bytes dan `Failed(PacketTooLarge)` con `packet_index == 0`.
- **`gzip_multi_member_reads_all_members`:** dos miembros cortados a mitad de un paquete dan 6 paquetes.
- **`gzip_bomb_stops_at_limit`:** una cabecera PCAP válida y 64 MiB de registros con datos a cero, con `max_decompressed_bytes = 1 << 20`, dan `Failed(DecompressedLimit)`, y la suma de `captured_len` leídos es ≤ 1 MiB.
- **`gzip_truncated_is_corrupt`** y **`gzip_bad_crc_is_corrupt`:** `Failed(CorruptCompressed)`, nunca `Eof`.
- **`huge_block_is_rejected_without_allocating`:** una longitud de bloque `0xFFFF_FFF0` da `MalformedBlock`.
- **`failed_is_sticky`** y **`eof_is_sticky`:** tres llamadas más devuelven lo mismo, sin datos.
- **`reader_is_send`:** `fn assert_send<T: Send>() {}` con `CaptureReader`.

**`tests/formats.rs`:**
- **`truncation_errors_match_legacy_categories`:**

  | Entrada | Resultado |
  |---|---|
  | 1 byte | `NoMagic` |
  | 3 bytes | `TruncatedFileHeader`, `format Unknown` |
  | 10 bytes de un PCAP | `TruncatedFileHeader`, `format Pcap` |
  | la cabecera y 8 bytes | `TruncatedPacketHeader` |
  | datos cortados | `TruncatedPacketData`, con `message == "Truncated packet data (40 of 100 bytes)"` |

- **`unsupported_pcap_version`:** versión 2.3 da `UnsupportedVersion`, `header` con `2.3` y ninguna interfaz.
- **`captured_above_snaplen`:** con `snaplen` 64, un paquete de 70 da error. Con `snaplen` 0 no se comprueba.
- **`pcapng_padding_not_in_data`:** con `caplen` 61, `data` mide 61 bytes y son los escritos.
- **`spb_has_no_timestamp`:** `timestamp == None` y `captured_len` según la regla del `min`.
- **`interface_ids_are_per_section`** y **`unknown_interface_is_malformed`**.
- **`option_past_block_is_malformed`.**
- **`interface_name_from_if_name`.**
- **`unicode_path`:** el corpus `pcap-le-usec.pcap`, copiado a `std::env::temp_dir()` con el nombre `ost-capture-<pid>-captura ñ 日本.pcap`, se abre con `open` y da 3 paquetes. Después se borra.
- **`from_bytes_matches_open`.**
- **`same_input_same_output`** (Anexo C CAP-009): dos lecturas completas dan `Vec<Batch>` iguales.

**`tests/timestamps.rs`:**
- **`tsresol_binary_and_offset`:** `ticks = 3·2^20 + 2^19` con `if_tsoffset = 100` da `seconds == 103` y `nanos == 500_000_000`.
- **`big_endian_tsoffset`:** el mismo resultado en una sección big-endian; es el fallo de `pcap-parser`.
- **`negative_tsoffset`.**
- **`decimal_resolution_limits`:** el exponente 19 es válido; el 20 es `MalformedBlock`.
- **`binary_resolution_limits`:** el exponente 63 es válido; el 64 es `MalformedBlock`.
- **`seconds_overflow_is_malformed`:** resolución `10^0` y `ticks = u64::MAX`.
- **`pcap_nsec_ticks`.**

## Comandos

En Windows, en PowerShell, desde el worktree y con `%USERPROFILE%\.cargo\bin` en `PATH`:

```powershell
$env:CARGO_TARGET_DIR = "out/cargo/windows"
cargo check --manifest-path rust/Cargo.toml -p ost-capture     # una vez, sin --locked: añade al lock solo lo nuevo
git diff rust/Cargo.lock                                        # solo paquetes añadidos
cargo fmt --manifest-path rust/Cargo.toml --all -- --check
cargo clippy --manifest-path rust/Cargo.toml --workspace --all-targets --locked -- -D warnings
cargo test --manifest-path rust/Cargo.toml --workspace --locked
cargo deny --manifest-path rust/Cargo.toml check
cargo tree --manifest-path rust/Cargo.toml --locked -e normal -p ost-capture --prefix none --format '{p} {l}'
```

Después, el build de CMake, que no debe cambiar (dev shell, Qt y `.cargo\bin` en `PATH`, como en OST-101): `cmake --build --preset msvc-release` y `ctest --preset msvc-release`.

En WSL, con `bash -l` y `CARGO_TARGET_DIR=out/cargo/linux`:
- `cargo clippy ... -- -D warnings`, `cargo test ... --locked` y `cargo deny ... check`;
- `cmake --build --preset linux-release` y `ctest --preset linux-release`.

## Criterios de aceptación

- [ ] El rojo está registrado, con su salida.
- [ ] `corpus_matches_expectations`: 44 de 44 archivos, en Windows y en WSL.
- [ ] Todos los tests de `tests/*.rs` y los unitarios pasan: `cargo test` con `test result: ok` en cada binario, en Windows y en WSL. El informe da la lista de tests y su número.
- [ ] fmt sin salida, clippy `-D warnings` sin avisos y `cargo deny check` con `advisories ok, bans ok, licenses ok, sources ok`, en Windows y en WSL.
- [ ] `#![forbid(unsafe_code)]` en `ost-capture`, y ningún `allow` de lints del workspace fuera de los tests.
- [ ] `git diff rust/Cargo.lock` solo añade `ost-capture`, `flate2`, `miniz_oxide`, `adler2`, `simd-adler32`, `crc32fast` y `cfg-if`. No cambia ninguna versión existente.
- [ ] `ctest --preset msvc-release` y `ctest --preset linux-release`: 37 de 37 cada uno.
- [ ] `docs/next/DEPENDENCIES.md`: una fila por crate de la tabla de arriba, con versión, licencia y "not linked until OST-105", sacadas de `cargo tree`.
- [ ] `git diff --check` limpio; sin archivos fuera del alcance; sin datos personales ni rutas de usuario.

## Riesgos y rollback

- **Una regla del lector contradice un `.expect`:** el `.expect` manda, salvo que sea un error del generador. En ese caso, BLOCKED con la evidencia: no se cambia el corpus.
- **Un lint del workspace choca con un patrón necesario:** se reescribe el código. No se añade `allow` fuera de los tests sin Opus.
- **`cargo check` cambia versiones existentes del lock:** se descarta y se informa.
- **El `simd-adler32` con `unsafe`** queda para el fuzzing de OST-104, que lee gzip.
- **Rollback:** revertir el commit de la tarea.

## Rust y FFI

- **Crates y versiones:** `flate2 =1.1.11`. El `Cargo.lock` lo revisa Opus.
- **Licencias nuevas:** ninguna fuera de la lista. `cargo deny check` sobre la prueba con `cxx`, `pcap-parser` y `flate2`: ok.
- **Superficie del bridge:** ninguna en esta tarea.
- **`unsafe`:** ninguno (`forbid`). El de `simd-adler32` es de una dependencia.
- **Límites:**
  - un paquete, como mucho `max_packet_bytes` (recortado a 16 MiB);
  - un bloque, 16 MiB;
  - un lote, 64 MiB y 65 536 paquetes;
  - lo descomprimido, `max_decompressed_bytes`.
- **Comandos cargo:** los de arriba, con `CARGO_TARGET_DIR` por plataforma.
- **Builds:** `msvc-release` y `linux-release`. Debug y las otras configuraciones de Linux no hacen falta: ni C++ ni `ost-ffi` cambian.

## Adenda de la revisión de Opus (ronda 1: FAIL)

**Fallo:** el número de interfaces no tiene límite.
- Un PCAPNG formado solo por IDB de 20 bytes hace que un único `next_batch` lea el archivo entero.
- `NgState::interfaces` y `new_interfaces` crecen con el archivo, cada uno con su copia de cada interfaz.
- Cada `if_name` puede medir hasta casi `MAX_BLOCK_BYTES`.
- Con un gzip de 4 GiB descomprimidos, eso supera los 8 GiB de memoria. En Linux, con overcommit, `try_reserve` no lo detiene.
- Contradice la memoria acotada de este brief (CAP-005).

**Corrección**, dentro del alcance de este brief:
1. **Tope de interfaces:**
   - `pub const MAX_INTERFACES: u32 = 65_536;` en `model.rs`, exportada en `lib.rs`;
   - es el número de interfaces de todo el archivo, en todas las secciones (`counts.interfaces`);
   - la IDB que lo superaría es `MalformedBlock`, con `Too many interfaces (limit 65536)`, y no se añade.
2. **Tope del nombre:**
   - `pub const MAX_INTERFACE_NAME_BYTES: usize = 256;`, exportada;
   - `if_name` se recorta a ese número de bytes antes de `from_utf8_lossy`. Un carácter partido al final queda como U+FFFD.
3. **Mensaje:** la primera SHB incompleta da `TruncatedFileHeader` con el mensaje `Truncated file header`, no `Truncated packet data (...)`.
4. **Tests nuevos:**
   - `too_many_interfaces_is_malformed`, en `tests/formats.rs`:
     - con 65 536 IDB mínimas y un EPB de la interfaz 65 535, se lee el paquete, el final es `Eof` y `counts().interfaces == 65_536`;
     - con 65 537 IDB, el resultado es `Failed(MalformedBlock)`, con `packet_index == 0`.
   - `interface_name_is_capped`: un `if_name` de 1000 bytes ASCII da `name.len() == 256`.
   - `truncated_first_shb_message`: una primera SHB cortada da `TruncatedFileHeader`, y su mensaje es `Truncated file header`.

Fuera de esta corrección: un archivo con muchos bloques que se saltan sigue leyéndose en un solo `next_batch`, sin crecer en memoria. La granularidad de la cancelación es cosa de OST-106.

## Aprobaciones

- Revisión de Opus: aprobada.
- Aprobación del usuario: aprobada el 2026-12-10 ("Sí, apruebo"), con `flate2` y las desviaciones 1 a 8.
