# Brief de implementación — OST-500a: un mensaje no puede tumbar ni colgar a drone

- **Plan:** `docs/superpowers/plans/2026-12-24-ostinato-next-fase4-api-seguridad-protocolos-gui.md`, tarea OST-500a
- **Riesgo (§34.7):** alto — cambia código que atiende mensajes de la red y calcula los bytes que se envían
- **Worktree:** `.claude/worktrees/next-fase4-dd22ba`, rama `JeshuF/next-fase4-dd22ba`, base `66d019a`

## Objetivo
Ningún mensaje de un cliente, ni un archivo `.ossn` u `.ostm`, tumba el programa que lo lee, lo deja dando vueltas ni le hace leer fuera de su memoria. Lo que hoy funciona sigue dando los mismos bytes, salvo lo que se dice en «Compatibilidad».

## Comportamiento actual (evidencia)
- **División por cero:** `streamIndex % data.…_count()` con el recuento que manda el cliente, sin mirar si es 0: `common/arp.cpp:281, 286, 328, 337, 390, 395, 437, 446`; `common/mac.cpp:120, 125, 174, 179`; `common/ip4.cpp:421, 428, 475, 482`; `common/ip6.cpp:331, 395` (también en modo aleatorio); y `index % count` en `common/iputils.h` (IGMP y MLD). Los modificadores (`varyCounter`), las longitudes de trama y `lcmCount()` ya cuentan 0 como 1.
- **Máscaras de prefijo:**
  - `common/iputils.h:42` (IPv4): desplazamiento no definido con 0 y 32; en x86, con 32 sale 0.
  - `common/iputils.h:104-107` (IPv6, MLD): `~((1 << p) - 1)` borra los `p` bits **bajos** en vez de guardar los `p` altos: solo acierta con 32, 64, 96 y 128 (y con 0).
  - `common/uint128.h:161-169`, `operator<<`: no definido con 0, con 128 o más y con negativos. Lo usan `common/ip6.cpp:332, 396` y `server/device.cpp:113`; en x86 el prefijo 0 sale mal.
  - `server/device.cpp:99`: `~0U << (32 - prefijo)`, no definido con 0.
- **Lista de paquetes sin fin** (`server/abstractport.cpp`), con el cerrojo del puerto cogido:
  - Interleaved: la pasada que cuenta (`:630-661`) no tiene tope. Un stream de 1e6 pps con otro de 1e-9 pps son 1e15 vueltas. Uno de 1e6 ráfagas/s de 0 paquetes, igual, sin añadir nada.
  - Secuencial: `for (j < x + y)` (`:398`) sigue con `continue` si la trama está vacía, y `x + y` llega a 2^63 (`lcm` de dos números de 32 bits). Una trama de 4 bytes o menos no se envía, así que el límite de memoria no lo para.
- **Dispositivos** (`server/devicemanager.cpp`): `n *= vlan.count()` en `int` (`:464`); `device_count` sin tope (`:497`); más de 4 VLAN se recorren y se ignoran una a una. `modifyDeviceGroup()` borra los dispositivos viejos antes de saber si los nuevos caben. `MyService::addDeviceGroup()` no mira el resultado (`server/myservice.cpp:1203`), y no hay tope de grupos.
- **Archivos nativos** (`common/nativefileformat.cpp`): `open()` reserva lo que mida el archivo (`:103`) y guarda el tamaño en un `int` (`:104`). `fileMetaSize()` (`:464-508`) devuelve la longitud que dice el archivo sin compararla con la leída, y `ParseFromArray()` lee fuera del búfer; el CRC no protege, porque cualquiera puede calcularlo. Un varint de más de 5 bytes desplaza 35 bits o más un `uint`.

## Comportamiento deseado

### 1. Recuentos (`common/abstractprotocol.h`)
```cpp
// The position in a cycle of 'count' values, a count that comes from a file or
// from a peer: 0 counts as 1, as in lcmCount()
inline int cycleIndex(int index, quint32 count)
```
Función libre, junto a la clase. Sustituye **todos** los `%` de arriba. En `iputils.h`, el parámetro `count` pasa a `quint32` y usa `cycleIndex()`.

### 2. Máscaras (`common/iputils.h`, espacio de nombres `ipUtils`)
```cpp
// Netmask of a prefix length; one over the maximum counts as the maximum
quint32 inline ip4PrefixMask(quint32 prefix);
UInt128 inline ip6PrefixMask(quint32 prefix);
```
- `UInt128::operator<<`: con 0 o menos devuelve el mismo valor; con 128 o más, 0. Es la causa común de los casos de IPv6.
- Las usan las dos `ipAddress()`, `common/ip6.cpp:332, 396` y `server/device.cpp:99, 113`.

### 3. Listas de paquetes (`server/packetlistcount.h`, `server/abstractport.cpp`, `common/framevalueattrib.h`, `server/pcapbackend.cpp`)
```cpp
// framevalueattrib.h: a new flag, TooManyStepsError = 0x10, and
static constexpr int kPacketListErrors = OutOfMemoryError | MemoryLimitError | TooManyStepsError;
// packetlistcount.h
constexpr quint64 kMaxEmptyFrames = 10'000'000;            // in one build of the list
constexpr quint64 kMaxScheduleVisits = 2'000'000'000;      // steps of an interleaved turn by streams
```
- `kPacketListErrors` son los fallos que dejan la lista vacía: sustituye al par de hoy en `AbstractPort::updatePacketList()` y en `PcapBackend::prepare()`.
- Texto de `packetListErrorText()`: `Error building packet buffers - the streams of the port take too many steps to build (very different rates on many streams, or frames of 4 bytes or less, which are not sent)`.
- **`interleavedPlan()`:** un `InterleavedRate` con `burstSize == 0` no envía nada: su stream sale con `burstSize = 0` y huecos 0, y **no cuenta** para el paso ni para la vuelta. `updatePacketListInterleaved()` pone `burstSize = 0` a los de longitud fija sin datos (`pktLen == 0`), y `cli/clicommands.cpp` (`schedule`) hace lo mismo con los de longitud fija de 4 bytes o menos, para que el informe diga lo que drone hace.
- `server/schedulereport.h` no cambia: con `burstSize` 0 ya da 0 paquetes y objetivo 0.
- **Antes de recorrer la vuelta:** si `durationNs / minGap` por el número de streams pasa de `kMaxScheduleVisits`, `TooManyStepsError`. Cada paso mira todos los streams, y en un mensaje de 64 MiB caben cientos de miles. Sin desbordar: se divide, como en `schedulereport.h`. **El valor está medido** (GCC y MSVC, Release, equipo cargado, de 100 a 1 000 000 streams): de 1,3 a 3 ns por visita, y se recorre dos veces con el cerrojo cogido, así que el peor caso son de 5 a 12 s, por debajo de los 30 s de `RpcClient/CallTimeout`. Con 10^10 serían hasta 60 s. Siguen entrando 1000 streams de 1 pps con uno de 1 Mpps (10^9).
- **La pasada que cuenta se para** (`InterleavedVisit::Stop`), con la lista vacía y el puerto sucio, si:
  - los bytes de las tramas pasan de `packetListMemoryLimit()` (cuando no es 0) → `MemoryLimitError`. La lista de verdad gasta más, así que nunca rechaza algo que cabría;
  - paquetes más tramas vacías llegan a `INT_MAX` → `OutOfMemoryError` (el índice de `frameLen()` es `int`);
  - las tramas vacías pasan de `kMaxEmptyFrames` → `TooManyStepsError`.
- **Secuencial:** con `frameVariableCount <= 1` y la primera trama vacía, el bucle acaba ahí (hoy da todas las vueltas sin hacer nada). Con longitudes variables, las vacías se cuentan para toda la lista, con el mismo tope y el mismo error.
- Ninguna reserva de memoria nueva por paquete.

### 4. Dispositivos (`server/devicemanager.{h,cpp}`, `server/myservice.cpp`)
```cpp
static constexpr quint64 kMaxDevicesPerPort = 65536;   // the sum of what its groups ask for
static constexpr int kMaxDeviceGroupsPerPort = 4096;
bool addDeviceGroup(uint deviceGroupId, QString *error);
bool modifyDeviceGroup(const OstProto::DeviceGroup *deviceGroup, QString *error);
```
- Lo que pide un grupo es el producto de los recuentos de sus VLAN por `device_count`, en `quint64` y sin desbordar. Un recuento 0 da 0 dispositivos, como hoy. La suma del puerto se lleva en un miembro, no se recalcula.
- `modifyDeviceGroup()` comprueba **antes** de borrar nada. Si falla, el grupo y sus dispositivos quedan como estaban.
- Textos de `error`: `device group not found`, `device group already exists`, `more than 4 VLAN tags`, `more than 65536 devices on the port`, `more than 4096 device groups on the port`.
- `MyService` pone ese texto en `notes` detrás de lo que ya dice (`Port %1 DeviceGroup %2 modify device group: …`), y los demás grupos de la petición se aplican, como hoy. `addDeviceGroup()` deja de ignorar el resultado.
- **Un grupo repetido en una petición de `modifyDeviceGroup` se aplica una vez, con su última aparición**, que es como quedaría hoy. Si no, un mensaje de 64 MiB que alterna dos configuraciones de 65 536 dispositivos ocupa a drone horas.

**Añadido en la revisión de la parte B:** `bcastList_` quitaba, al borrar un dispositivo, el último insertado con sus mismas VLAN, fuera del grupo que fuera; el otro grupo dejaba de recibir difusión y el puntero borrado se seguía usando. Se quita esa lista: `devicesInVlans()` saca los dispositivos de `sortedDeviceList_`, con el MAC más alto primero. `server/nulldevice.h` se queda sin uso y se borra. Test `changesLeaveTheOtherGroups` (`tst_devicemanager`), visto fallar antes. Lo hace la orquestadora: lo encontró el implementer al leer.

### 5. Archivos nativos (`common/nativefileformat.{h,cpp}`)
- `static constexpr qint64 kMaxFileSize = 1024 * 1024 * 1024;`. `open()` rechaza uno mayor **antes** de reservar: `%1 is larger than 1 GiB, the most that Ostinato opens`.
- `fileMetaSize()` devuelve 0 si la longitud no cabe en lo que queda del archivo o si un varint pasa de 5 bytes. Con 0, `open()` ya da el error de metadatos de hoy. El `Q_ASSERT(result == …)` de la clave pasa a devolver 0: un archivo ajeno no puede hacer saltar una aserción.
- Si `contentSize` sale negativo, el error es el de contenido de hoy (`_content_parse_fail`).
- **Añadido en la revisión de la parte A:**
  - `contentOffset` es `kFileMetaDataOffset` más lo que devolvió `fileMetaSize()`, no `ByteSizeLong() + 2`. Hoy un archivo válido con metadatos de 128 bytes o más no se abre, y uno con campos que no conocemos se lee desde donde no es.
  - La longitud se compara con signo (`qint64(length) > fileSize - i`): en algo que no es un archivo normal, `size()` es 0 y la resta sale negativa.
  - Una lectura corta es un error: `size != buf.size()` en `open()`, y en `isNativeFileFormat()`, si `peek()` devuelve menos de lo que ocupan los metadatos, no es nativo.

## Alcance permitido
`common/{abstractprotocol.h,arp.cpp,mac.cpp,ip4.cpp,ip6.cpp,iputils.h,uint128.h,igmp.cpp,mld.cpp,framevalueattrib.h,nativefileformat.h,nativefileformat.cpp}`, `server/{packetlistcount.h,abstractport.cpp,pcapbackend.cpp,device.cpp,devicemanager.h,devicemanager.cpp,myservice.cpp}`, `cli/clicommands.cpp` (solo el bucle de `schedule`), `tests/CMakeLists.txt`, `tests/{tst_generation,tst_packetlistcount,tst_schedulereport,tst_myservice,tst_pcapbackend,tst_cli}.cpp`, `tests/tst_devicemanager.cpp` (nuevo) y `tests/tst_nativefile.cpp` (nuevo).

## Fuera de alcance
- `docs/`, `README.md`, `CLAUDE.md` y `.claude/`: los escribe Opus.
- La GUI. `proto`. El tope de streams por puerto. Las tasas exactas (OST-500c). `UInt128::operator*` (su `FIXME`).
- Los fixtures de `tests/compat/`: no se tocan ni se regeneran.

## Interfaces y compatibilidad
- **Protobuf y sesiones:** nada cambia. Una sesión con un recuento 0 se abre y se envía.
- **Bytes que cambian, y por qué:** las direcciones de grupo MLD que varían, con prefijos distintos de 0, 32, 64, 96 y 128; las de IGMP que varían con `/32` (hoy se pierde la dirección entera); las IPv6 que varían con prefijo 0. Hoy salen fuera de su subred.
- **Horario Interleaved:** cambia solo en un puerto que tenga un stream que no envía nada.
- **Windows y Linux:** igual. Sin dependencias nuevas.

## Tests (escritos y vistos fallar antes)
Los que hoy se cuelgan o tumban el proceso se ven fallar con `ctest --timeout 20`: vale como rojo, y se dice en el informe.
- `tst_generation`:
  - `zeroCountIsOne_data`: MAC, ARP (los cuatro campos), IPv4, IPv6 (los tres modos), IGMP y MLD, en incremento y decremento, con recuento 0; las tramas 0, 1 y 5 son iguales a la de recuento 1.
  - `prefixMasks`: IPv4 de 0 a 32 e IPv6 de 0 a 128 contra la máscara hecha bit a bit; 33, 129 y `UINT_MAX` valen el máximo. `UInt128 << n` con -1, 0, 1, 63, 64, 65, 127, 128 y 200.
  - `groupStaysInPrefix_data`: MLD `/0`, `/24`, `/48`, `/64`, `/65`, `/120` y `/128`, e IGMP `/0`, `/24`, `/31` y `/32`, en incremento, decremento y aleatorio con semilla: 300 tramas, y todas conservan los bits del prefijo; con `/120` en incremento salen 256 direcciones distintas.
- `tst_packetlistcount`: `streamThatSendsNothingIsLeftOut` (ráfaga de 0 junto a 10 pps: mismo paso y misma vuelta que sin ella, y ninguna visita suya); todos vacíos: el plan acaba y no visita nada.
- `tst_schedulereport`: la línea `:187` (`bursts(1e6, 0)` con `pps(0.0001)`) pasa a tener informe: la ráfaga de 0 ya no cuenta, con 0 paquetes suyos y los mismos números del otro stream que si estuviera solo.
- `tst_pcapbackend` o `tst_myservice`, con `BenchPort`: `emptyBurstsDoNotStall`, `hugeTurnStopsAtTheMemoryLimit` (1e6 pps y 1e-9 pps, límite de 1 MiB: `MemoryLimitError`), `emptyFixedFramesEndAtOnce` (4 bytes, ráfagas de 4 294 967 295 × 4 294 967 295, en secuencial), `tooManyStepsRefusedAtOnce` (20 000 streams, uno de 1e6 pps y uno de 0,1 pps: `TooManyStepsError` en menos de 5 s), `emptyVariableFramesStop_data` (lista de longitudes de 4 bytes, en los dos modos: `TooManyStepsError`, el texto en la respuesta, y el siguiente arranque vuelve a fallar).
- `tst_devicemanager`: `deviceLimit_data` (`device_count` 4 294 967 295; 4 VLAN de 65 536; 2 VLAN de 65 536 y 4 294 967 295; 5 etiquetas; 65 536 justos entran), `refusedChangeKeepsTheDevices`, `limitIsPerPort` (40 000 y 40 000: el segundo no; se baja el primero a 20 000 y entra; se borra y se libera), `groupLimit` (4096 sí, 4097 no), `zeroVlanCountIsNoDevice`.
- `tst_myservice`: `deviceLimitReachesTheClient` (añadir y modificar: `kRpcError` con el texto, y los demás grupos de la petición se aplican), `repeatedDeviceGroupIsAppliedOnce` (queda la última; 20 000 repeticiones que alternan dos configuraciones de 60 000 dispositivos acaban en segundos).
- `tst_nativefile`: `hugeFileRefused` (archivo disperso de 1 GiB + 1, borrado al acabar), `hostileMetadataSize_data` (longitud 0, un byte de más, `0x7fffffff`, `0xffffffff`, varint de 10 bytes, clave distinta, y una que se come el checksum: error de contenido), `longMetadataOpens` (200 bytes de `generator_revision`, con contenido que se lee bien) y `unknownFieldsInMetadata` (se abre, y el contenido se lee bien), con su CRC bien calculado: `open()` da error y ASan no se queja. Un archivo normal guardado por el test se abre.
- **Sin tocar:** `tst_compatfixtures`, `interleavedPlanAsToday`, `interleavedSchedule*`. Si alguno falla, parar y decirlo.

## Criterios de aceptación
- [ ] Todos los tests de arriba, vistos en rojo y luego en verde.
- [ ] ctest completo en `msvc-release` y `linux-asan`, 0 informes de ASan y UBSan. Opus pasa las otras tres.
- [ ] Sin avisos nuevos del compilador. Ningún archivo fuera del alcance.
- [ ] El informe da los comandos exactos y su salida real.

**Guiones** (locales, ya preparados; los lentos, en segundo plano):
- Windows, PowerShell: `& out/fase4/msvc.ps1 -Presets msvc-release -Tag <nombre> [-Filter '<regex>']`
- Linux, PowerShell: `wsl -e bash /mnt/d/Proyectos/ostinato-1.3.0/.claude/worktrees/next-fase4-dd22ba/out/fase4/linux.sh <nombre> "linux-asan" ['<regex>']`

Los registros quedan en `out/fase4/<nombre>-<preset>-*.log`.

## Riesgos y rollback
- Un tope demasiado bajo rechazaría algo que hoy funciona: 65 536 dispositivos por puerto es la decisión del plan; 10 millones de tramas vacías solo se alcanzan con longitudes que no se envían; 2×10^9 pasos por stream son unos 2000 streams con tasas un millón de veces distintas.
- Rollback: `git revert` del commit; no hay formato ni ajuste nuevo.

## Aprobaciones
- Revisión de Opus: aprobada
- Aprobación del usuario: aprobada con el plan (D10, «Corregirlos todos al principio»): «apruebo el plan con tus recomendaciones», 2026-12-24
