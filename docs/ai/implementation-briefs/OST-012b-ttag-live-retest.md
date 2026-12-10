# OST-012b: repetir en vivo la T-Tag y las estadísticas por stream (juntos)

- **Plan:** Plan Maestro, "Cierre de la Fase 1", Tarea 12b. Repite la parte BLOCKED del bloque 3 de OST-012 (punto 6 de su "Veredicto").
- **Riesgo:** crítico según la matriz del Plan §34.7, porque se generan paquetes. Se acota como en OST-012:
  - solo el adaptador de loopback de Npcap, así que los paquetes no salen del equipo;
  - `PortList` de solo loopback;
  - drone escuchando solo en 127.0.0.1;
  - 100 paquetes a 10 paquetes/s.
- **Base:** `9935587` (rama `worktree-next-fase1`), con OST-013 (ritmo de TX) y OST-014 (fallo de la GUI). Es el build instalado en `out/live-test/dist`.
- **Quién hace qué:**
  - El usuario maneja la GUI.
  - Opus arranca y para drone, y lee la tabla de Port Statistics y la de estadísticas por stream con UI Automation, en solo lectura, sin teclas ni clics. También lee los logs y registra los resultados.
- **Aprobación:** el usuario aprueba este guion antes del bloque 1 y vuelve a confirmar justo antes del bloque 2, el único que envía paquetes.
- **No hay scout ni implementer:** es una prueba manual y no cambia código.

## Qué se comprueba
1. Con un stream UDP + Signature en modo Fixed (100 paquetes a 10 paquetes/s), el puerto envía 100 tramas y el stream cuenta 100 en Tx.
2. drone envía con T-Tag sin fallos.
3. Fetch Stream Stats funciona y la GUI no cae. En OST-012 cayó durante Stop o Fetch Stream Stats; la causa se corrigió en OST-014.

El Rx y la latencia por stream se anotan tal como salgan, sin que formen parte del veredicto:
- el adaptador de loopback captura todo el tráfico local por `127.0.0.1`, incluido el RPC entre la GUI y drone;
- Npcap no admite `pcap_setdirection`, así que el puerto no es direccional (OST-012, "Resultados");
- drone corrige el Rx por stream para ese caso (`server/pcapport.cpp:189-195`).

## Qué dice el código que pasará
- **La T-Tag.** Un stream con el protocolo Signature lleva T-Tag (`server/abstractport.cpp:276-277`). drone pone una marca cada `kTtagTimeInterval_` = 5 s de paquetes (`server/abstractport.h:170`, `server/abstractport.cpp:417-421`). Con 100 paquetes a 10 paquetes/s, una marca cada 50 paquetes: en el paquete 0 y en el 50.
- **El camino de envío.** Con una T-Tag en el paquete 0, `firstTtagPkt_ >= 0` y drone no usa `pcap_sendqueue_transmit`, sino el envío paquete a paquete (`server/pcaptxthread.cpp:330`).
  - Cada paquete pasa por `sendTxPacket()`, que escribe la T-Tag y deja el paquete como estaba aunque el envío falle (`server/txpacket.h:46-79`, OST-005).
  - En OST-012, Npcap aceptó este envío en el loopback: ni una línea `send failed`.
- **Las estadísticas por stream** necesitan que el puerto tenga "Estadísticas de Stream" activado. Eso arranca el seguimiento en TX y los dos lectores de T-Tag y de RX (`server/pcapport.cpp:130-138`, `:180-205`).
- **Las MAC.** El protocolo MAC viene por defecto en modo "Resolve" (`common/mac.proto:36, 42`). En OST-012, `build` devolvió entonces `kRpcError` (`Source mac resolve failed ...`), porque en el loopback no hay dispositivos emulados. Aquí las dos MAC van en "Fixed".
- **Los bytes.** Sent Bytes cuenta la trama sin los 4 bytes de FCS: con tramas de 100 bytes, 100 × 96 = 9600 (OST-012: 335 × 96 = 32 160).

## Checklist de seguridad (Plan §34.7)

| Punto | Valor |
|---|---|
| Topología | Solo el adaptador de loopback de Npcap ("Adapter for loopback traffic capture" / `NPF_Loopback`). Ninguna NIC física, Wi-Fi ni VPN. |
| Puertos expuestos | `bin\drone.ini` lleva `[PortList]` / `Include=Adapter for loopback traffic capture`. drone solo expone ese puerto ("Port 0-0", alias `if0`); Opus lo comprueba en el log de drone antes del bloque 1. |
| Control de drone | `bin\drone.ini` lleva `[RpcServer]` / `Address=127.0.0.1`. Opus comprueba con `Get-NetTCPConnection` que escucha solo en `127.0.0.1:7878`. |
| Tramas | Ethernet II / IPv4 / UDP / Payload / Signature, de 100 bytes. El adaptador de loopback espera la cabecera DLT_NULL, no Ethernet (OST-012, bloque 3, punto 5). Con la MAC de destino `00:00:00:00:00:00`, los 4 primeros bytes no forman una familia de direcciones válida, así que no llegan a la pila IP como paquetes válidos. En ningún caso salen del equipo. |
| Tasa máxima | 10 paquetes/s. |
| Cantidad y duración | 100 paquetes, unos 10 s. El stream se para solo ("Fixed", "After this stream" = Stop). |
| Condición de parada | Stop en la GUI. Si no responde, Ctrl+C en la consola de drone. |
| Rollback | Cerrar la GUI y parar drone. La configuración del puerto y el stream solo viven en la memoria de drone, y la GUI no guarda sesión. No se instala nada, no cambia ninguna configuración del sistema y no se toca `out/ostinato-windows` ni el registro: todo va en modo portable. |

## Bloque 0: preparación (Opus, sin tráfico)
1. Comprobar que `out/live-test/dist` es el build de `9935587`: instalado para OST-014, con `cmake --install` terminado con código 0.
2. Reiniciar drone con un log nuevo, para que los contadores empiecen en 0:
   ```powershell
   cmd /c "out\live-test\dist\bin\drone.exe -d 2> out\live-test\drone-ost012b.log"
   ```
3. Comprobar en el log de drone que solo acepta `\Device\NPF_Loopback` y rechaza las demás interfaces. Comprobar con `Get-NetTCPConnection` que solo escucha en `127.0.0.1:7878`.
4. La GUI de la comprobación de OST-014 (`ostinato.exe -c -d`, log `out/live-test/gui-ost014c.log`) se reconecta sola. Opus anota la línea base del log de la GUI y lee por UIA que Sent Frames y Sent Bytes valen 0.

## Bloque 1: puerto y stream (usuario, sin tráfico)
1. En la lista de puertos, botón derecho sobre "Port 0-0" → "Port Configuration ..." → activar "Estadísticas de Stream" → OK.
2. Un stream nuevo en ese puerto:
   - **Protocol Selection:** Mac, Ethernet II, IPv4, UDP, Payload (Pattern) y, en Special, Signature.
   - **Frame Length:** fija, 100 bytes.
   - **Protocol Data → Media Access Protocol:** Destination y Source en "Fixed", con `00:00:00:00:00:00`.
   - **Stream Control:** enviar paquetes, modo "Fixed", "Number of Packets" = 100, "Packets/Sec" = 10, "After this stream" = Stop.
   - **OK.**
     - Si sale el aviso solo por las IP `0.0.0.0`, aceptar.
     - Si dice que las estadísticas por stream no están activadas en el puerto, cancelar y repetir el paso 1.
3. Apply. Comprobar que el puerto es "Port 0-0" (`if0`), el único.
4. Opus comprueba en el log de drone `modifyPort`, `addStream`, `modifyStream` y `build` sin `kRpcError`, y en el `build` la secuencia de 100 paquetes con `FirstTtagPkt: 0`.

## Bloque 2: TX en el loopback (paquetes locales; el usuario confirma antes)
1. Opus anota la línea base del log de drone.
2. El usuario selecciona la columna "Port 0-0" en Port Statistics y pulsa Start Transmit en esa barra. Así también pasa por el camino que corrigió OST-014, con una selección válida.
3. Esperar unos 15 s. El stream acaba solo a los 10 s.
4. Opus lee por UIA Port Statistics: Sent Frames, Sent Bytes y Send Frame Rate, que debe volver a 0.
5. Con la columna aún seleccionada, el usuario pulsa Fetch Stream Stats. Se abre la pestaña de estadísticas por stream, y Opus la lee por UIA: Tx, Rx y latencia del stream.
6. Opus lee el log de drone desde la línea base:
   - `startTransmit`;
   - las líneas `send failed`, `send queue partly sent` o `could not be sent`, si las hay;
   - el resumen de TX;
   - los `txTtagStatsPoller` / `rxStatsPoller` de `updateStreamStats` (`server/pcapport.cpp:159-162`).

## Bloque 3: cierre
1. El usuario cierra la GUI desde su ventana.
2. Opus para drone con Ctrl+C y comprueba que no queda ningún `ostinato.exe` ni `drone.exe`.

## Criterios de aceptación
- [x] Port Statistics: Sent Frames sube de 0 a 100 y Sent Bytes de 0 a 9600.
- [x] Estadísticas por stream: el Tx del stream es 100.
- [x] El log de drone no tiene ninguna línea `send failed`, `send queue partly sent` ni `could not be sent` en el bloque 2, y el `build` muestra `FirstTtagPkt: 0`.
- [x] La GUI no cae en ningún paso: Start Transmit, fin del stream, Fetch Stream Stats y cierre.
- [x] El Rx y la latencia por stream se anotan tal como salgan, sin que cuenten para el veredicto.

## Registro
Opus añade aquí los resultados reales (contadores, líneas de log, lecturas de UIA) y una fila en `.claude/orchestrator-log.md`. Un bloque que no se ejecutó no cuenta como pasado.

## Resultados
Ejecutado el 2026-12-05 con el build de `9935587` instalado en `out/live-test/dist`, en modo portable. Los logs no están en git:
- `out/live-test/drone-ost012b.log` (1380 líneas);
- `out/live-test/gui-ost012b.log` (1006 líneas).

Los números de línea de abajo son de esos logs. Los GUID de dispositivo van tapados como `NPF_{GUID}`.

### Desviaciones del guion
- **Quién manejó la GUI.** El usuario siguió la prueba por Remote Control, sin acceso al equipo ("Hazlo tu no tengo acceso al pc"). Así que Opus hizo también sus pasos:
  - con patrones de UI Automation (Invoke, Select, Expand), sin teclas;
  - con un único clic sintético en la ventana de Ostinato, con permiso expreso del usuario ("Haz tú el clic"), para fijar el puerto actual. `SelectionItem.Select` selecciona la fila de la lista de puertos, pero no cambia el índice actual del `QTreeView`.

  El usuario aprobó cada bloque y confirmó el bloque 2 ("Continua") antes de que saliera ningún paquete.
- **Bloque 1, con un archivo de sesión en lugar de los diálogos.** El diálogo modal Port Configuration, abierto con un Invoke de menú, bloqueaba todas las llamadas UIA siguientes: Qt ejecuta la acción dentro de la propia llamada, y el diálogo aparece como una ventana Win32 sin hijos. Por eso:
  1. Se cerró la GUI de OST-014 con `Stop-Process`, con ese diálogo abierto y sin cambios enviados a drone.
  2. Se generó `out/live-test/ost012b.ossn` a partir de un texto protobuf (`OstProto.File` de `common/fileformat.proto`), con `protoc --encode` y el CRC32C de `NativeFileFormat`. Contiene:
     - el puerto 0 de `127.0.0.1:7878` (`\Device\NPF_Loopback`), con estadísticas por stream;
     - el stream del bloque 1: Mac (las dos MAC Fixed `00:00:00:00:00:00`), Ethernet II, IPv4, UDP, Payload (palabra fija 0) y Signature; 100 bytes fijos; 100 paquetes a 10 paquetes/s en modo Fixed; después, Stop.
  3. Se arrancó una GUI nueva con `ostinato.exe -c -d out\live-test\ost012b.ossn`. La GUI abrió la sesión (`Open Session Action`, línea 23 de su log) y, al conectar, la aplicó a drone.

  En drone el resultado es el mismo que con los diálogos: `modifyPort`, `addStream`, `modifyStream`, `resolveDeviceNeighbors` y `build`. Lo que no se probó son los diálogos Port Configuration y Stream.
- **Bloque 2.** Start Transmit y Fetch Stream Stats se pulsaron por UIA en la barra de Port Statistics, con la columna "Port 0-0" seleccionada.
- **Bloque 3.** La GUI se cerró con File → Exit por UIA, y drone con Ctrl+C en su pestaña.

### Bloque 0
- drone solo aceptó `\Device\NPF_Loopback` ("Adapter for loopback traffic capture", líneas 53-54). Rechazó las otras 9 interfaces ("rejected by filter. Skipping!", líneas 16-73).
- drone escuchaba solo en `127.0.0.1:7878`.
- En Port Statistics, Sent Frames y Sent Bytes valían 0.

### Bloque 1 (log de drone)
- `modifyPort` con `is_tracking_stream_stats: true` (líneas 286-303), que arrancó los dos lectores:
  - el de T-Tag compiló su filtro: `(ether[len - 4:4] == 0x1d10c0da) and (ether[len - 5:1] == 0x23)` (línea 297);
  - el de RX no: `\Device\NPF_Loopback: error compiling filter: no VLAN support for BSD loopback` (línea 300). Ver "Hallazgo menor".
- `addStream` (líneas 331-349), `modifyStream` (354-430), `resolveDeviceNeighbors` (435-717) y `build` (722-1134), con `FirstTtagPkt: 0` (línea 1129).
- No hay ningún `kRpcError` en todo el log.

### Bloque 2
Start a las 18:33:32 y Fetch Stream Stats a las 18:34:09.

Port Statistics, leído por UIA:

| Campo | Antes | Después |
|---|---|---|
| Sent Frames | 0 | 100 |
| Sent Bytes | 0 | 9,600 |
| Send Frame Rate | 0 | 0 (vuelve a 0 al acabar el stream) |

Estadísticas por stream (`streamStats`, GUID 0), leídas por UIA:

| Tx | Rx | Pkt Loss | Duration | Tx PktRate | Tx BitRate | Latency | Jitter |
|---|---|---|---|---|---|---|---|
| 100 | 0 | 100 | 10.0001 s | 10.000 | 9.600 Kbps | - | - |

Log de drone desde la línea base (línea 1306):
- `method = 8:startTransmit` (línea 1308).
- `sendQ[0]: pkts = 100, usecDuration = 9900000, ttagL4CksumOfs = 0`.
- `First Ttag:  0 Ttag Markers: QList(50, 50)`: una T-Tag en el paquete 0 y otra a los 50, como se esperaba.
- `Tx duration = 10.000119s` (línea 1326) y `txPkts = 100` (línea 1328).
- Ninguna línea `send failed`, `send queue partly sent` ni `could not be sent`.
- En `getStreamStats` (líneas 1333-1361):
  - `txTtagStatsPoller: recv: 2 drop: 0 ifdrop: 0 capt: 2`;
  - `rxStatsPoller: recv: 6930 drop: 0 ifdrop: 0 capt: 6930`;
  - respuesta: `tx_duration: 10.000119`, `tx_pkts: 100`, `tx_bytes: 9600`, `rx_pkts: 0`.
- `Latency garbage collected 2 stale tx timing records` (línea 1364).

La GUI no cayó ni al arrancar, ni al acabar el stream, ni con Fetch Stream Stats. Su log muestra `PortGroup::startTx` → `processStartTxAck` y `PortGroup::getStreamStats` → `processStreamStatsList` (líneas 931-986).

### Bloque 3
- **La GUI se cerró sin fallo** a las 18:36:37. Su log acaba con `disconnected 127.0.0.1:7878` y `Port::~Port`. El registro Application no tiene ningún evento de Application Error ni de Windows Error Reporting de ostinato o drone desde las 18:00.
- **drone paró con Ctrl+C.** Su log acaba con `txStats: collection end` y `done.`.
- **No quedó ningún proceso:** ni `ostinato.exe` ni `drone.exe`. El puerto 7878 solo aparece en `TIME_WAIT`, de la conexión de la GUI.

### Rx y latencia por stream (informativo)
- **Rx 0 y Pkt Loss 100.** En un puerto no direccional, drone resta del Rx de cada stream lo que el mismo puerto envió (`server/pcapport.cpp:195`, `server/pcaptransmitter.cpp:71-77`). Un solo puerto que recibe de vuelta lo que envía da Rx = recibidos − enviados = 0, y la GUI calcula Pkt Loss = Tx − Rx.
  - Como `rx_pkts` es `quint64`, si el lector hubiera recibido de vuelta menos de 100, la resta habría dado un número enorme.
  - Se deduce que recibió los 100. Es una deducción del código; no se midió aparte.
- **Latencia y jitter "-".** En Windows, el lector de RX no registra el tiempo de recepción de un paquete con T-Tag cuyo puerto de envío es él mismo (`server/pcaprxstats.cpp:147-158`). Por eso:
  - los 2 tiempos de TX de las T-Tag (`capt: 2`) se quedaron sin pareja;
  - drone los descartó (línea 1364).
- **Para medir Rx y latencia por stream hacen falta dos puertos.** El loopback de Npcap es uno solo.

### Hallazgo menor
- El filtro BPF de RxStats usa `vlan`, que libpcap no admite en el loopback de Npcap (DLT_NULL).
- drone sigue sin filtro (`server/pcaprxstats.cpp:121-126`, `goto _skip_filter`). Así, el lector de RX recibe todo el tráfico del loopback, RPC incluido: 6930 paquetes en esta prueba (línea 1343).
- Funciona, pero gasta CPU en cada paquete local. No cambia ningún contador, porque solo se cuentan los paquetes con firma.
- Se corregiría construyendo el filtro sin `vlan` cuando el linktype no es Ethernet. Ninguna tarea del plan lo cubre; queda anotado.

## Veredicto
**PASS.** Se cumplen los cuatro criterios que cuentan, con evidencia de esta ejecución; el Rx y la latencia quedan anotados.

Con esto se cierra lo que OST-012 dejó BLOCKED (punto 6 de su "Veredicto"): drone envía con T-Tag sin fallos en el loopback, y Fetch Stream Stats ya no hace caer la GUI.

Límites:
- La configuración llegó por un archivo de sesión, sin pasar por los diálogos Port Configuration y Stream.
- La GUI la manejó Opus por UIA, con un clic sintético autorizado, no el usuario.
- El Rx y la latencia por stream necesitan dos puertos: quedan para las pruebas con hardware (laboratorio, OST-709).
