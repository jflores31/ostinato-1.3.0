# Brief de implementación — OST-005: errores de envío y restauración de la T-Tag

- **Plan:** Ostinato Next Plan Maestro, Fase 1, Tarea 5 (§28 F-07, F-09; Review Focus 5)
- **Riesgo (§34.7):** medio — toca el bucle de transmisión de drone y sus contadores, sin dependencias nuevas ni red real en los tests
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `474157d`

## Objetivo
Un paquete cuyo envío falla no cuenta como enviado, ni en los contadores del puerto ni en las estadísticas por stream. La T-Tag escrita en el paquete se restaura siempre. Los fallos se avisan con un `qWarning` limitado.

## Comportamiento actual (evidencia del scout, verificada por Opus)
- `server/pcaptxthread.cpp:511-513`: se ignora el retorno de `pcap_sendpacket`, y `stats_->pkts`/`bytes` suben igual.
- `server/pcaptxthread.cpp:325-329` (camino rápido de Windows): `int ret = pcap_sendqueue_transmit(...)` devuelve `u_int`, los bytes del buffer de la cola que se enviaron. `ret >= 0` es siempre cierto, así que un envío parcial cuenta todo `seq->packets_`.
- `stats_->pkts` hace tres papeles a la vez:
  - **Contador del puerto:** se lee en `server/pcaptxstats.cpp:77-78`.
  - **Reloj de la T-Tag:** `pcaptxthread.cpp:304` (`nextTtagPkt_ = stats_->pkts + firstTtagPkt_`) y `:453` (`stats_->pkts == nextTtagPkt_`).
  - **Posición para las estadísticas por stream:** `updateTxStreamStats`, en `:548-560` y `:598-641`, recorre el buffer suponiendo que cada incremento es un paquete en orden.

  Si solo se cuentan los éxitos sin separar estos papeles, la T-Tag caería en el paquete equivocado. Puede ser uno sin trailer de firma, al que se le escribirían y "restaurarían" bytes de la carga, y el buffer se reutiliza en cada repetición. Además, las estadísticas por stream se desalinearían.
- `server/pcaptransmitter.cpp:71-77`: con `adjustRxStreamStats_`, las estadísticas de TX por stream se restan de las de RX. Un paquete fallido que cuente en TX deja la RX negativa para siempre.
- La T-Tag se escribe en `:457-458` y se restaura en `:516-518` escribiendo el placeholder `00 22`, no los bytes originales. Los desplazamientos -5 y -6 van como literales. Hoy no hay ninguna salida que se salte la restauración: el `return -2` de `:532` va después.
- `ttagId_++` y el avance de `nextTtagPkt_` (`:485-489`) ocurren antes del envío.
- "Clear stats" no pone los contadores a cero, usa una época (`abstractport.h:126`).

## Comportamiento deseado
1. **Cabecera nueva `server/txpacket.h`.** Solo inline y plantillas, sin pcap. Incluye `"sign.h"` para las constantes. Contenido:
   - `constexpr int kTtagTypeLenOffset = 5;`, `constexpr int kTtagValueOffset = 6;` y `constexpr int kMinTtagPktLen = 6;`. Son desplazamientos desde el final del paquete; hay que comentar el formato del trailer de `common/sign.h` (`... | TtagId | 0x23 | magic(4)`).
   - `template <class SendFn> bool sendTxPacket(SendFn &&send, uchar *pkt, int pktLen, bool ttag, quint8 ttagId)`:
     - Si `ttag` y `pktLen < kMinTtagPktLen`, devuelve false sin llamar a `send` y sin tocar el buffer.
     - Si `ttag`, guarda los dos bytes originales, escribe `SignProtocol::kTypeLenTtag` en `pkt[pktLen-5]` y `ttagId` en `pkt[pktLen-6]`, llama a `send(pkt, pktLen)` y **restaura los bytes originales** pase lo que pase.
     - Devuelve true solo si `send` devolvió 0, como `pcap_sendpacket`.
   - `constexpr quint64 kTxFailureWarnInterval = 10000;` y `inline bool txFailureWarnNow(quint64 failures)`: true en el fallo 1, 10001, 20001…; false con 0.
   - `struct TxCount { quint64 pkts = 0; quint64 bytes = 0; quint64 bufferBytes = 0; };` y `template <class Hdr> TxCount txPacketsWithin(const char *buffer, quint64 bufferLen, quint64 sentLen)`:
     - Recorre registros `Hdr` + `caplen` bytes y cuenta los que caben enteros en `min(sentLen, bufferLen)`.
     - `bytes` es la suma de `caplen`, y `bufferBytes` el desplazamiento justo después del último registro contado.
     - Se detiene sin leer fuera de `bufferLen` si una cabecera o sus datos no caben.
2. **`server/pcaptxthread.h`:**
   - Miembros nuevos:
     - `quint64 txPktsAttempted_{0};`: posición en la lista de paquetes de la transmisión en curso; es el reloj de la T-Tag y la posición de las estadísticas por stream.
     - `quint64 txFailures_{0};`
     - `StreamStats failedStreamStats_;`: fallos por GUID; solo lo usa el hilo de TX.
   - Quitar `lastStats_` si deja de usarse.
3. **`server/pcaptxthread.cpp`:**
   - **`run()`:** al principio, antes del `goto _exit2`, pone a cero `txPktsAttempted_` y `txFailures_` y vacía `failedStreamStats_`. Además, `nextTtagPkt_ = firstTtagPkt_ < 0 ? std::numeric_limits<quint64>::max() : quint64(firstTtagPkt_)`, en lugar de `:304`. En `_exit`, si `txFailures_ > 0`, un `qWarning` con los fallos y los intentos de esa transmisión.
   - **`sendQueueTransmit()`:**
     - La decisión de la T-Tag pasa a usar `txPktsAttempted_ == nextTtagPkt_`. `ttagId_++` y el avance del marcador siguen donde están.
     - La escritura, el envío y la restauración se sustituyen por `sendTxPacket(<lambda que llama a pcap_sendpacket(p, ...)>, pkt, pktLen, ttagPkt, <ttagId de este paquete>)`. Hay que pasar el id antes del `++`, es decir, el valor que hoy se escribe en `:458`.
     - Los dos bloques `#if 0` del checksum L4 se conservan sin cambios, antes y después de la llamada.
     - Después de cada llamada, `txPktsAttempted_++`.
     - Si el envío sale bien, `stats_->pkts++` y `stats_->bytes += pktLen`.
     - Si falla: `txFailures_++`; si `txFailureWarnNow(txFailures_)`, `qWarning` con el número de fallos y `pcap_geterr(p)`; si `SignProtocol::packetGuid(pkt, pktLen, &guid)`, `failedStreamStats_[guid].tx_pkts++` y `.tx_bytes += pktLen`.
     - Un fallo no detiene la transmisión, igual que hoy: en Linux `ENOBUFS` es transitorio.
   - **Camino rápido de Windows:**
     - El resultado va en un `u_int sent`, y `txPktsAttempted_ += seq->packets_`.
     - Si `sent == seq->sendQueue_->len`, se cuenta como hoy, `overHead` incluido.
     - Si no:
       - `txPacketsWithin<struct pcap_pkthdr>(...)` da lo que se cuenta en `stats_`;
       - `txFailures_ += seq->packets_ - n.pkts`, con el mismo `qWarning` limitado;
       - los registros desde `n.bufferBytes` hasta el final pasan, por GUID, a `failedStreamStats_`;
       - no se actualiza `overHead`, y se sigue igual que antes: `-2` solo si `stop_`.
   - **`updateTxStreamStats()`:**
     - `pkts` pasa a ser `txPktsAttempted_`.
     - En `_done` se resta `failedStreamStats_` de `streamStats_` por GUID, sin bajar de 0, y después se vacía `failedStreamStats_`.
4. **`tests/tst_txpacket.cpp`** y una entrada en `tests/CMakeLists.txt`, con el patrón de `tst_sign`: `SOURCES linkstubs.cpp`, `INCLUDES ${PROJECT_SOURCE_DIR}/server` y `LIBS ostproto ostversion`. No enlaza npcap.

## Alcance permitido
- `server/txpacket.h` (nuevo), `server/pcaptxthread.h` y `server/pcaptxthread.cpp`.
- `tests/tst_txpacket.cpp` (nuevo) y `tests/CMakeLists.txt`.
- Este brief: solo la sección "Aprobaciones", y solo si Opus lo pide.

## Fuera de alcance
- Las esperas que no miran `stop_` (`udelay`, `udelayChunked`, `QThread::usleep`): riesgo abierto de OST-004, para una tarea aparte.
- `volatile bool stop_`/`state_` y la lectura sin sincronizar de `stats_` desde `PcapTxStats`, que ya pasaba antes.
- `bsdhostdevice.cpp:374, 443` y `devicemanager.cpp:309`, que ignoran el retorno del envío de emulación (OST-005b o posterior).
- Un contador de fallos en el protocolo o en la GUI (ANA-001, Fase 3).
- `streamtiming`, `pcaptxttagstats` y el protobuf.
- El build de Linux (Tarea 9).

## Interfaces y compatibilidad
- C++/Qt/API: solo la cabecera nueva y miembros privados; no cambia ninguna firma pública.
- Protobuf, sesiones y PCAP: sin cambios.
- **Windows:** el camino rápido distingue el envío completo del parcial. Se supone que `pcap_sendqueue_transmit` devuelve los bytes del buffer de la cola consumidos, cabeceras incluidas (libpcap `pcap-npf.c`), y eso **no está verificado** en la documentación del SDK. Si en realidad contara solo los datos, se contarían de menos paquetes enviados, nunca de más.
- **Linux:** el mismo código; no se compila aquí (Tarea 9).
- **Compatibilidad hacia atrás:** sin fallos, los contadores y las estadísticas dan lo mismo que hoy; con fallos, dejan de contar los paquetes no enviados.

## Dependencias y licencia
- Ninguna dependencia nueva. Aprobación: no hace falta.

## Tests
- **Unitarios (`tests/tst_txpacket.cpp`)**, con un buffer de prueba y una lambda en lugar de `pcap_sendpacket`:
  - `ttagWrittenDuringSendAndRestored_data/()`: filas `success` (la lambda devuelve 0) y `failure` (devuelve -1). Dentro de la lambda se comprueba que `pkt[len-5] == 0x23` y `pkt[len-6] == ttagId`. Después, que el buffer es idéntico al original, y que el retorno es true en `success` y false en `failure`.
  - `restoresOriginalBytes`: con `0xAB 0xCD` en las posiciones de la T-Tag, quedan `0xAB 0xCD`, no el placeholder.
  - `nonTtagPacketUnchanged`: con `ttag == false`, el buffer no cambia ni durante el envío ni después.
  - `shortTtagPacket_data/()`: con longitudes de 1 a 5 y `ttag`, `send` no se llama, el buffer no cambia y devuelve false. Con 6 sí se envía y se escriben los bytes 0 y 1.
  - `warnNow_data/()`: 0 da false, 1 true, 2 false, 9999 false, 10000 false, 10001 true, 20000 false y 20001 true.
  - `packetsWithin_data/()`, con una `struct` de prueba de 16 bytes con `caplen` y tres registros de `caplen` 60, 100 y 1514:
    - `sentLen` igual al total da los 3 registros;
    - 0 da 0;
    - el final exacto del primer registro da 1;
    - ese final menos 1 da 0;
    - la mitad del segundo da 1;
    - más que `bufferLen` da 3;
    - un `bufferLen` que corta el tercer registro, con `sentLen` enorme, da 2 sin leer fuera.

    En cada caso se comprueban `pkts`, `bytes` y `bufferBytes`.
- **Rojo:** el test se escribe primero y no compila, porque `txpacket.h` no existe. Hay que guardar la salida del compilador.
- **Regresión:** `ctest --preset msvc-release --timeout 60` con los 17 tests en verde, y el build completo sin avisos nuevos (la línea base solo tiene C4273 en `portmanager.cpp` y C4805 en `streamconfigdialog.cpp`).
- **Fixtures:** solo en memoria. **No se transmite nada.** La prueba en el loopback de Npcap se hará con el usuario, con su aprobación.

## Criterios de aceptación
- [ ] `tst_txpacket` en verde, con todos los casos de arriba.
- [ ] En `sendQueueTransmit`, un envío fallido no sube `stats_->pkts`/`bytes`; la T-Tag sigue el reloj de intentos, y los bytes originales se restauran siempre.
- [ ] El camino rápido de Windows no cuenta como enviados los paquetes de un envío parcial.
- [ ] `updateTxStreamStats` usa la posición de intentos y descuenta los fallos por GUID sin bajar de 0.
- [ ] El `qWarning` se limita a los fallos 1, 10001, 20001…, más uno al final si hubo fallos.
- [ ] Build completo sin avisos nuevos y ctest 17/17.
- [ ] No se modificó ningún archivo fuera del alcance.
- [ ] Comandos de test exactos y resultados reales en el informe.

## Riesgos y rollback
- **Si la T-Tag se desalinea, se corrompen paquetes.** El reloj pasa a `txPktsAttempted_`, que sube en cada paquete recorrido, como subía `stats_->pkts` cuando nada fallaba. Con fallos, la T-Tag sigue en su posición.
- **`ttagId_` se consume aunque el envío falle.** Queda un hueco de id en RX, que ya puede pasar por pérdidas.
- **La semántica de `pcap_sendqueue_transmit` no está verificada:** como mucho, se cuentan de menos los envíos parciales.
- **Rollback:** `git revert` del commit de OST-005.

## Aprobaciones
- **Revisión de Opus:**
  - **Ronda 1: FAIL.**
    - `QCOMPARE` hacía uso ODR de `SignProtocol::kTypeLenTtag` (confianza 75).
    - La regla de aviso por rangos vivía en el `.cpp`, sin test (70-72).
    - La resta por stream no tenía test (70).
    - El recorrido del resto en el envío parcial no comprobaba los límites (65).
    - Faltaban casos límite de `txPacketsWithin` (60).
    - Había un id de tarea en el código y faltaba la cabecera GPL del test.
  - **Ronda 2: PASS.**
    - Hay una sola regla `txFailureWarnNow(prev, cur)` y una función `subtractFailedStreamStats`, las dos en `txpacket.h` y con test.
    - El recorrido está acotado y se añadieron los casos límite.
    - Opus pasó a LF `server/pcaptxthread.cpp` y `server/txpacket.h`, que estaban en CRLF contra `.gitattributes`.
- **Semántica de `pcap_sendqueue_transmit`:** confirmada en el SDK. `npcap-api.html:202-205` dice que devuelve los bytes enviados y que un valor menor que el tamaño indica error. `Examples-remote/sendcap/sendcap.c:173` compara con `squeue->len`.
- **Aprobación del usuario:** no hace falta para el código, porque no hay red real, dependencias ni push. La prueba de TX en el loopback de Npcap necesita su aprobación y se hará con él.
