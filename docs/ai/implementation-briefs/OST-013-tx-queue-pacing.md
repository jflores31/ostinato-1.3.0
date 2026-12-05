# Brief de implementación — OST-013: ritmo de TX cuando falla la cola

- **Plan:** Plan Maestro, "Cierre de la Fase 1", Tarea 13 (hallazgo 1 de OST-012).
- **Riesgo (§34.7):** medio. Toca el bucle de TX de drone en Windows. No hay dependencias nuevas, ni cambios de protocolo, ni red real; la comprobación en vivo la hace Opus con el usuario, aparte.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `19de2bc`.
- **Estado:** cerrada el 2026-12-05 con PASS, también en vivo en el loopback (ver "Comprobación en vivo").

## Objetivo
Tras cada `pcap_sendqueue_transmit`, `overHead` suma `usecDuration_ - transcurrido`, tanto si la cola salió entera como si no. Así, con la cola rechazada, el bucle espera lo que dura la cola más `usecDelay_`, y los intentos no superan la tasa configurada. Los contadores y las estadísticas por stream quedan como los dejó OST-005.

## Comportamiento actual (evidencia del scout y de Opus)

**Cola entera.** `server/pcaptxthread.cpp:339-346`:
- suma `seq->packets_` y `seq->bytes_` a `stats_`;
- toma `ovrEnd` y hace `overHead += qint64(seq->usecDuration_) - udiffTimeStamp(&ovrStart, &ovrEnd)`;
- después, `Q_ASSERT(overHead <= 0)`.

**Cola parcial o rechazada.** `server/pcaptxthread.cpp:347-389`:
- cuenta solo los paquetes enteros con `txPacketsWithin<struct pcap_pkthdr>` (`:351-354`);
- suma a `txFailures_` los no enviados y avisa (`:356-363`);
- recorre los registros no enviados desde `n.bufferBytes` para `failedStreamStats_` (`:365-388`);
- **no toca `overHead` y no toma `ovrEnd`.**

**El retardo que sigue.** `server/pcaptxthread.cpp:401-407`: `usecs = seq->usecDelay_ + overHead`. Si es > 0, espera y pone `overHead = 0`; si no, `overHead = usecs`. Después de un fallo solo se espera `usecDelay_`, y la siguiente cola o repetición sale en seguida.

**Antes de OST-005** (`git show 474157d:server/pcaptxthread.cpp`, la misma rama):
- `ret = pcap_sendqueue_transmit(...)` daba los bytes enviados, siempre ≥ 0;
- así que contaba todo como enviado (F-07), pero **sumaba siempre** `usecDuration_ - transcurrido`.

OST-005 (`7ffd90f`) corrigió el recuento y dejó esa suma solo en la rama de éxito.

**El camino largo, `sendQueueTransmit`** (`server/pcaptxthread.cpp:492-619`), ya hace lo correcto:
- calcula la espera de cada paquete antes de enviarlo (`:553-568`);
- un fallo (`:578-596`) solo cuenta, avisa y anota `failedStreamStats_`; el hueco de tiempo del paquete se consume igual.

**Signo de `overHead`:**
- positivo = tiempo que falta esperar; negativo = vamos con retraso;
- tras un fallo inmediato, `usecDuration_ - transcurrido` es positivo, que es justo lo que hace esperar.

**En vivo (OST-012):** el adaptador de loopback rechaza la cola con ERROR_NOT_SUPPORTED. Dio unos 147 000 paquetes fallidos/s con 1644,7 paquetes/s configurados.

**Otros datos:**
- **Tipos** (`server/packetsequence.h:84-91`):
  - `usecDuration_` es `quint64`;
  - `usecDelay_`, `packets_` y `bytes_` son `long`;
  - `bytes_` es la suma de `caplen` (`:61`);
  - `sendQueue_->len` es `u_int` (`server/pcapextra.h:36-41`);
  - `udiffTimeStamp` devuelve `qint64` (`server/timestamp.h:57`, `:81`).
- **`gTicksFreq` es `static` en `server/timestamp.h:72`:** cada unidad de traducción tiene su copia, y solo `pcaptxthread.cpp` la inicializa. Por eso el helper recibe el tiempo transcurrido ya calculado y `txpacket.h` no incluye `timestamp.h`.
- **Plataforma:** la rama solo se compila en Windows (`#ifdef Q_OS_WIN32`, `server/pcaptxthread.cpp:325-399`). `txpacket.h` se compila en las dos plataformas.

## Comportamiento deseado

1. En `server/txpacket.h`, después de `txPacketsWithin` (`:125-147`), el helper nuevo:

   ```cpp
   struct SendQueueResult
   {
       TxCount sent;            // packets sent entirely
       quint64 failures = 0;    // packets of the queue not sent entirely
       qint64 overheadUsec = 0; // usecDuration - usecElapsed, whatever was sent
   };

   template <class Hdr>
   SendQueueResult sendQueueResult(const char *buffer, quint64 len,
                                   quint64 sentLen, quint64 packets,
                                   quint64 bytes, qint64 usecDuration,
                                   qint64 usecElapsed);
   ```

   - Si `sentLen >= len`, la cola salió entera: `sent = {packets, bytes, len}` sin recorrer el buffer (como hoy, con `packets_` y `bytes_`) y `failures = 0`.
   - Si no, `sent = txPacketsWithin<Hdr>(buffer, len, sentLen)` y `failures = packets - min(sent.pkts, packets)`.
   - `overheadUsec = usecDuration - usecElapsed` siempre.
   - Lleva un comentario de dos o tres líneas que explique por qué la duración se suma también tras un fallo: el camino largo consume el hueco de cada paquete igual, y sin esto la cola siguiente sale en seguida.
   - El plan fijaba la firma sin `bytes`. Se añade para no recorrer el buffer cuando la cola sale entera; es una desviación aprobada por Opus.

2. En `server/pcaptxthread.cpp:331-391` (solo esta rama):
   - `ovrEnd` se toma justo después de `pcap_sendqueue_transmit`, en todos los casos.
   - Se llama al helper con:
     - `seq->sendQueue_->buffer`, `seq->sendQueue_->len`, `sent`;
     - `quint64(seq->packets_)`, `quint64(seq->bytes_)`;
     - `qint64(seq->usecDuration_)`, `udiffTimeStamp(&ovrStart, &ovrEnd)`.
   - `stats_->pkts += r.sent.pkts; stats_->bytes += r.sent.bytes; overHead += r.overheadUsec;` van sin condición.
   - **Si no hubo fallos:** se mantiene `Q_ASSERT(overHead <= 0)`.
   - **Si los hubo:**
     - se suman a `txFailures_`;
     - el aviso es el mismo (`txFailureWarnNow` y el mismo `qWarning`);
     - el recorrido de `failedStreamStats_` es el mismo, desde `r.sent.bufferBytes`.
   - `txPktsAttempted_ += seq->packets_` y `if (stop_) ret = -2;` no cambian.

3. `tests/tst_txpacket.cpp:307` tiene un byte 0x7F escrito tal cual entre comillas (`QByteArray(10, '<0x7F>')`). Pasa a `QByteArray(10, '\x7f')`: es el mismo valor, escrito de forma legible.

## Alcance permitido
- `server/txpacket.h`
- `server/pcaptxthread.cpp`, solo la rama de `pcap_sendqueue_transmit` (`:331-391`)
- `tests/tst_txpacket.cpp`

## Fuera de alcance
- `sendQueueTransmit()` y la rama de Linux.
- El bloque de retardo (`:401-413`) y el retardo de repetición (`:421-428`).
- `server/timestamp.h`: el `static gTicksFreq` y el `#ifdef USE_NSEC_TIMESTAMP` muerto; se anotan como riesgos.
- `usecDelay_` como `long`.
- Los briefs de tareas anteriores.
- `tests/CMakeLists.txt`: `tst_txpacket` ya incluye `server` y enlaza `ostproto` (`:122-126`).

## Interfaces y compatibilidad
- **C++/Qt/API:** `SendQueueResult` y `sendQueueResult<Hdr>` nuevos en `txpacket.h`, solo con tipos de Qt (sin pcap ni `timestamp.h`).
- **Protobuf:** ninguno.
- **Sesiones y PCAP:** ninguno.
- **Windows:** cambia el ritmo tras un fallo de la cola; el resto queda igual.
- **Linux:** solo compila el helper (los tests lo usan).
- **Compatibilidad hacia atrás:** con la cola entera, el comportamiento es el mismo. Con un fallo, se vuelve a esperar como antes de OST-005.

## Dependencias y licencia
- **Dependencia nueva o cambiada:** ninguna.
- **Aprobación:** no hace falta.

## Tests
- **Unitarios** en `tests/tst_txpacket.cpp`, con `threeRecords()` (registros de `TestHdr` con caplen 60, 100 y 1514; `TestHdr` mide 16 bytes). Una tabla de datos `sendQueueResult` con `packets = 3` y `bytes = 1674`; las columnas son `sentLen`, `usecDuration`, `usecElapsed` y lo esperado:

  | Fila | `sentLen` | Duración / transcurrido | Esperado |
  |---|---|---|---|
  | `full` | tamaño del buffer | 1 000 000 / 1 200 000 | `sent.pkts == 3`, `sent.bytes == 1674`, `failures == 0`, `overheadUsec == -200000` |
  | `partial` | 192, dos registros enteros (2×16 + 60 + 100) | 1 000 000 / 100 | `sent.pkts == 2`, `sent.bytes == 160`, `failures == 1`, `overheadUsec == 999900` |
  | `cutInThird` | 192 + 16 + 10 | 1 000 000 / 100 | `sent.pkts == 2`, `failures == 1` |
  | `rejected` | 0 | 1 000 000 / 50 | `sent.pkts == 0`, `sent.bytes == 0`, `failures == 3`, `overheadUsec == 999950` |

- **Regresión:** los tests actuales de `tst_txpacket` y los 18 de ctest.
- **Windows:** build completo y `ctest --preset msvc-release`.
- **Linux:** en WSL, `cmake --build --preset linux-release` y `ctest --preset linux-release`. Si WSL no está disponible, se dice con la salida real.
- **Fixtures:** offline, generados por el test. La comprobación en vivo en el loopback la hace Opus con el usuario: no la hagas tú.

## Criterios de aceptación
- [ ] La fila `rejected` (u otra) falla antes de implementar: vale el error de compilación porque el helper no existe. Se muestra la salida.
- [ ] Las dos ramas de `pcaptxthread.cpp` suman `r.overheadUsec` a `overHead`, y `ovrEnd` se toma en todos los casos.
- [ ] Los contadores (`stats_`, `txFailures_`, `failedStreamStats_`, `txPktsAttempted_`) se comportan igual que antes con cola entera, parcial y rechazada.
- [ ] `ctest --preset msvc-release`: 18/18, con la salida real. Ningún aviso nuevo de compilación respecto a la base.
- [ ] `ctest --preset linux-release` en WSL en verde, o el motivo real de que no se pudiera.
- [ ] No se modificó ningún archivo fuera del alcance.
- [ ] Comandos de test exactos y resultados reales en el informe.

## Riesgos y rollback
- **Si el helper calculara mal `failures` o `bytes`,** los contadores de Tx mentirían. Lo cubren las cuatro filas del test.
- **Con una NIC real que falle a ratos,** ahora el bucle espera la duración de la cola fallida. Es el comportamiento anterior a OST-005 y el del camino largo.
- **Rollback:** `git revert` del commit de OST-013.

## Aprobaciones
- **Revisión de Opus, 2026-12-05, ronda 1: PASS.**
  - **Diff:** 3 archivos, 99 inserciones y 17 borrados, todo dentro del alcance. `git diff --check` limpio; 0 CR y 0 bytes > 127 en lo tocado.
  - **Test en rojo antes de implementar:** `cmake --build --preset msvc-release --target tst_txpacket` falló con `error C2065: 'SendQueueResult': identificador no declarado` (`tests\tst_txpacket.cpp(378)`).
  - **Después:**
    - build completo de Windows sin avisos nuevos en lo recompilado;
    - `tst_txpacket` con `Totals: 46 passed, 0 failed`, las 4 filas nuevas incluidas;
    - `ctest --preset msvc-release` 18/18;
    - en WSL, `ctest --preset linux-release` 18/18.
  - **Linter:** `qt_review_lint.py` no da nada en las líneas cambiadas.
  - **Aviso de GCC en `server/pcaptxthread.cpp:284`** (`%d` con `qsizetype`): no es nuevo, porque la línea es igual en la base.
  - **Corrección de Opus al cerrar:** solo la redacción de los comentarios del helper y de la rama.
- **Aprobación del usuario:** no hacía falta para el código (riesgo medio). La comprobación en vivo la aprobó: "Sí, en el loopback".

## Comprobación en vivo (2026-12-05)
- **Montaje:**
  - drone de esta build, en `out/live-test/dist`, con `RpcServer/Address=127.0.0.1` y `PortList/Include=Adapter for loopback traffic capture` en `bin/drone.ini`. Solo expone el adaptador de loopback.
  - La GUI arrancada con `-c`.
  - Log de drone con `-d` y una copia con la hora de cada línea, en `out/live-test/drone-ost013.log` y `drone-ost013-timed.log` (fuera de git).
- **El paso 5 del plan no servía tal como estaba escrito** (10 paquetes/s y "unos 10 fallos/s"):
  - En Windows, drone agrupa 256 paquetes por cola (`minPacketSetSize_`, `server/winpcapport.cpp:61`; `server/abstractport.cpp:299-305`).
  - Solo usa `pcap_sendqueue_transmit` si la cola dura 1 s o menos y no hay T-Tag (`server/pcaptxthread.cpp:330`). A 10 paquetes/s, una cola dura 25,5 s y va por `sendQueueTransmit`, que nunca perdió el ritmo.
  - La Signature añade marcas de T-Tag (`server/abstractport.cpp:276`, `:418-422`), así que con ella el stream va también por el camino largo.
- **Stream usado:**
  - Ethernet II, IPv4 y UDP, sin Signature;
  - modo Fixed, 60 000 paquetes a 1000 paquetes/s y Stop al final;
  - en drone queda así: `n = 234, x = 256, y = 96`, colas de 256 paquetes que duran 255 ms y 1 ms de retardo entre colas, con `First Ttag: -1`.
- **Dos intentos anteriores no valen:** los cambios del stream no se aplicaron con Apply, y drone transmitió el stream por defecto. Fueron 10 paquetes a 1 paquete/s y después 10 paquetes a 6 paquetes/s, tres veces, con Signature y por el camino largo: 10 s y 1,67 s cada vez, sin fallos. Esos 40 paquetes salieron por el adaptador de loopback, el único puerto que tenía drone.
- **Resultado:** dos intentos válidos (08:57:57, con "Goto Next", y 09:01:23, con Stop). El loopback rechaza la cola entera (`Solicitud no compatible. (50)`, ERROR_NOT_SUPPORTED), y aun así se respeta la tasa:

  | Intento | Fallos totales | `Tx duration` | Avisos de fallo (cada ~10 000) |
  |---|---|---|---|
  | 08:57:57 | `60000 of 60000 packets could not be sent` | 60,001361 s | 256, 10240, 20224, 30208, 40192 y 50176, separados por 9,8-10,3 s |
  | 09:01:23 | `60000 of 60000 packets could not be sent` | 60,001820 s | los mismos, separados por 9,8-10,3 s |

  Son unos 1000 intentos/s, la tasa configurada.
- **Sin el arreglo** (calculado, no medido): cada cola rechazada esperaría solo el 1 ms de `usecDelay_`, y las 235 colas se intentarían en una fracción de segundo. OST-012 midió esa regresión en vivo: unos 147 000 fallos/s con 1644,7 paquetes/s configurados.
- **No se leyó en la GUI:** Sent Frames. El log de drone da 60 000 de 60 000 paquetes no enviados, y en esta rama `stats_->pkts` solo suma `r.sent.pkts`, que es 0 cuando la cola se rechaza entera.
- **Cierre:** la GUI se cerró desde su ventana (WM_CLOSE) y drone con Ctrl+C; después, nada escucha en el puerto 7878.
- **Veredicto en vivo: PASS** (Review Focus 6).
