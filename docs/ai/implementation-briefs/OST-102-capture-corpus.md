# Brief de implementación — OST-102: corpus de capturas y referencias del importador actual

- **Plan:** `docs/superpowers/plans/2026-12-10-ostinato-next-fase2-rust-capture.md`, tarea OST-102 (Fase 2, Rust Capture Core en Preview).
- **Riesgo (§34.7):** bajo. Solo añade tests, datos de prueba, un generador en Python y un paso de CI; no cambia código de producción.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase2`, rama `worktree-next-fase2`, base `70a27f5`.

## Objetivo
Un corpus sintético y determinista de 44 capturas en `tests/corpus/`:
- 23 PCAP, 16 PCAPNG y 5 gzip;
- cada una con su `.expect`, la verdad del generador que OST-103 usará para el lector Rust;
- y cada una con su referencia del importador actual en `tests/corpus/legacy/<captura>.txt`.

`tst_capturecorpus` comprueba que el importador actual sigue dando esas referencias, y `make_corpus.py --check` que el corpus versionado es el que produce el generador.

## Comportamiento actual (evidencia del scout)
- `common/pcapfileformat.cpp:116-120`: lee 2 bytes con `peek`. Con menos, "Unable to read magic from %1" (`:589-590`). Con `1f 8b`, descomprime.
- `:135-151`: `gzip -d -c <archivo>` con `OstProtoLib::gzipPath()`, a un `QTemporaryFile`.
  - **No comprueba el código de salida**: un gzip truncado o con CRC mala se importa con lo que gzip haya escrito.
  - Si gzip no arranca: "Unable to start gzip. Check path in Preferences.".
- `:194-219` y `:612-638`: si la magia no es PCAP, ejecuta `tshark -r<archivo> -Fnsecpcap -w<temporal>` con `OstProtoLib::tsharkPath()`, sobre el archivo original (también si es `.gz`).
  - **No comprueba el código de salida.**
  - Si tshark no arranca, el error se sustituye por "Unable to convert %1 to standard PCAP format" (`:215`).
  - Tras convertir, una magia todavía incorrecta da "%1 is not a valid PCAP file" (`:566-567`).
- `:226-244`: la cabecera incompleta da "%1 is too short" (`:570-571`). Las otras comprobaciones son la versión 2.4 (`:236-238`) y DLT 1 (`:242`), con "non-ethernet encapsulation (%2)".
- `:486-542`, el bucle:
  - `readPacket()` rechaza `inclLen > kMaxImportSnapLen` (262144) antes de leer los datos (`:660-664`); después se comprueba `inclLen > snapLen` si `snapLen != 0` (`:500`);
  - el stream lleva HexDump con `pad_until_end=false` (`:510-511`), `stream_id` desde 1 (`:513`), `is_enabled` (`:514`), `frame_len = inclLen + 4` (`:515`) y `num_packets = 1` (`:517`);
  - la tasa se calcula como `double(kXsecsInSec)/delta` si `delta > 0` (`:529-530`), y el `control` completo se copia al stream anterior (`:532-533`).
- `common/ostprotolib.cpp:22-35`: las rutas de tshark, gzip, diff y awk están vacías hasta `setExternalApplicationPaths(tshark, gzip, diff, awk)`. Ningún test las fija.
- `tests/tst_pcapimport.cpp`:
  - `:110-116`: `fmt.setImportOptions({{"ViaPdml", false}, {"DoDiff", false}})` y `fmt.open(path, streams, error)`, síncrono;
  - `:71-75`: `OstProtocolManager = new ProtocolManager()`;
  - `:365`: `QTEST_GUILESS_MAIN`.
- `tests/CMakeLists.txt`:
  - `:4-12`: `ost_add_test(name SOURCES LIBS INCLUDES)`;
  - `:45-50`: así se registra `tst_pcapimport`;
  - hay 35 tests y ninguno lee datos del árbol fuente.
- `.gitattributes:2`: `* text=auto eol=lf`. `:12`: `*.pcap binary`; no hay reglas para `*.pcapng` ni `*.gz`.
- `.github/workflows/linux.yml:35`: Checkout; `:40-48`: paquetes; `:75-76`: ctest. Ningún workflow usa Python.
- `packaging/make_sbom.py:1-14`: la cabecera GPL con `#`, el docstring y solo la biblioteca estándar. Ese es el estilo del generador.

**Herramientas en este PC** (comprobado el 2026-12-10). Ninguna de las tres está en el `PATH`:
- `tshark` 5.0.0: `C:\Program Files\Wireshark\tshark.exe`;
- GNU `gzip` 1.15 y `awk` 5.4.2: `C:\Program Files\Git\usr\bin`;
- en WSL, `gzip` y `awk`, sin `tshark`.

## Comportamiento deseado

### 1. `tools/capture-corpus/make_corpus.py` (nuevo)
- Python ≥ 3.10, solo la biblioteca estándar, cabecera GPL con `#` como `packaging/make_sbom.py:1-14`, sin shebang, docstring con el uso.
- `--out DIR` escribe las 44 capturas y sus 44 `.expect`.
- `--check DIR` las genera en memoria y compara byte a byte con `DIR`.
  - Informa de las que faltan, difieren o sobran (solo `*.pcap`, `*.pcapng`, `*.gz` y `*.expect` del primer nivel; `README.md` y `legacy/` se ignoran).
  - Sale con 0 si todo coincide y con 1 si no.
- **gzip escrito por el propio generador, sin el módulo `gzip` ni `zlib.compress`**, para que los bytes no dependan de la versión de zlib: Python 3.14 en Windows usa zlib-ng y Ubuntu, zlib.
  - Cada miembro lleva `1f 8b 08`, FLG 0, MTIME 0, XFL 0 y OS 255.
  - Después, el deflate, CRC32 (`zlib.crc32`, determinista) e ISIZE, en little endian.
  - Hay dos codificadores deflate:
    - **stored** (BTYPE 00): bloques de hasta 65535 bytes, el último con BFINAL;
    - **fijo de solo literales** (BTYPE 01): un único bloque final. Los literales 0-143 usan 8 bits (`0x30 + v`) y 144-255 usan 9 bits (`0x190 + v - 144`); el fin de bloque es el código 256, 7 bits a 0. Los códigos Huffman se escriben empezando por su bit más significativo, y la cabecera del bloque, como número, por el menos significativo.
- **Autocomprobaciones** que paran el generador con `SystemExit` y un mensaje (nunca con `assert`, que `-O` quita):
  - para los gzip válidos, `gzip.decompress(bytes) == contenido`;
  - para `trunc.pcap.gz` y `bad-crc.pcap.gz`, `gzip.decompress` lanza una excepción.
- No hace falta `--large`: pasa a OST-107.

### 2. Contenido del corpus

**Valores comunes:**
- Bytes de un paquete de longitud `n` con índice `i` en su archivo: una cabecera Ethernet `02:00:00:00:00:01` ← `02:00:00:00:00:02`, ethertype `0x88B5`, y luego el byte `j` vale `(j*13 + i*37 + 0x5A) & 0xFF`, con `j` desde 14. Si `n < 14`, son los primeros `n` bytes de esa trama.
- `T = 1_700_000_000` s.
- "std3" son tres paquetes de 60, 70 y 1514 bytes en `T + {0, 1000, 3000}` µs (o los mismos instantes en ns).
- **PCAP:** versión 2.4, thiszone 0, sigfigs 0, snaplen 65535 y network 1, salvo que se diga otra cosa; magia `a1b2c3d4` (µs) o `a1b23c4d` (ns).
- **PCAPNG:**
  - SHB con BOM `1A2B3C4D`, versión 1.0, longitud de sección −1 y sin opciones;
  - IDB con link 1 y snaplen 0, salvo otra indicación, y las opciones que se digan, con `opt_endofopt` si hay alguna;
  - EPB con datos rellenos a 4 bytes y sin opciones.

| Captura | Contenido | Final en `.expect` |
|---|---|---|
| `pcap-le-usec.pcap` | LE, µs, std3 | `end eof` |
| `pcap-be-usec.pcap` | BE, µs, std3 | `end eof` |
| `pcap-le-nsec.pcap` | LE, ns, std3 | `end eof` |
| `pcap-be-nsec.pcap` | BE, ns, std3 | `end eof` |
| `pcap-empty.pcap` | solo la cabecera | `end eof` |
| `pcap-caplen-lt-origlen.pcap` | snaplen 96; caplen 60, 70 y 96, origlen 1514; tiempos de std3 | `end eof` |
| `pcap-equal-ts.pcap` | 3 × 60 bytes en `T + {0, 0, 500}` µs | `end eof` |
| `pcap-decreasing-ts.pcap` | 3 × 60 bytes en `T + {10, 5, 6}` s | `end eof` |
| `pcap-zero-length-packet.pcap` | 60, 0 y 60 bytes en `T + {0, 1000, 2000}` µs | `end eof` |
| `pcap-max-packet.pcap` | snaplen 262144; un paquete de 262144 bytes | `end eof` |
| `pcap-over-max.pcap` | snaplen 0; 60 bytes y luego 262145 bytes, con todos sus datos | `end error PacketTooLarge 1` |
| `pcap-linktype-105.pcap` | network 105, std3 | `end eof` (el lector no juzga el linktype) |
| `pcap-version-2-3.pcap` | versión 2.3, std3 | `end error UnsupportedVersion 0` |
| `pcap-fcs-flag.pcap` | network `0x50000001` (bit F y 2 palabras de FCS), std3 | `end eof`; `interface` con `link=1342177281 fcs=4` |
| `pcap-snaplen-zero.pcap` | snaplen 0, std3 | `end eof` |
| `pcap-snaplen-huge.pcap` | snaplen `0xFFFFFFFF`, std3 | `end eof` |
| `pcap-incl-above-snaplen.pcap` | snaplen 64; 60 y 70 bytes | `end error CapturedAboveSnapLen 1` |
| `pcap-trunc-file-header.pcap` | los 10 primeros bytes de `pcap-le-usec.pcap` | `end error TruncatedFileHeader 0` |
| `pcap-trunc-packet-header.pcap` | cabecera, el paquete de 60 bytes y 8 bytes de la cabecera del siguiente | `end error TruncatedPacketHeader 1` |
| `pcap-trunc-packet-data.pcap` | cabecera, 60 bytes, y una cabecera de registro con caplen y origlen 100 seguida de 40 bytes | `end error TruncatedPacketData 1` |
| `pcap-trailing-bytes.pcap` | `pcap-le-usec.pcap` y un byte `00` | `end error TruncatedPacketHeader 3` |
| `pcap-1-byte.pcap` | el byte `d4` | `format unknown`; `end error NoMagic 0` |
| `pcap-2-bytes.pcap` | los bytes `d4 c3` | `format unknown`; `end error TruncatedFileHeader 0` |
| `pcapng-le-single.pcapng` | SHB LE, IDB sin opciones (µs), std3 en EPB | `end eof` |
| `pcapng-be-single.pcapng` | lo mismo en BE | `end eof` |
| `pcapng-multi-section.pcapng` | sección 0 LE: IDB, 60 y 70 bytes en `T + {0, 1000}` µs; sección 1 BE: IDB, 80 y 90 bytes en `T + {3000, 6000}` µs | `end eof`; paquetes de las secciones 0, 0, 1 y 1, todos de la interfaz 0 |
| `pcapng-multi-interface.pcapng` | IDB0 en µs, IDB1 con `if_tsresol=9`. EPB: if0 60 bytes en T s; if1 70 bytes en T s + 500 000 ns; if0 80 bytes en T s + 1000 µs; if1 90 bytes en T s + 2 000 000 ns | `end eof` |
| `pcapng-tsresol-binary.pcapng` | IDB con `if_tsresol=0x94` (2^-20); EPB de 60 bytes con ticks `3·2^20 + 2^19` y de 70 bytes con `4·2^20` | `end eof`; `sec=3 ns=500000000` y `sec=4 ns=0` |
| `pcapng-tsoffset.pcapng` | IDB con `if_tsoffset=100`; EPB de 60 bytes con ticks 1 000 000 y de 70 bytes con 1 500 000 | `end eof`; `sec=101 ns=0` y `sec=101 ns=500000000` |
| `pcapng-spb.pcapng` | IDB con snaplen 64; SPB con origlen 60 y 60 bytes; SPB con origlen 100 y 64 bytes | `end eof`; caplen 60 y 64, `ts=none sec=0 ns=0` |
| `pcapng-unknown-blocks.pcapng` | SHB, IDB, NRB (registro IPv4 `192.0.2.1` → "host.example" y fin), EPB de 60 bytes, ISB de la interfaz 0, custom `0x00000BAD` (PEN 32473 y 4 bytes), bloque de tipo `0x00000F0F` (8 bytes de cuerpo), EPB de 70 bytes | `end eof`, 2 paquetes |
| `pcapng-odd-lengths.pcapng` | EPB de 61 y 63 bytes | `end eof` |
| `pcapng-fcslen.pcapng` | IDB con `if_fcslen=4`; EPB de 64 y 74 bytes | `end eof`; `fcs=4` |
| `pcapng-linktype-105-unused.pcapng` | IDB0 link 1, IDB1 link 105; std3 en if0 | `end eof` |
| `pcapng-linktype-105-used.pcapng` | IDB0 link 1, IDB1 link 105; EPB if0 de 60 bytes, if1 de 70 bytes e if0 de 1514 bytes | `end eof` |
| `pcapng-bad-block-length.pcapng` | SHB, IDB, EPB de 60 bytes, y un bloque de tipo 6 con longitud total 13 seguido de 20 bytes a 0 | `end error MalformedBlock 1` |
| `pcapng-trunc-block.pcapng` | SHB, IDB, EPB de 60 bytes, y el EPB de 70 bytes cortado tras sus 20 primeros bytes | `end error TruncatedPacketData 1` |
| `pcapng-unknown-interface.pcapng` | SHB, IDB, EPB if0 de 60 bytes y EPB if3 de 70 bytes | `end error MalformedBlock 1` |
| `pcapng-not-a-capture.pcapng` | el texto ASCII `This is not a capture file.\n` | `format unknown`; `end error NotACapture 0` |
| `pcap-le-usec.pcap.gz` | `pcap-le-usec.pcap` en un miembro, deflate fijo | igual que el original, con `gzip yes` |
| `pcapng-le-single.pcapng.gz` | `pcapng-le-single.pcapng` en un miembro, stored | igual que el original, con `gzip yes` |
| `multi-member.pcap.gz` | PCAP LE µs con 6 paquetes de 60, 70, 80, 90, 100 y 110 bytes en `T + i·1000` µs. Miembro 1 (fijo): hasta 30 bytes dentro de los datos del paquete 1; miembro 2 (stored): el resto | `end eof`, 6 paquetes |
| `trunc.pcap.gz` | `pcap-le-usec.pcap.gz` sin sus 4 últimos bytes (ISIZE) | los 3 paquetes y `end error CorruptCompressed 3` |
| `bad-crc.pcap.gz` | `pcap-le-usec.pcap.gz` con el campo CRC32 XOR `0xFFFFFFFF` | los 3 paquetes y `end error CorruptCompressed 3` |

### 3. Formato `.expect`
Texto en UTF-8 con `\n`, en el orden del archivo:

```
format pcap|pcapng|unknown
gzip yes|no
header version=<major>.<minor> endian=le|be
interface <section> <id> link=<u32> snaplen=<u32> ts=<base>^<exp> offset=<i64> fcs=<i16>
packet <index> <section> <id> caplen=<u32> origlen=<u32> ts=<ticks>|none sec=<i64> ns=<u32> fnv=<16 hex en minúsculas>
end eof
end error <Código> <packet_index>
```

**Cuándo aparece cada línea:**
- `header` solo si se leyó la cabecera PCAP o el primer SHB: versión y orden de bytes del primero.
- `interface`, donde aparece la IDB. En PCAP, justo tras `header`: sección 0, id 0, `ts=10^6` o `10^9`, `offset=0`.
- `packet`, solo para paquetes válidos. `index` es global y empieza en 0; un SPB es de la interfaz 0 de su sección.
- `end`, siempre la última línea.

**Valores de los campos:**
- `link` es el valor crudo: en PCAP, el campo `network` entero.
- `fcs` es la longitud de FCS en bytes, o −1 si no se declara:
  - en PCAP, si el bit F (`0x10000000`) está puesto, vale 2 × los bits 29-31;
  - en PCAPNG, `if_fcslen`.
- `ts` en la IDB: `if_tsresol` con el bit alto a 0 es `10^v`, con el bit alto a 1 es `2^(v & 0x7F)`; sin la opción, `10^6`.
- En `packet`:
  - `ts` son los ticks tal como están: en PCAP, `sec·10^6 + usec` (o `10^9`); en PCAPNG, `(alto << 32) | bajo`;
  - `sec = ticks / unidades + offset` y `ns = (ticks % unidades) · 10^9 / unidades`, truncado;
  - en SPB, `ts=none sec=0 ns=0`.
- `fnv` es FNV-1a 64 (base `0xcbf29ce484222325`, primo `0x100000001b3`) de los `caplen` bytes capturados.

**Códigos de error** (los nombres de `ErrorCode` de OST-103): `NoMagic`, `TruncatedFileHeader`, `NotACapture`, `UnsupportedVersion`, `TruncatedPacketHeader`, `TruncatedPacketData`, `PacketTooLarge`, `CapturedAboveSnapLen`, `MalformedBlock`, `DecompressedLimit` y `CorruptCompressed`.
- `packet_index` es el número de paquetes válidos anteriores al error; con un error de cabecera, 0.
- Reglas que fija el corpus:
  - menos de 2 bytes es `NoMagic`; una cabecera incompleta, con la magia incluida, es `TruncatedFileHeader`; otra magia es `NotACapture`;
  - `PacketTooLarge` se comprueba antes que `CapturedAboveSnapLen`;
  - en PCAPNG, menos de 8 bytes de bloque son `TruncatedPacketHeader`, y un bloque incompleto, `TruncatedPacketData`.

### 4. `tests/corpusdump.h` (nuevo; solo cabecera, funciones `inline`, cabecera GPL `/* */` como `tests/tst_accessiblenames.cpp:1-16`)
- `quint64 fnv1a64(const char *data, qsizetype size)`.
- `QString errorKind(const QString &error)` busca subcadenas, distinguiendo mayúsculas, y devuelve la categoría de la primera que coincide:

  | Subcadena | Categoría |
  |---|---|
  | `Unable to open file` | `open` |
  | `Unable to read magic` | `magic` |
  | `is too short` | `too-short` |
  | `is not a valid PCAP` | `not-capture` |
  | `PCAP version` | `version` |
  | `encapsulation` o `link type` | `link-type` |
  | `Truncated packet header` | `packet-header` |
  | `Truncated packet data` | `packet-data` |
  | `exceeds the maximum` | `too-large` |
  | `snapshot length` | `above-snaplen` |
  | `gzip`, `tshark`, `awk` o `Unable to convert` | `tool-missing` |
  | error vacío | `none` |
  | cualquier otra cosa | `other` |

- `QString dumpImport(bool ok, const QString &error, const OstProto::StreamConfigList &streams)` da, con `\n` al final de cada línea:
  ```
  result ok|fail
  error-kind <categoría>
  stream <id> enabled=<0|1> frame_len=<n> num_packets=<n> pps=<%.17g|none> fnv=<16 hex>
  ```
  - Las líneas `stream` solo aparecen con `result ok`, una por stream y en orden.
  - `pps` es `none` si `!control().has_packets_per_sec()`; si no, `QString::asprintf("%.17g", ...)`.
  - `fnv` se calcula sobre el `content` del HexDump de `protocol(0)`.

### 5. `tests/tst_capturecorpus.cpp` (nuevo; cabecera GPL; `QTEST_GUILESS_MAIN`)
- **Directorio del corpus:** viene de la definición `OST_CORPUS_DIR`.
- **`initTestCase()`:** crea `OstProtocolManager = new ProtocolManager()` y resuelve las rutas. Para tshark: `OST_TEST_TSHARK` si existe ese archivo; si no, `QStandardPaths::findExecutable("tshark")`; si no, en `C:/Program Files/Wireshark`. Para gzip, lo mismo con `OST_TEST_GZIP` y `C:/Program Files/Git/usr/bin`. Luego llama a `OstProtoLib::setExternalApplicationPaths(tshark, gzip, QString(), QString())` y escribe con `qInfo` las rutas encontradas.
- **Herramientas que necesita una captura:** `gzip` si el nombre acaba en `.gz`, `tshark` si contiene `.pcapng`, las dos (`gzip,tshark`) o `none`.
- **`allCapturesHaveExpectations()`:**
  - lista los `*.pcap`, `*.pcapng` y `*.gz` del primer nivel y hace `QCOMPARE(captures.size(), 44)`;
  - para cada una, `QVERIFY2(QFile::exists(path + ".expect"), ...)`, y la última línea no vacía del `.expect` empieza por `end `.
- **`legacyMatchesReference_data()`:** una fila por captura, ordenadas por nombre.
- **`legacyMatchesReference()`:**
  - si falta una herramienta necesaria, `QSKIP("tshark not found")` o `QSKIP("gzip not found")`;
  - importa con un `PcapFileFormat` local y `setImportOptions({{"ViaPdml", false}, {"DoDiff", false}})`;
  - `actual = "tools <herramientas>\n" + dumpImport(ok, error, streams)`.
  - Con `OST_CORPUS_WRITE_REFERENCES=1`, escribe `actual` en `legacy/<captura>.txt`, creando el directorio, con `qInfo`, y termina en PASS.
  - Si no, `QVERIFY2` de que existe la referencia (el mensaje dice cómo generarla) y `QCOMPARE(actual, referencia)`.

### 6. Resto
- `tests/CMakeLists.txt`: `ost_add_test(tst_capturecorpus ...)` con los mismos `SOURCES`, `INCLUDES` y `LIBS` que `tst_pcapimport` (`:45-50`), y `target_compile_definitions(tst_capturecorpus PRIVATE OST_CORPUS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/corpus")`, con un comentario de una línea.
- `.gitattributes`: `*.pcapng binary` y `*.gz binary`, junto a `*.pcap`.
- `.github/workflows/linux.yml`: el paso `Check the capture corpus`, con `run: python3 tools/capture-corpus/make_corpus.py --check tests/corpus`, justo después de Checkout.
- `tests/corpus/README.md`, en inglés como el resto del repo:
  - qué es el corpus (sintético y GPL, del generador);
  - cómo regenerarlo y comprobarlo;
  - el formato `.expect` y el de las referencias;
  - qué herramienta necesita cada tipo y las variables `OST_TEST_TSHARK`, `OST_TEST_GZIP` y `OST_CORPUS_WRITE_REFERENCES`;
  - con qué se generaron las referencias: Windows, tshark 5.0.0 y GNU gzip 1.15 de Git for Windows;
  - y una tabla de una línea por captura con lo que prueba.
- `tests/corpus/legacy/*.txt`: las 44 referencias, generadas en Windows con las dos herramientas.

## Alcance permitido
- Nuevos: `tools/capture-corpus/make_corpus.py`, `tests/corpus/**`, `tests/corpusdump.h` y `tests/tst_capturecorpus.cpp`.
- Se modifican: `tests/CMakeLists.txt`, `.gitattributes` y `.github/workflows/linux.yml`.

## Fuera de alcance
- `common/`, `client/` y `server/`: no se toca el importador. Si una referencia muestra un fallo del importador actual, se anota en el informe; no se corrige.
- `--large`, `tests/corpus/rust/` y `expected-differences.txt` (OST-106 y OST-107), y nada de Rust.
- `windows.yml`, la instalación de herramientas, y los commits (los hace Opus).

## Interfaces y compatibilidad
- C++/Qt/API: `fnv1a64()`, `errorKind()` y `dumpImport()` de `tests/corpusdump.h`; los reutilizarán OST-106 y OST-107.
- Protobuf: solo lectura de `Stream`, `StreamCore`, `StreamControl` y `HexDump`.
- Sesiones y PCAP: sin cambios.
- Windows: las referencias se generan aquí; en la CI de Windows, sin tshark, las filas PCAPNG hacen QSKIP. El gzip de Git puede estar en el runner.
- Linux: en WSL y en la CI hay gzip pero no tshark, así que las filas gzip se comparan y las PCAPNG hacen QSKIP.
- Compatibilidad hacia atrás: sin cambios de comportamiento.

## Dependencias y licencia
- Ninguna nueva: Python ≥ 3.10 con la biblioteca estándar. tshark y gzip ya están instalados; solo los usa el test, no el build.
- Licencia del corpus: datos sintéticos de este repo, GPL-3.0-or-later.

## Tests (TDD)
1. **Rojo:** escribir `tst_capturecorpus.cpp`, `corpusdump.h` y el registro en CMake, sin el corpus. `cmake --build --preset msvc-release --target tst_capturecorpus` y `ctest --preset msvc-release -R tst_capturecorpus --output-on-failure`: falla `allCapturesHaveExpectations` con 0 frente a 44. Copiar la salida real al informe.
2. Escribir `make_corpus.py` y ejecutar `python tools/capture-corpus/make_corpus.py --out tests/corpus`, y luego `python tools/capture-corpus/make_corpus.py --check tests/corpus`, que debe salir con 0.
   - Comprobar el determinismo: una segunda ejecución de `--out` en un directorio temporal (`$env:TEMP`) da los mismos bytes (`Get-FileHash`).
   - Una prueba negativa: cambiar un byte de una copia temporal y ver que `--check` sobre esa copia sale con 1 y la nombra. Nunca sobre `tests/corpus`.
3. Referencias: `$env:OST_CORPUS_WRITE_REFERENCES = "1"`, `ctest --preset msvc-release -R tst_capturecorpus --output-on-failure` y después `Remove-Item Env:OST_CORPUS_WRITE_REFERENCES`.
   - Las 44 filas pasan sin QSKIP: en este PC hay tshark y gzip.
   - Revisar a mano cada referencia frente a su `.expect` y anotar en el informe una tabla de las que no coinciden en el resultado. Se esperan:
     - los gzip corruptos importados como `ok` (el importador actual no mira el código de salida de gzip);
     - `pcap-linktype-105` y `pcap-fcs-flag` en `fail link-type`;
     - lo que haga tshark con las PCAPNG raras.
4. **Verde:** `ctest --preset msvc-release -R tst_capturecorpus --output-on-failure` sin la variable: 44 filas en PASS. Después, `ctest --preset msvc-release`: `100% tests passed, 0 tests failed out of 36`.
5. Desde la raíz del worktree: `git diff --check` limpio y `git status --short`, con los archivos del alcance y nada más.

Entorno para compilar en Windows, desde la raíz del worktree:

```powershell
& 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\Tools\Launch-VsDevShell.ps1' -Arch amd64 -HostArch amd64 -SkipAutomaticLocation
$env:PATH = "C:\Qt\6.12.1\msvc2022_64\bin;$env:PATH"
```

`out/build/msvc-release` ya está configurado y compilado en este worktree (la línea base, con 35 de 35). Tras añadir el test, `cmake --build --preset msvc-release` vuelve a configurar solo.

El build y las pruebas en WSL (`linux-release`) los hace Opus en la revisión.

## Criterios de aceptación
- [ ] 44 capturas y 44 `.expect` en `tests/corpus/`, menos de 2 MiB en total; `make_corpus.py --check tests/corpus` sale con 0, y con 1 ante un byte cambiado.
- [ ] El generador es determinista (los mismos hashes en dos ejecuciones) y no depende de la zlib del sistema para producir bytes.
- [ ] Las 44 referencias en `tests/corpus/legacy/`, cada una con su línea `tools`.
- [ ] `tst_capturecorpus`: rojo real antes del corpus; 44 filas en PASS en Windows; ctest completo 36 de 36.
- [ ] El informe trae la tabla de las referencias que no coinciden con su `.expect`, cada una con su motivo.
- [ ] No se modificó ningún archivo fuera del alcance.
- [ ] Comandos de test exactos y resultados reales en el informe.

## Riesgos y rollback
- tshark 5.0.0 podría convertir alguna PCAPNG rara de forma distinta a otras versiones. Las referencias PCAPNG quedan ligadas a esa versión, y el README lo dice.
- El gzip de Git (MSYS) recibe rutas `D:/...`: funciona con rutas de Windows. Si no, informar con BLOCKED, sin cambiar el importador.
- Rollback: todo es nuevo, salvo tres archivos; `git checkout -- tests/CMakeLists.txt .gitattributes .github/workflows/linux.yml` y borrar los archivos nuevos.

## Desviaciones del plan, decididas por Opus
1. El deflate lo escribe el generador. `--check` compara byte a byte también los `.gz`, en lugar de comparar el contenido descomprimido.
2. El `.expect` lleva una línea `header` (versión y orden de bytes, la `FileInfo` de OST-103) y admite `format unknown`.
3. `--large` pasa a OST-107.
4. Las referencias se generan en Windows, donde ahora hay tshark, y no hay referencias "unavailable".
5. `errorKind` añade `Unable to convert` a `tool-missing`, porque el importador sustituye el texto de tshark por ese.
6. `pcap-2-bytes` es `TruncatedFileHeader`: menos de 2 bytes es `NoMagic`, como el importador actual (`:116-118` y `:169-171`).

## Aprobaciones
- Revisión de Opus: pendiente.
- Aprobación del usuario: no hace falta (riesgo bajo, sin dependencias ni descargas). El usuario pidió empezar con OST-102.
