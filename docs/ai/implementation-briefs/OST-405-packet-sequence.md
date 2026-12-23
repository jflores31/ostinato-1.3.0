# Brief de implementación — OST-405: número de secuencia y de ejecución en la firma (GEN-009, GEN-010)

- **Plan:** `docs/superpowers/plans/2026-12-18-ostinato-next-fase3-motores-generacion-cli.md`, tarea OST-405
- **Riesgo (§34.7):** alto — cambia la ruta de envío de drone y añade un dato al formato de la firma que va por la red
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase3-a8861c`, rama `JeshuF/next-fase3-a8861c`, base `81c337b` (OST-404c)

## Objetivo
Un stream con `sequence_numbers` lleva en la firma de cada paquete un número que sube de uno en uno y otro que distingue cada envío, con los checksums bien. OST-406a los usará para contar pérdidas, duplicados y desorden.

## Comportamiento actual (evidencia)
- `common/sign.h:28-57`: la firma va al final de la trama: `End (1) | puerto TX (2) | GUID (4) | T-Tag (2) | magic (4)`, 13 bytes. Cada TLV es valor, y luego un byte con la longitud (3 bits) y el tipo (5 bits).
- `common/sign.cpp:288-330`: `packetGuid()` y `packetTtagId()` recorren los TLV desde el final y saltan los que no conocen, también en 1.3.0.
- `common/streambase.cpp:676-722`: una trama en la que no cabe todo **se corta por el final**. Sin el magic, la firma no existe y las estadísticas del stream se pierden sin avisar.
- `server/txpacket.h:46-79`: `sendTxPacket()` escribe el T-Tag, envía y restaura los bytes. El checksum no se corrige (código apagado con `#if 0`, `server/pcaptxthread.cpp:590-612`): el paquete con T-Tag sale con el checksum TCP o UDP mal.
- `server/pcaptxthread.cpp:395-404`: en Windows, `pcap_sendqueue_transmit()` envía la cola entera si no hay T-Tag. Si lo hay, y en Linux siempre, va paquete a paquete.
- `common/packet.cpp:24-117`: `Packet::l4ChecksumOffset()` da la posición del checksum de TCP y UDP. Hoy solo la usa código apagado.
- El GUID lo escribe el usuario y vale 0 si no lo hace: varios streams pueden compartirlo.

## Dos cambios de fondo respecto al plan
**1. Un solo TLV de 4 bytes, en lugar de dos.** El plan añade 8 bytes (secuencia de 32 bits y ejecución de 16). En una trama IPv4/UDP de 64 bytes quedan 18 para la firma:

| Firma | Bytes | IPv4/UDP | con VLAN | IPv4/TCP | IPv6/UDP |
|---|---|---|---|---|---|
| hoy | 13 | 64 | 64 | 71 | 79 |
| plan | 21 | **67** | 71 | 79 | 87 |
| este brief | 18 | **64** | 68 | 76 | 84 |

(trama mínima, FCS incluido). Con el plan, una prueba con tramas UDP de 64 bytes, la más común, perdería la firma entera. La secuencia queda en 24 bits y la ejecución en 8. La secuencia da la vuelta cada 16,7 millones de paquetes (unos 17 s a un millón de pps). No afecta a la pérdida, que es `tx_pkts − rx_unique`; solo un corte de más de 8 millones de paquetes se confundiría con desorden.

**2. El checksum se corrige al enviar.** Con T-Tag sale mal un paquete cada 5 s; con secuencia saldrían mal todos, y un firewall o un host los tiraría: el usuario vería una pérdida que no existe. La corrección es la de RFC 1624, probada en 200 000 casos contra el recálculo completo (`out/ost404b/seq405.py`).

## Comportamiento deseado

### 1. Formato (`common/sign.{h,cpp,proto}`)
- `sign.proto`: `optional bool sequence_numbers = 2;`
- **TLV de secuencia:** tipo 5, longitud 4, byte `0x85`. Valor: ejecución (8 bits) y secuencia (24 bits), big endian. Va justo antes del TLV del puerto TX:
```
 [ -4] magic   [ -6] T-Tag   [-10] GUID   [-12] puerto TX
 [-13, 1 byte ] 0x85
 [-17, 4 bytes] ejecución, secuencia
 [-18, 1 byte ] End
```
- **`StreamBase` escribe una marca, no la secuencia:** los 4 bytes a 0 y el tipo 6 (byte `0x86`), como hace el T-Tag con `0x22`. drone pone `0x85` al enviar. Así una captura reenviada que ya lleva `0x85` sale intacta, y una trama exportada a PCAP sin pasar por drone no parece tener la secuencia 0.
- Con `sequence_numbers` apagado la firma es la de hoy, byte a byte, y el árbol del paquete de la GUI no cambia.
```cpp
// false unless there is a whole signature with a GUID and a sequence TLV
static bool packetSequence(const uchar *pkt, int pktLen, uint *guid, quint32 *seq, quint8 *job);
```

### 2. `Packet::l4ChecksumOffset()`
- También ICMP (1), IGMP (2) e ICMPv6 (58), los tres en el byte 2. Un túnel (IP sobre IP, GRE) sigue dando 0.
- Hasta ahora solo la usaba código apagado. Da 0 donde lo que hay en esa posición no es un checksum: un fragmento IPv4 o IPv6 que no es el primero, y detrás de AH o ESP (se quitan 50 y 51 de `kIp6ExtensionHeaders`).
- Un parámetro de salida opcional con el protocolo, para distinguir UDP.

### 3. Sellado (`server/txpacket.h`, sin pcap)
```cpp
// The sequence counters of a packet list, one per GUID: streams that share a
// GUID share its sequence, because the receiver tells them apart by nothing else
class SequenceCounters {
public:
    void clear();                      // a new list
    void add(uchar *pkt, int pktLen);  // pkt is in the list: its slot gets its index
    bool isEmpty() const;              // no packet to number
    void startJob();                   // a new transmission: from 0, the next job
    ...
};
template <class SendFn>
bool sendTxPacket(SendFn &&send, uchar *pkt, int pktLen, bool ttag, quint8 ttagId,
                  SequenceCounters *sequence = nullptr);
```
- `add()` solo toma los paquetes con la marca `0x86` y una firma completa. Deja en el hueco el índice (32 bits) de una entrada con el contador de su GUID y la posición de su checksum, calculada ahí y no en cada envío. Las entradas se buscan con un `QHash`: puede haber decenas de miles de streams.
- Al enviar se escribe `0x85`, la ejecución y la secuencia, se corrige el checksum, se envía y se restauran los bytes de la lista, checksum incluido.
- **El número solo avanza si el envío sale bien:** un fallo local no es un hueco en la red.
- La corrección parte de los bytes con los que `StreamBase` calculó el checksum: la marca `0x86` con el hueco a 0 y el T-Tag vacío. Cubre también el T-Tag cuando el paquete lleva los dos.
- En UDP, un checksum 0 (desactivado) se queda en 0, y un resultado 0 se escribe `0xFFFF`. En los demás protocolos, 0 es un valor más y se corrige.
- Un checksum cuya posición no queda entera antes de la firma no se toca.
- Un paquete sin la marca, demasiado corto o con un índice fuera de rango se envía sin tocar.
- Sin reservas de memoria al enviar.
- La primera ejecución es un número al azar, para que un drone reiniciado no repita la última.

### 4. `PcapTxThread`
- `appendToPacketList()` llama a `add()` con la copia de la cola; `clearPacketList()`, a `clear()`; `start()`, a `startJob()`.
- Con contadores no se usa `pcap_sendqueue_transmit()`.

### 5. Capacidades (`common/enginecapabilities.cpp`)
- `pcapCapabilities()` anuncia la firma `"sequence"`; `legacyCapabilities()`, no.
- `validateStreams()` y `refusedStreams()`: `sequence_numbers` a verdadero en un motor sin ella da `unsupported_feature` en `stream[i].protocol[j].sequence_numbers`. Así la GUI, la CLI, drone y el exportador a Python la rechazan como lo demás de OST-404b.

### 6. Documentos
- `docs/next/ARCHITECTURE.md`: el formato de la firma. `docs/next/SCENARIO_FORMAT.md`: cómo se pide, las tramas mínimas de la tabla, que en Windows va paquete a paquete (más lento) y que un túnel queda con el checksum interior mal. `docs/next/ADR-0005-traffic-backend.md`: `sequence` en `signatures`. `CLAUDE.md`: una frase.

## Alcance permitido
`common/sign.{h,cpp,proto}`, `common/packet.{h,cpp}`, `common/enginecapabilities.{h,cpp}`, `server/txpacket.h`, `server/pcaptxthread.{h,cpp}`, `tests/tst_sign.cpp`, `tests/tst_txpacket.cpp`, `tests/tst_txbench.cpp`, `tests/tst_generation.cpp`, `tests/tst_enginecapabilities.cpp`, `tests/tst_pcapbackend.cpp`, `tests/tst_streamdialog.cpp`, `tests/compatfixtures.h`, `tests/CMakeLists.txt` y los cuatro documentos.

## Fuera de alcance
- **Recibir y contar** la secuencia: OST-406a.
- **Activarla en la GUI:** el plan lo deja para GUI-001 (Fase 4). Se pide en un escenario o en un `.ostm`; el diálogo del stream la conserva.
- **El checksum de los paquetes con T-Tag y sin secuencia:** igual que hoy.
- **Avisar de una firma que no cabe:** ya pasa hoy sin secuencia. Seguimiento.
- `git`: el implementer no hace commits.

## Interfaces y compatibilidad
- **Protobuf:** un campo `optional` nuevo, en `compatFieldsAfterFixtures()`. Los fixtures no se regeneran.
- **Drone 1.3.0:** no se le envía un stream con secuencia. Si recibe esos paquetes por la red, salta el TLV y cuenta el GUID como siempre.
- **Sesiones y PCAP:** 1.3.0 pierde el campo al abrir un archivo que lo tenga, como los de OST-404b.
- **Sin secuencia:** los mismos bytes y la misma ruta de envío que hoy.

## Dependencias y licencia
Ninguna.

## Tests
Primero los tests, vistos en rojo.

| Test | Qué comprueba |
|---|---|
| **`tst_sign`** | |
| `sequenceRoundTrip` | ejecución 0xAB y secuencia 0x123456 en su sitio |
| `sequenceShortPackets`, `sequenceForgedLen` | nunca lee fuera del paquete; falso con la firma incompleta |
| `sequenceAbsentIsFalse` | falso con la firma de hoy |
| `oldParserSkipsSequence` | `packetGuid()` y `packetTtagId()` dan lo mismo con el TLV que sin él |
| `trailerBytes` | la firma apagada es la de hoy (13 bytes) y la encendida, la de arriba con la marca `0x86` (18), también en IPv4/UDP de 64. `packetSequence()` da falso con la marca |
| **`tst_txpacket`** | |
| `stampWritesAndRestores` | lo que ve el envío, y los bytes de la lista después, con éxito y con fallo |
| `countersPerGuid` | dos GUID por separado; dos streams con el mismo GUID, una sola secuencia |
| `failedSendKeepsNumber` | el siguiente paquete lleva el mismo número |
| `sequenceWraps` | de 0xFFFFFF a 0, sin tocar la ejecución |
| `newJobStartsAtZero` | `startJob()` sube la ejecución y pone a 0 |
| `stampWithTtagKeepsBoth` | T-Tag y secuencia a la vez |
| `notStamped` | sin TLV, corto, con índice fuera de rango y con `0x85` ya puesto (captura reenviada): se envía igual y sin tocar, y la lista solo con ellos deja `isEmpty()` a verdadero |
| `l4ChecksumOffset` (por datos) | TCP, UDP, ICMP, IGMP e ICMPv6, con VLAN y con extensiones IPv6; 0 en un fragmento que no es el primero, tras AH o ESP, en un túnel y en un paquete cortado |
| `stampedChecksums` (por datos) | con tramas de `StreamBase`: IPv4 y IPv6 con UDP y TCP, ICMP, IGMP, VLAN; longitud par e impar; con y sin T-Tag: el checksum recalculado entero es correcto. UDP con checksum 0 sigue en 0; TCP con checksum 0 se corrige |
| **`tst_enginecapabilities`** | el motor de 1.3.0 rechaza la secuencia y el `pcap` la acepta |
| **`tst_pcapbackend`** | en Linux, `PcapTxThread` con `pcap_open_dead()` y una lista con secuencia: cuenta los fallos y la lista queda como estaba |
| **`tst_streamdialog`** | el diálogo conserva `sequence_numbers` |
| **`tst_txbench`** | filas de 64 y 1518 bytes con secuencia |

## Criterios de aceptación
- [x] Los tests nuevos se vieron fallar antes de implementar y pasan después (con las excepciones del informe)
- [x] Un stream sin `sequence_numbers` da los mismos bytes que hoy (`tst_compatfixtures` y `seededFramesGolden` sin cambios)
- [x] Todos los checksums de `stampedChecksums` son correctos
- [ ] `tst_txbench`: las filas sin secuencia dentro del 10 %; las nuevas, en el informe. **No se cumple:** de +10 a +19 % (ver el informe)
- [x] ctest entero en las cinco configuraciones, sin avisos nuevos y con 0 informes de ASan y UBSan
- [x] No se modificó ningún archivo fuera del alcance
- [x] Comandos de test exactos y resultados reales en el informe

### Prueba en vivo (Opus, con permiso del usuario justo antes)
Solo en el loopback de Npcap, con un drone aparte en `127.0.0.1` y `PortList/Include` de solo loopback, en una copia nueva dentro de `out/`:
- [x] 1000 paquetes UDP de 64 bytes con secuencia, a 200 pps, capturados con `dumpcap` en ese mismo adaptador
- [x] La secuencia va de 0 a 999, la ejecución es la misma en todos y el checksum UDP es correcto
- [x] Un segundo envío empieza en 0 con la ejecución siguiente

**Hecha el 2026-12-23** con permiso del usuario («Si , lanzalo»), junto con la de OST-406a y sobre el commit `07624b5`: dos envíos de 1000 paquetes, 0 fallos y 2000 capturados. En cada uno, los números de 0 a 999 en orden, una sola ejecución (la segunda, la siguiente) y los 1000 checksums UDP correctos.

## Informe
- **Rojo:** `powershell.exe -NoProfile -ExecutionPolicy Bypass -File out/ost405/dev.ps1 <tests>` (compila en msvc-release y ejecuta), con los cuerpos vacíos: 3 fallos en `tst_sign`, 67 en `tst_txpacket`, 2 en `tst_enginecapabilities`, 2 en `tst_txbench` y 8 en `tst_compatfixtures`.
- **Verde:** ctest 53/53 en msvc-release, msvc-debug, linux-release, linux-clang-release y linux-asan, con 0 informes de ASan y UBSan.
- **Sin ver fallar:** los que comprueban que algo no cambia (`notStamped`, `sequenceAbsentIsFalse`, `sequenceForgedLen`, `oldParserSkipsSequence`, `editorKeepsSequenceNumbers`, las filas de `l4ChecksumOffset` que ya daban 0). El test del hilo de Linux se vio fallar con dos mutaciones: sin `add()` y sin restaurar.

### La trama UDP de 64 bytes no lleva firma si el stream tiene Payload
- `PayloadProtocol::fieldData()` (`common/payload.cpp:132`) escribe 1 byte aunque no le quede sitio. Ese byte empuja la firma y el corte del final se lleva el magic. Pasa desde 1.3.0 con cualquier firma que ocupe justo el hueco (hoy, IPv4/TCP de 71).
- Con Payload, que es lo normal, la trama mínima es un byte mayor que la de la tabla: **65** en IPv4/UDP, 69 con VLAN, 77 en IPv4/TCP y 85 en IPv6/UDP. Sin Payload, los valores de la tabla.
- El archivo está fuera del alcance aprobado y no se tocó. `trailerBytes(on, with a payload)` lo deja como fallo esperado (`QEXPECT_FAIL`), y `SCENARIO_FORMAT.md` da los valores reales.

### Coste del envío
`tst_txbench -median 5 sendTxPacket`, 5 pasadas alternas de la base (`81c337b`) y de este código, mediana en ns por paquete:

| Fila | Antes | Después | |
|---|---|---|---|
| 64 bytes | 3,8 | 4,3 | +13 % |
| 64 bytes, T-Tag | 4,7 | 5,6 | +19 % |
| 1518 bytes | 3,9 | 4,3 | +10 % |
| 1518 bytes, T-Tag | 4,7 | 5,5 | +17 % |
| con secuencia | | 21 | |

El criterio del 10 % no se cumple. Son de 0,4 a 0,9 ns, menos del 0,04 % de los 2,4 µs que cuesta como poco un envío real (`docs/next/TX_BASELINE_REPORT.md`). Forzar la llamada en línea no lo cambió.

### Desviaciones aceptadas
- `stampedChecksums` está en `tst_txpacket` y su trama pequeña es de 65 bytes.
- `PcapTxThread` declara amigo a `TestPcapBackend`, para comparar los bytes de la lista.
- `kTypeLenEnd` y `kTypeLenGuid` pasan a ser públicos en `SignProtocol`.

### Límites conocidos
- No se corrige el checksum en una trama 802.3 (LLC/SNAP), en el interior de un túnel, tras AH o ESP, ni si la firma cae en un fragmento que no es el primero.
- Si una longitud IP o UDP puesta a mano deja la firma fuera del datagrama, un checksum bueno sale mal.
- La memoria de los contadores no entra en el límite de la lista de paquetes: es una entrada por GUID y posición del checksum, no por paquete.

## Riesgos y rollback
- **El envío se vuelve más lento con secuencia:** paquete a paquete en Windows. Está documentado y solo afecta a quien la pide.
- **Se estropea una trama de la lista:** cada envío la restaura; lo cubren `stampWritesAndRestores` y el test con el hilo de verdad.
- **Un checksum puesto a mano** se mueve con la misma diferencia: si estaba mal, sigue mal.
- **Una ejecución de 8 bits** se repite tras 256 envíos. OST-406a debe comparar con la última vista, no por orden.
- **Rollback:** revertir el commit. Ningún archivo de usuario cambia de formato.

## Aprobaciones
- Revisión de Opus: hecha (`qt-cpp-review` con su linter y `ecc:security-review`, en línea). Retoques: un comentario mal cortado y el límite de la longitud puesta a mano, en `SCENARIO_FORMAT.md`. La prueba en vivo se hizo después, el mismo día.
- Aprobación del usuario: sí, 2026-12-23 («Sí, apruébalo»), para implementarlo y hacer el commit en local. No incluye la prueba en vivo, push, PR ni merge.
- Cerrado por Opus después de la aprobación, sin cambiar lo que va por la red: la marca `0x86`, el checksum 0 fuera de UDP, y los fragmentos, AH y ESP.
