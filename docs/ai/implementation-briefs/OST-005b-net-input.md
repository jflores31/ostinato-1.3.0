# Brief de implementación — OST-005b: entradas de red del drone (RPC, ARP, ICMP, NDP, VLAN)

- **Plan:** Ostinato Next Plan Maestro, Fase 1, Tarea 5b
- **Riesgo (§34.7):** alto. drone lee entradas de red sin autenticar: el puerto RPC 7878 y las tramas de la emulación de dispositivos. Además, el cambio rechaza mensajes RPC que antes se aceptaban.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `7ffd90f`

## Objetivo
drone no lee fuera del paquete en el camino RX de la emulación (Ethernet/VLAN, ARP, IPv4, ICMPv4, IPv6, ICMPv6, NDP). Tampoco acepta mensajes RPC de más de 64 MiB, ni de más de 64 KiB antes de `checkVersion`: los rechaza en cuanto llega la cabecera, sin acumular el cuerpo en memoria.

## Comportamiento actual (evidencia verificada por Opus)
**RPC** (`rpc/rpcconn.cpp`, `RpcConnection::on_clientSock_dataAvail`):
- `:282`: `len` es un `quint32` del cliente y no tiene límite. Con `:285`, el servidor espera hasta tener `PB_HDR_SIZE + len` bytes, de modo que cualquiera que llegue al puerto puede hacerle acumular hasta 4 GiB por conexión.
- `:285`: `PB_HDR_SIZE + len` (`#define 8`, `rpc/pbrpccommon.h:33`) se calcula en 32 bits sin signo. Con `len ≥ 0xFFFFFFF8` da la vuelta y la espera se da por cumplida.
- `:306-311`: antes de `checkVersion` (método 15), un mensaje de otro método solo se rechaza **después** de haber recibido el cuerpo entero.
- `:264`: `methodDesc` no se inicializa, y `_error_exit` y `_error_exit2` (`:393-404`) lo pasan a `sendRpcReply` en los caminos de error que saltan antes de `:321`.
- `:346`: `ParseFromBoundedZeroCopyStream(inStream, len)` recibe un `int`; `len` se convierte de forma implícita.
- Compatibilidad: el cliente manda en un único `modifyStream` todos los streams de un puerto (`client/port.cpp:449-463`, `client/portgroup.cpp:637-648` y `:1194-1221`). Un PCAP importado crea un stream por paquete (`common/pcapfileformat.cpp:503-511`): unos 10 000 paquetes ocupan unos 16 MiB. El usuario eligió el límite de 64 MiB.

**Emulación** (`server/devicemanager.cpp`, `server/emuldevice.cpp`). `PacketBuffer::length()` es el caplen menos lo ya consumido con `pull`:
- `devicemanager.cpp:243`: solo exige 32 bytes de trama.
- `devicemanager.cpp:265-278` (`receivePacket`) y `:382-394` (`originDevice`): el bucle `_eth_type` lee etiquetas VLAN mientras el EtherType sea un TPID, sin límite de número ni de longitud. `originDevice` ni siquiera comprueba la longitud. Pasadas `Device::kMaxVlan` = 4 etiquetas (`server/device.h:82`), `setVlan` (`server/device.cpp:58-66`) solo avisa y la trama se sigue procesando.
- `emuldevice.cpp:91`: lee 2 bytes de EtherType sin comprobar la longitud.
- `emuldevice.cpp:196-239` (`receiveArp`): lee hasta el byte 28 de la ARP (`tgtIp` en `+24`, el primero) sin comprobar la longitud.
- `emuldevice.cpp:339-349` (`receiveIp4`): lee `pktData[0]` antes de comprobar `length() < 20`.
- `emuldevice.cpp:427-441` (`receiveIcmp4`): lee y escribe los bytes 0-3 sin comprobar la longitud.
- `emuldevice.cpp:459-469` (`receiveIp6`): lee `pktData[0]` antes de comprobar `kIp6HdrLen`.
- `emuldevice.cpp:575-591` (`receiveIcmp6`): lee el tipo y, en el eco, lee y escribe los bytes 0-3 sin comprobar la longitud.
- `emuldevice.cpp:608-617` (`receiveNdp`): lee el tipo antes de comprobar la longitud. Para el NA, `minLen` 32 es correcto.
- `emuldevice.cpp:729-745` (`sendNeighborAdvertisement`): hace `push(kIp6HdrLen)` y **después** comprueba `pktBuf->length() >= 32`, que por eso siempre se cumple. Así, con un NS de 24 bytes lee el TLV de origen en `pktData[24..31]`, fuera del paquete.
- `common/netdefs.h:20`: tiene `#ifndef _NET_DEFS_H` pero no el `#define`, así que no está protegido contra la doble inclusión. Lo incluyen `server/emuldevice.cpp:23` y `server/bsdhostdevice.cpp:21`.

## Comportamiento deseado
1. **Límite RPC.** Cabecera nueva `rpc/rpcmsglimit.h`, con la cabecera GPL de `common/macstring.h:1-16` y sin línea de copyright. Solo depende de `<QtGlobal>`:
   ```cpp
   constexpr quint32 kMaxRpcMsgLen = 64 * 1024 * 1024;   // 64 MiB
   constexpr quint32 kMaxPreCompatRpcMsgLen = 64 * 1024; // before checkVersion
   inline bool rpcMessageLengthAcceptable(quint32 len, bool compatCheckDone);
   ```
   Devuelve `len <= (compatCheckDone ? kMaxRpcMsgLen : kMaxPreCompatRpcMsgLen)`. Se añade a la lista de cabeceras de `rpc/CMakeLists.txt`.
2. **Cambios en `rpcconn.cpp`:**
   - Justo después de `:282`: si `!rpcMessageLengthAcceptable(len, isCompatCheckDone)`, tomar `method` de la cabecera ya leída con `peek` y dar un `qWarning` con la longitud y el límite. Después, `error = "RPC message too large (<len> bytes; limit <limit> bytes)"`, `disconnect = true` y `goto _error_exit2`. Nunca `_error_exit`, porque `Skip(len)` necesita el cuerpo, que no ha llegado. Así el cliente recibe un `PB_MSG_TYPE_ERROR` y `sendRpcReply` cierra con `disconnectFromHost()`.
   - `:285`: la espera, en 64 bits: `qint64(PB_HDR_SIZE) + len`.
   - `:264`: `methodDesc = nullptr`.
   - `:346`: `int(len)` explícito, que es seguro porque `len` ya está acotado.
3. **Parsers puros acotados.** Cabecera nueva `server/emulparse.h` (cabecera GPL, `inline`/plantillas, sin protobuf ni Qt Network; `<QtGlobal>`, `<QtEndian>` y `"netdefs.h"`). Todas las funciones devuelven false si `len < 0` y nunca leen en `[len, …)`:
   ```cpp
   constexpr int kMaxEmulVlanTags = 4; // = Device::kMaxVlan
   struct EthVlanTags {
       int count = 0;
       quint16 vlan[kMaxEmulVlanTags] = {};
       int ethTypeOffset = 0; // offset of the EtherType that follows the tags
       quint16 ethType = 0;
   };
   // 'frame' starts at the destination MAC; tags start at offset 12
   template <class IsTpid>
   bool parseEthVlanTags(const uchar *frame, int frameLen, IsTpid isTpid,
                         EthVlanTags *tags);
   ```
   Devuelve false si el EtherType final (`ethTypeOffset + 2`) o alguna etiqueta (TPID más TCI) no caben en `frameLen`, o si hay más de `kMaxEmulVlanTags` etiquetas.
   ```cpp
   constexpr int kArpIp4Len = 28;
   struct ArpIp4 { quint16 opCode = 0; quint64 srcMac = 0; quint32 srcIp = 0;
                   quint64 tgtMac = 0; quint32 tgtIp = 0; };
   bool parseArpIp4(const uchar *arp, int len, ArpIp4 *out);
   ```
   Devuelve false si `len < 28`, `htype != 1`, `ptype != kEthTypeIp4`, `hlen != 6` o `plen != 4`. Las MAC se componen como hoy: `quint32 << 16 | quint16`, en big endian.
   ```cpp
   constexpr int kIcmpHdrLen = 4;     // type, code, checksum (v4 and v6)
   constexpr int kIcmpEchoHdrLen = 8; // + identifier, sequence number
   bool icmpEchoToReply(uchar *icmp, int len, quint8 requestType, quint8 replyType);
   ```
   Solo si `len >= 8` e `icmp[0] == requestType`, escribe `replyType` y actualiza el checksum con la fórmula incremental actual (RFC 1624, ec. 3, `emuldevice.cpp:434-441`), y devuelve true. En otro caso devuelve false y no toca el buffer. Sirve para ICMPv4 (8 → 0) y para ICMPv6 (128 → 129).
   ```cpp
   constexpr int kNdpMinLen = 24;              // NS/NA up to the target address
   constexpr int kNdpWithLinkLayerOptLen = 32; // + first option (type, len 1, MAC)
   constexpr quint8 kNdpOptSourceLinkLayer = 1;
   constexpr quint8 kNdpOptTargetLinkLayer = 2;
   bool ndpLinkLayerOption(const uchar *icmp, int len, quint8 optionType, quint64 *mac);
   ```
   Devuelve true solo si `len >= 32`, `icmp[24] == optionType` e `icmp[25] == 1`; en ese caso la MAC son los bytes 26-31.
4. **Dónde se usan:**
   - `DeviceManager::receivePacket`: conserva el mínimo de 32 bytes y la lectura de `dstMac`. Cambia el bucle `_eth_type` por `parseEthVlanTags(..., [this](quint16 t) { return tpidList_.contains(t); }, &tags)`; si falla, `qDebug` y descarte. Después, `dk.setVlan(i, tags.vlan[i])` para cada etiqueta y `pull(tags.ethTypeOffset)`.
   - `DeviceManager::originDevice`: lo mismo. Si falla, `return NULL`.
   - `devicemanager.cpp`: `static_assert(kMaxEmulVlanTags == Device::kMaxVlan, ...)`.
   - `EmulDevice::receivePacket`: `if (pktBuf->length() < 2) return;` antes de leer el EtherType.
   - `receiveArp`: `parseArpIp4`. Si falla, `qDebug` y `return` (antes era `qWarning("Invalid ARP content")`; se baja a `qDebug` para no inundar el log desde la red). Después la comprobación de `tgtIp` y el `switch` con los campos de `ArpIp4`. La respuesta no cambia.
   - `receiveIp4` y `receiveIp6`: la comprobación de longitud va **antes** de leer `pktData[0]`.
   - `receiveIcmp4`: `icmpEchoToReply(pktData, pktBuf->length(), 8, 0)`; solo si devuelve true, `sendIp4Reply`.
   - `receiveIcmp6`: `if (pktBuf->length() < kIcmpHdrLen) return;` antes de leer el tipo. El caso 128 usa `icmpEchoToReply(..., 128, 129)` y solo si devuelve true llama a `sendIp6Reply`.
   - `receiveNdp`: lee el tipo solo cuando ya hay al menos `kIcmpHdrLen` bytes. El NA usa `ndpLinkLayerOption(pktData, len, kNdpOptTargetLinkLayer, &mac)` en lugar de leer `[24..31]` a mano.
   - `sendNeighborAdvertisement`: `const int icmpLen = pktBuf->length();` al principio, **antes** de cualquier `push`. El TLV de origen se lee con `ndpLinkLayerOption(pktData, icmpLen, kNdpOptSourceLinkLayer, &mac)`.
   - `common/netdefs.h`: añadir el `#define _NET_DEFS_H` que falta.
   - En los descartes nuevos que provoca la red, `qDebug`, no `qWarning`. El rechazo RPC usa `qWarning`, uno por conexión.

## Alcance permitido
- `rpc/rpcmsglimit.h` (nuevo), `rpc/rpcconn.cpp`, `rpc/CMakeLists.txt` (solo añadir la cabecera)
- `server/emulparse.h` (nuevo), `server/emuldevice.cpp`, `server/devicemanager.cpp`
- `common/netdefs.h` (solo el `#define` de la guarda)
- `tests/tst_netinput.cpp` (nuevo) y su entrada en `tests/CMakeLists.txt`

## Fuera de alcance
- El FIXME del `pktBuf` compartido en broadcast (`devicemanager.cpp:284-290`) y el equilibrio de `push`/`pull` entre dispositivos.
- El límite de conexiones RPC, la autenticación y las respuestas que lee el cliente (`rpc/pbrpcchannel.cpp`, que no se toca).
- Varios mensajes RPC en un mismo `readyRead`, y la desincronización si falla `ParseFromBoundedZeroCopyStream`.
- `Device::isOrigin`, `neighborMac` y `resolveNeighbor` (camino TX de streams locales; ya comprueban la longitud, `server/device.cpp:254-387`), y `bsdhostdevice.cpp`.
- Validar el checksum, el IHL y opciones de IPv4, el total length, y lo que pide la RFC 4861 en NS/NA.
- Cualquier cambio de formato en el cable o en `.proto`.

## Interfaces y compatibilidad
- **C++/Qt/API:** las de arriba. `emulparse.h` y `rpcmsglimit.h` no dependen de protobuf ni de Qt Network.
- **Protobuf:** sin cambios.
- **Sesiones y PCAP:** sin cambios. Un `modifyStream` de más de 64 MiB se rechaza con error y se cierra la conexión; es la decisión del usuario.
- **Windows y Linux:** código portable (sin pcap ni Win32 en las cabeceras nuevas).
- **Compatibilidad hacia atrás:**
  - Los clientes 1.3.0 siguen funcionando con mensajes de hasta 64 MiB.
  - Se dejan de responder los ecos ICMP de menos de 8 bytes.
  - Se descartan las tramas con más de 4 etiquetas VLAN.

## Dependencias y licencia
- **Dependencia nueva o cambiada:** ninguna.
- **Aprobación:** no hace falta.

## Tests
`tests/tst_netinput.cpp` (cabecera GPL), con esta entrada en `tests/CMakeLists.txt`:
```cmake
# Bounded parsing of drone's network input (server/emulparse.h, rpc/rpcmsglimit.h)
ost_add_test(tst_netinput
    INCLUDES ${PROJECT_SOURCE_DIR}/server ${PROJECT_SOURCE_DIR}/common
             ${PROJECT_SOURCE_DIR}/rpc)
```
**Técnica de guarda:** se construye el mensaje completo y válido y se pasa un `len` menor. Los bytes de después de `len` son válidos, así que una función que leyera de más devolvería true. Debe devolver false y, si escribe, no tocar el buffer. Las constantes `static constexpr` que se pasen a `QCOMPARE` se copian a una local (uso ODR, patrón de `tests/tst_sign.cpp:19-21`).

- **RPC:**
  - `rpcLimitConstants`: 64 MiB y 64 KiB exactos.
  - `rpcLengthLimit_data`/`rpcLengthLimit`:
    - con la comprobación hecha: 0 → true, 64 MiB → true, 64 MiB + 1 → false, `0xFFFFFFF8` → false, `0xFFFFFFFF` → false;
    - sin hacer: 0 → true, 64 KiB → true, 64 KiB + 1 → false, 64 MiB → false.
- **Ethernet/VLAN:**
  - `ethUntagged`;
  - `ethVlanTags_data`/`ethVlanTags`: 1, 2 y 4 etiquetas, con valores, `count`, `ethTypeOffset` y `ethType`;
  - `ethTooManyTags`: 5 etiquetas → false;
  - `ethCutFrames_data`/`ethCutFrames`: cada longitud de 13 a 12 + 4·n + 1 con guarda → false;
  - `ethNotTpid`: `0x8100` cuando el predicado no lo acepta → 0 etiquetas.
- **ARP:**
  - `arpValid` (petición: todos los campos);
  - `arpPadded` (46 bytes → true);
  - `arpTooShort_data`/`arpTooShort` (de 0 a 27 con guarda → false);
  - `arpInvalidFields_data`/`arpInvalidFields` (htype, ptype, hlen y plen → false).
- **ICMP:**
  - `icmp4EchoToReply`: con el checksum correcto de entrada, la salida es de tipo 0 y su suma de complemento a uno vale `0xFFFF`;
  - `icmp6EchoToReply`: 128 → 129, mismo criterio de checksum;
  - `icmpNotEcho`: false y el buffer sin cambios;
  - `icmpEchoTooShort_data`/`icmpEchoTooShort`: de 0 a 7 con guarda → false y el buffer sin cambios.
- **NDP:**
  - `ndpOptionValid_data`/`ndpOptionValid`: origen (1) y destino (2), con la MAC;
  - `ndpOptionCut_data`/`ndpOptionCut`: de 24 a 31 con guarda → false;
  - `ndpOptionWrongType`;
  - `ndpOptionWrongLength`: `icmp[25] != 1` → false.
- **Longitud negativa:** `negativeLength`, que devuelve false en todas las funciones.
- **Regresión:** ctest completo (17 tests actuales más `tst_netinput`).
- **Linux:** no se compila en esta tarea (OST-009).
- **Fixtures:** solo buffers en memoria; sin red.

## Criterios de aceptación
- [ ] TDD: primero el test y el fallo real (no compila porque no existen las cabeceras); después la implementación.
- [ ] `tst_netinput` pasa, y `ctest --preset msvc-release --timeout 60` sale entero en verde, con la salida real en el informe.
- [ ] Build Release sin `warning C` nuevos en los archivos tocados (forzar su recompilación).
- [ ] `git diff --check` limpio. Archivos en LF (`.gitattributes` es `eol=lf`).
- [ ] Linter de `qt-cpp-review` ejecutado sobre los archivos tocados, con su salida en el informe.
- [ ] No se modificó ningún archivo fuera del alcance; sin commit (lo hace Opus).
- [ ] Comandos de test exactos y resultados reales en el informe.

## Riesgos y rollback
- **Un cliente legítimo supera los 64 MiB** (decenas de miles de streams en un puerto): recibe el error y se cierra la conexión. Está documentado; el límite es una constante.
- **Cambio de comportamiento en la emulación** (ecos cortos, más de 4 VLAN): son entradas fuera de norma.
- **Sin validar:** la prueba con la GUI conectada a drone en local (streams, estadísticas, ARP y ping de la emulación) necesita la aprobación del usuario y se hace juntos. El implementer **no** la hace.
- **Rollback:** `git revert` del commit de OST-005b.

## Aprobaciones
- **Revisión de Opus:**
  - **Ronda 1: FAIL (menor).** Ningún fallo de límites ni de memoria. Correcciones pedidas:
    - `minLen` de `receiveNdp`, más legible (82);
    - la elección del límite RPC estaba escrita dos veces (66);
    - una cabecera rechazada podía volver a procesarse mientras el socket se cerraba (62);
    - faltaba el test de que `parseEthVlanTags` no toca `*tags` cuando falla.
  - **Ronda 2: PASS.** Llegan `rpcMaxMessageLength()`, la guarda `state() != ConnectedState` en `on_clientSock_dataAvail`, el `minLen` simplificado y los tests `rpcMaxLength` y `ethFailureLeavesTags`.
  - Desviaciones aceptadas:
    - el `static_assert` está en `EmulDevice::encapSize()`, porque `Device::kMaxVlan` es `protected`;
    - `kBcastMac` de `devicemanager.cpp` pasa a venir de `netdefs.h`, con el mismo valor.
- **Aprobación del usuario:** aprobada para el diseño: límite de "64 MiB (Recomendado)" y alcance "ARP, ICMP y NDP (Recomendado)", con "Sigue con OST-005b". La prueba en vivo con GUI y drone queda pendiente y se hará juntos.
