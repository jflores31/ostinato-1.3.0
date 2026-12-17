# Brief de implementación — OST-201: tests de compatibilidad de los userscripts

- **Plan:** `docs/superpowers/plans/2026-12-16-ostinato-next-fase-s2-quickjs.md`, Tarea OST-201
- **Riesgo (§34.7):** bajo. Solo se añaden tests; el código de producción no cambia.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase-s2`, rama `worktree-next-fase-s2`, base `5914ef0`

## Objetivo

Que `tests/tst_userscript.cpp` fije el contrato que hoy ven los userscripts en QJSEngine: los nombres y tipos de `protocol` y `Protocol`, las consultas a la pila de protocolos, la conversión de cada valor a byte, el texto Unicode, la sintaxis ES5 y ES2015, y las funciones opcionales. Todos los tests nuevos tienen que pasar con el código de hoy. OST-202 cambia el motor a QuickJS-NG, y estos tests son su especificación.

## Comportamiento actual (evidencia)

- `common/userscript.h:32-97`: `UserProtocol` (QObject) con:
  - 3 `Q_PROPERTY`: `name`, `protocolFrameSizeVariable` y `protocolFrameVariableCount`;
  - los slots públicos;
  - los enums `ProtocolIdType`, `CksumType` y `CksumFlag`, este con `Q_FLAG(CksumFlags)`.
- `common/userscript.cpp`:
  - `:176-180`: `UserScriptProtocol::name()` es `"<nombre del script>:{UserScript} [EXPERIMENTAL]"`;
  - `:334-356`: `protocolFrameCksum(streamIndex, cksumType, cksumFlags)` llama a la función del script con `(index, int(type), int(flags))` y devuelve `toUInt()` si el resultado es un número.
- `common/abstractprotocol.h`:
  - `:162-181`: `protocolFrameOffset`, `protocolFramePayloadSize`, `protocolFrameHeaderCksum(streamIndex, type, scope = CksumScopeAdjacentProtocol)` y `protocolFramePayloadCksum(streamIndex, type, scope = CksumScopeAllProtocols)`;
  - `UserProtocol` llama a esos dos checksums sin `scope`, así que se usa el valor por defecto.
- `tests/tst_userscript.cpp`: 11 casos.
  - Patrones a imitar: `setProgram()` (`:22-25`) y `QTest::ignoreMessage` (`:169`).
  - Se enlaza con `LIBS ostproto ostversion` (`tests/CMakeLists.txt:19-21`).
- `tests/tst_streamcount.cpp:316-348` (`makeUdpStream()`) y `:351-362` (`udpOf()`): cómo se construye un stream mac/eth2/ip4/udp/payload por protobuf y cómo se encuentra un protocolo con `createProtocolListIterator()`.

## Comportamiento deseado

Añadir a `TestUserScript` los slots siguientes. Los programas de JS se escriben en el test como literales de C++.

1. **`scriptSurface`**, con dos programas, cada uno con las funciones de `kValidScript`:
   - **`protocol`**: el programa hace `protocol.name = [...].map(function (n) { return n + '=' + typeof protocol[n]; }).join(',')`, con estos nombres y en este orden: `name`, `protocolFrameSizeVariable`, `protocolFrameVariableCount`, `reset`, `isProtocolFrameSizeVariable`, `setProtocolFrameSizeVariable`, `setProtocolFrameVariableCount`, `payloadProtocolId`, `protocolFrameOffset`, `protocolFramePayloadSize`, `isProtocolFramePayloadValueVariable`, `isProtocolFramePayloadSizeVariable`, `protocolFramePayloadVariableCount`, `protocolFrameHeaderCksum`, `protocolFramePayloadCksum` y `setName`.
     - El test comprueba `proto.name().startsWith(expected + ":")`.
     - Lo esperado es `name=string`, `protocolFrameSizeVariable=boolean`, `protocolFrameVariableCount=number`, y `function` en los 13 restantes.
     - Hay una sutileza: `typeof protocol.name` se evalúa antes de la asignación, cuando el nombre aún es la cadena vacía.
   - **`Protocol`**: lo mismo con `typeof Protocol[n]` para `ProtocolIdLlc`, `ProtocolIdEth`, `ProtocolIdIp`, `ProtocolIdTcpUdp`, `CksumIp`, `CksumIpPseudo`, `CksumTcpUdp` e `IncludeCksumField`. Se espera `number` en los 8.
   - Si QJSEngine da otra cosa (por ejemplo `name=function`, porque también hay un slot `name()`, o `IncludeCksumField=undefined`), el test fija lo que dé QJSEngine y el informe lo anota con la salida real. Esa salida decide el contrato de OST-202.
2. **`protocolConstantsMatchCpp`**: un programa escribe en `protocol.name` los 8 valores de `Protocol.*`, unidos por comas y en el orden de arriba. Se compara con la misma cadena construida en C++ con `AbstractProtocol::ProtocolIdLlc` y los demás.
3. **`parentQueriesMatchCpp`**:
   - Construir un `StreamBase` con los protocolos mac, eth2, ip4, udp, userScript y payload, por protobuf como en `makeUdpStream()`:
     - **udp:** con `set_is_override_totlen(true)` y `set_is_override_cksum(true)`. Sin esto, el checksum UDP lee el valor del userscript, y el userscript, dentro de `protocolFrameValue`, pide el checksum de la cabecera UDP: es una recursión infinita;
     - **payload:** con `e_dp_fixed_word`;
     - **userScript:** el programa va en `p->MutableExtension(OstProto::userScript)->set_program(...)`.
   - Encontrar el `UserScriptProtocol` con el iterador, como `udpOf()`, y comprobar `isScriptValid()`.
   - El programa:
     - `protocolFrameSize` devuelve 32;
     - `protocolFrameValue(i)` devuelve, en 4 bytes big endian cada uno, `protocolFrameOffset(i)`, `protocolFramePayloadSize(i)`, `payloadProtocolId(Protocol.ProtocolIdIp)`, `protocolFrameHeaderCksum(i, Protocol.CksumIp)`, `protocolFramePayloadCksum(i, Protocol.CksumIp)`, `isProtocolFramePayloadValueVariable()`, `isProtocolFramePayloadSizeVariable()` y `protocolFramePayloadVariableCount()`, con los booleanos como 0 o 1.
   - Para `i` en {0, 3}, el test arma los 32 bytes esperados con los mismos métodos de `AbstractProtocol`, llamados en C++ sobre el mismo objeto, y compara con `protocolFrameValue(i)`.
   - Además, `protocolFrameOffset(0)` no puede ser 0: así se comprueba que el protocolo está enlazado en la pila.
4. **`propertiesReachCpp`**: el programa, además de `kValidScript`, hace `protocol.protocolFrameSizeVariable = true; protocol.protocolFrameVariableCount = 7;`.
   - Se comprueba `isProtocolFrameSizeVariable() == true` y `protocolFrameVariableCount() == 7`; la base vale 1 y `lcm(1, 7)` es 7.
   - Con otro programa que, después de lo mismo, llama a `protocol.reset();`, se comprueba `false` y `1`.
5. **`byteConversion`** con `byteConversion_data()`. Las columnas son `expr` (QString) y `byte` (int). El programa es `protocol.protocolFrameSize = function (i) { return 1; }` y `protocol.protocolFrameValue = function (i) { return [<expr>]; }`, y se comprueba `protocolFrameValue(0) == QByteArray(1, char(byte))`.

   | Fila | `expr` | `byte` |
   |---|---|---|
   | `above-255` | `0x1ff` | `0xff` |
   | `minus-one` | `-1` | `0xff` |
   | `fraction` | `1.9` | `0x01` |
   | `numeric-string` | `'7'` | `0x07` |
   | `true` | `true` | `0x01` |
   | `null` | `null` | `0x00` |
   | `undefined` | `undefined` | `0x00` |
   | `nan` | `NaN` | `0x00` |
   | `above-2^32` | `4294967296 + 5` | `0x05` |

6. **`unicodeName`**: con `protocol.name = 'ñ日本'` y las funciones de `kValidScript`, `name()` empieza por `ñ日本:`.
   - El archivo sigue en ASCII: el texto se escribe con escapes UTF-8 (`QString::fromUtf8("\xc3\xb1\xe6\x97\xa5\xe6\x9c\xac")`) y se mete en el programa con `QString`.
7. **`es5AndLaterSyntax`**: dos programas que dan los mismos bytes, `01 02 03 04 41 10`. Los dos tienen `protocolFrameSize` que devuelve 6.
   - **ES5:** `var mk = function (n) { return function (x) { return x + n; }; }; var add = mk(1);` y `protocolFrameValue = function (i) { return [0, 1, 2, 3].map(add).concat([String.fromCharCode(65).charCodeAt(0), parseInt('10', 16)]); }`.
   - **ES2015:** `const n = 1; let add = (x) => x + n;` y `protocolFrameValue = (i) => [...[0, 1, 2, 3].map(add), \`${'A'}\`.charCodeAt(0), 0x10];`.
8. **`checksumAndIdOverrides`**: además de `kValidScript`:
   - el programa define `protocol.protocolFrameCksum = function (i, type, flags) { return (flags & Protocol.IncludeCksumField) ? 0xbeef : 0x1230 + type; }` y `protocol.protocolId = function (type) { return type == Protocol.ProtocolIdEth ? 0x88b5 : 0; }`;
   - comprobar:
     - `protocolFrameCksum(0, AbstractProtocol::CksumIpPseudo, {}) == 0x1230 + AbstractProtocol::CksumIpPseudo`;
     - `protocolFrameCksum(0, AbstractProtocol::CksumIp, AbstractProtocol::IncludeCksumField) == 0xbeef`;
     - `protocolId(AbstractProtocol::ProtocolIdEth) == 0x88b5`;
     - `protocolId(AbstractProtocol::ProtocolIdIp) == 0`.
9. **`frameValueTiming`**:
   - con `QSKIP` si `OST_USERSCRIPT_TIMING` no está definida (`qEnvironmentVariableIsSet`);
   - con ella, mide con `QElapsedTimer` 100 000 llamadas a `protocolFrameValue(i)` de `kValidScript`, comprueba los 4 bytes en cada una y escribe `frameValueTiming: <ms> ms for 100000 calls` con `qInfo`.

## Alcance permitido

- `tests/tst_userscript.cpp`. Hacen falta los includes de protobuf de los protocolos que usa la pila (`mac.pb.h`, `eth2.pb.h`, `ip4.pb.h`, `udp.pb.h`, `payload.pb.h`, `userscript.pb.h`) y `<QElapsedTimer>`.
- `tests/CMakeLists.txt`, solo si `tst_userscript` necesita otra biblioteca o un directorio de include para los `*.pb.h`. Mirar antes cómo lo hace `tst_streamcount`.

## Fuera de alcance

- `common/userscript.{h,cpp}` y cualquier código de producción. **Si un test nuevo falla con QJSEngine, el test está mal: se corrige el test, nunca `userscript.cpp`.** Si el comportamiento de QJSEngine parece un fallo, el test lo fija tal cual y el informe lo explica.
- Los 11 tests de hoy no se tocan.
- Tests de tiempo, memoria o pila: son de OST-202.

## Interfaces y compatibilidad

- **C++/Qt/API:** sin cambios.
- **Protobuf:** sin cambios; solo se usan los mensajes existentes.
- **Sesiones y PCAP:** sin cambios.
- **Windows y Linux:** el mismo test en las dos plataformas, y CTest sigue con 43 ejecutables.

## Dependencias y licencia

- No hay ninguna nueva.

## Tests

- **Unitarios:** los 9 slots de arriba en `tst_userscript`, más los 11 de hoy.
- **Regresión:**
  - `ctest --preset msvc-release` 43/43;
  - en WSL, `ctest --preset linux-release` 43/43, con `CARGO_TARGET_DIR=out/cargo/linux`.
- **Medida:** `OST_USERSCRIPT_TIMING=1` y `out\build\msvc-release\tst_userscript.exe frameValueTiming` en Release; la cifra va al informe.

## Criterios de aceptación

- [ ] Los 9 slots nuevos y los 11 de hoy, en PASS con QJSEngine (`tst_userscript.exe -o -,txt`, salida completa en el informe), en `msvc-release` y `linux-release`.
- [ ] Las cadenas reales de `scriptSurface`, copiadas en el informe.
- [ ] `frameValueTiming`: los ms en Windows Release.
- [ ] ctest 43/43 en las dos plataformas.
- [ ] El archivo sigue en LF y ASCII, y el build no tiene avisos nuevos.
- [ ] `git diff --stat` solo con `tests/tst_userscript.cpp` (y `tests/CMakeLists.txt` si hizo falta).
- [ ] Comandos de test exactos y resultados reales en el informe.

## Riesgos y rollback

- **Recursión en `parentQueriesMatchCpp`** si UDP calcula su checksum o su longitud: se evita con los dos overrides. Si aun así se cuelga, el informe lo dice y se para.
- **QJSEngine expone algo distinto de lo esperado:** se fija y se anota.
- **Rollback:** `git checkout -- tests/tst_userscript.cpp tests/CMakeLists.txt`.

## Aprobaciones

- **Revisión de Opus:** pendiente.
- **Aprobación del usuario:** no hace falta, porque el riesgo es bajo y solo hay tests. El plan está aprobado ("Sí, apruebo").
