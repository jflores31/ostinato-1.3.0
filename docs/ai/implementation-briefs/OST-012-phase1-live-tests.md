# OST-012: pruebas en vivo de la Fase 1 (juntos)

- **Riesgo:** crítico según la matriz del Plan §34.7, porque se generan paquetes. Se acota así: solo el adaptador de loopback de Npcap (los paquetes no salen del equipo), drone escuchando solo en 127.0.0.1, 100 paquetes a 10 paquetes/s.
- **Base:** `1fb3182` (rama `worktree-next-fase1`).
- **Quién hace qué:** el usuario maneja la GUI. Opus solo la maneja con UIA si el usuario lo autoriza en ese momento (el foco puede saltar a AnyDesk). Opus prepara la copia de prueba, lee los logs y los contadores y registra los resultados.
- **Aprobación:** el bloque 0 es preparación local (no arranca drone ni envía nada) y lo hace Opus. El usuario aprueba el guion antes del bloque 1 y vuelve a confirmar antes del bloque 3, el único que envía paquetes.
- **Estado:** cerrada el 2026-12-05, con la parte de la T-Tag y las estadísticas por stream en BLOCKED (ver "Veredicto"). El usuario aprobó cerrarla así: "Sí, ciérralo".

## Qué queda pendiente y lo cubre esta prueba

| Pendiente | Origen | Bloque |
|---|---|---|
| La GUI conectada a drone en local: streams y estadísticas | OST-005b (log) | 1 y 3 |
| Importar en la app real un PCAP válido y uno truncado (mensaje claro, sin cuelgue) | Plan, verificación end-to-end, punto 4 | 2 |
| TX en el loopback de Npcap: contadores con 100 paquetes, T-Tag y estadísticas por stream | OST-005 (log) | 3 |
| El aviso de seguridad del README: `Address=127.0.0.1` en `bin\drone.ini` | OST-010 | 1 |

Fuera de esta prueba:
- **ARP y ping de la emulación (OST-005b):** el adaptador de loopback no lleva tramas Ethernet del sistema. Necesita dos puertos Ethernet en una red aislada, así que pasa al laboratorio.
- **Una dirección no válida en `drone.ini`:** drone escucharía en todas las interfaces y Windows pediría permiso de firewall. Queda documentado desde el código (`server/drone.cpp:69-73`).
- **drone en Linux.**

## Checklist de seguridad (Plan §34.7)

| Punto | Valor |
|---|---|
| Topología | Solo el adaptador de loopback de Npcap ("Adapter for loopback traffic capture" / `NPF_Loopback`). Ninguna NIC física, Wi-Fi ni VPN. |
| Interfaz de origen y de destino | El mismo puerto de loopback. Antes de Apply se confirma en la GUI que el puerto seleccionado es ese. Desde la incidencia del bloque 2, `bin\drone.ini` lleva además `[PortList]` / `Include=Adapter for loopback traffic capture`, así que drone no expone ninguna otra interfaz. |
| Control de drone | `Address=127.0.0.1` en `[RpcServer]` del `bin\drone.ini` de la copia de prueba. Se comprueba que no escucha en `0.0.0.0`. |
| Tasa máxima | 10 paquetes/s. |
| Cantidad y duración | 100 paquetes por stream, unos 10 s. |
| Condición de parada | Stop en la GUI. Si no responde, Ctrl+C en la consola de drone. |
| Rollback | Cerrar la GUI y drone, y borrar `out/live-test/`. No se instala nada, no cambia ninguna configuración del sistema, no se toca `out/ostinato-windows` ni el registro (todo en modo portable). |

## Bloque 0: preparación (Opus, sin tráfico)

1. Desde la developer shell: `cmake --build --preset msvc-release` (sin trabajo pendiente) y `ctest --preset msvc-release --timeout 60` (18/18).
2. Instalar la copia: `cmake --install out/build/msvc-release --prefix out/live-test/dist`.
3. Modo portable: `out/live-test/dist/bin/ostinato.ini` vacío y `out/live-test/dist/bin/drone.ini` con:
   ```
   [RpcServer]
   Address=127.0.0.1
   ```
4. PCAP de prueba en `out/live-test/pcap/`, generados con un script del scratchpad:
   - `valid.pcap`: classic v2.4, µs, little endian, Ethernet, 2 paquetes de 64 bytes;
   - `truncated.pcap`: igual, pero el segundo paquete declara 64 bytes y el archivo acaba a los 20.

## Bloque 1: conexión local (sin tráfico)

1. En una consola, arrancar drone con logs:
   ```powershell
   $env:QT_FORCE_STDERR_LOGGING = '1'; & out\live-test\dist\bin\drone.exe -d 2> out\live-test\drone.log
   ```
2. **Opus comprueba:**
   - `drone.log` dice `Settings: .../bin/drone.ini`;
   - `Get-NetTCPConnection -LocalPort 7878 -State Listen` da `LocalAddress` `127.0.0.1`, no `0.0.0.0`.
3. **Usuario:** arrancar la GUI sin drone local, `out\live-test\dist\bin\ostinato.exe -c`; después File → New Port Group, `127.0.0.1`, puerto `7878`.
   - **Esperado:** el grupo se conecta y lista los puertos, entre ellos el de loopback.

## Bloque 2: importar PCAP (sin tráfico)

1. Seleccionar el puerto de loopback. En la lista de streams, menú contextual → Open Streams ..., tipo PCAP, `valid.pcap`. En las opciones de importación, desmarcar "Intelligent Import (via PDML)": viene activado por defecto (`common/pcapfileformat.cpp:79`) y tshark no está instalado en este equipo. Si se deja marcado, sale `Unable to start tshark. Check path in preferences.` (`:276`). Así se prueba el importador propio, el camino `_non_pdml` (`:486-541`).
   - **Esperado:** 2 streams HexDump, con longitud de trama 68 (64 + 4 de FCS), 1 paquete cada uno y 10 paquetes/s, porque los timestamps se separan 0,1 s.
2. Lo mismo con `truncated.pcap`.
   - **Esperado:** un mensaje de error que dice que el archivo está truncado o corrupto, sin cuelgue ni streams a medias.
3. Borrar los streams importados. No se hace Apply.

## Bloque 3: TX en el loopback (paquetes locales; el usuario confirma antes)

1. Configuración del puerto de loopback → "Estadísticas de Stream" activado.
2. Un stream nuevo:
   - protocolos Ethernet II, IPv4, UDP y Signature;
   - modo "Fixed", no "Continuous": el stream de la incidencia era continuo y solo paraba con Stop;
   - "Number of Packets" = 100 y "Packets/Sec" = 10;
   - después, "After this stream" = Stop.
3. Apply. Comprobar otra vez que el puerto es el de loopback. Start Tx y esperar 15 s; Stop si hace falta.
4. **Se anotan:**
   - de la tabla de estadísticas del puerto: Tx Frames y Rx Frames;
   - con Fetch Stream Stats: Tx, Rx y la latencia media del stream;
   - las líneas de `drone.log` con `send failed`, `send queue partly sent` o `could not be sent`.
5. **Interpretación** (las dos son válidas y se registran):
   - **Npcap acepta las tramas.** Tx Frames = 100, sin líneas de fallo. Rx y la latencia dependen de si el loopback devuelve las tramas inyectadas.
   - **Npcap rechaza las tramas.** El loopback espera una cabecera DLT_NULL y no Ethernet. Entonces Tx Frames < 100 y `drone.log` trae los avisos de fallo. Es justo lo que corrige F-07: un envío fallido no se cuenta como enviado.
6. Cerrar la GUI y Ctrl+C en drone. La salida de drone debe ser limpia.

## Registro

Opus añade los resultados reales (contadores, líneas de log, capturas si las hay) en "Resultados" de este brief y una fila en `.claude/orchestrator-log.md`. Un bloque que no se ejecutó no cuenta como pasado.

## Resultados

**Bloque 0 (2026-12-04, Opus): hecho.**
- `cmake --build --preset msvc-release`: sin trabajo pendiente. `ctest --preset msvc-release --timeout 60`: 18/18.
- `cmake --install out/build/msvc-release --prefix out/live-test/dist`: 48 archivos.
- `out/live-test/dist/bin/ostinato.ini` vacío y `out/live-test/dist/bin/drone.ini` con `[RpcServer]` / `Address=127.0.0.1`.
- `out/live-test/pcap/valid.pcap` (184 bytes) y `out/live-test/pcap/truncated.pcap` (140 bytes), generados con un script del scratchpad. Las tramas son sintéticas: Ethernet II / IPv4 192.0.2.1 → 192.0.2.2 / UDP. El segundo paquete de `truncated.pcap` declara 64 bytes y trae 20, así que el mensaje esperado es `truncated.pcap: packet 2: Truncated packet data (20 of 64 bytes)` (`common/pcapfileformat.cpp:575-576`, `:678-679`).

**Bloque 1 (2026-12-05), parte de drone (Opus, con la aprobación del usuario): hecho.**
- Antes de arrancar: el puerto 7878 estaba libre y no había ningún drone en marcha.
- drone arrancado en una pestaña de la terminal con `cmd /c "out\live-test\dist\bin\drone.exe -d 2> out\live-test\drone.log"` y `QT_FORCE_STDERR_LOGGING=1`. Se usa `cmd /c` para que el log quede como texto plano, sin los ErrorRecord de PowerShell 5.1.
- `drone.log`:
  - `Settings: .../out/live-test/dist/bin/drone.ini`;
  - Npcap 1.88;
  - 6 puertos, con el 4 = `\Device\NPF_Loopback` ("Adapter for loopback traffic capture");
  - `The server is running on 127.0.0.1: 7878` y `Ready to send traffic! Listening on 127.0.0.1:7878 ...`.
- `Get-NetTCPConnection -LocalPort 7878 -State Listen`: `LocalAddress 127.0.0.1`, del proceso `out\live-test\dist\bin\drone.exe`. No escucha en `0.0.0.0`, y Windows no pidió permiso de firewall.
- Observaciones:
  - **`Error setting direction(0|1) ...` en los 6 puertos.** Npcap rechaza `pcap_setdirection` y deja el mensaje vacío. drone pone entonces `isDirectional_ = false` (`server/pcapport.cpp:308-312`): Tx Frames solo cuenta lo que envía Ostinato y Rx Frames incluye lo que transmiten otros. La propia GUI lo indica en las notas del puerto (`server/pcapport.cpp:115-119`). Ya pasaba en upstream; se tiene en cuenta al leer los contadores del bloque 3.
  - **Hallazgo no previsto en el guion: drone consulta actualizaciones por HTTP en claro en cada arranque.** Hace una sola petición `GET http://update.ostinato.org/update/pad.xml`, sin opción para desactivarla (`server/drone.cpp:36-49`, `common/updater.cpp:53`).
    - Envía el User-Agent `Mozilla/5.0 (Windows 11 Version 24H2) Drone/1.3.0 (Qt/6.12.1)`, es decir, la versión del sistema, de Ostinato y de Qt.
    - La respuesta XML no tiene límite de tamaño y llega sin TLS (`common/updater.cpp:71-93`).
    - En esta prueba respondió `latest version = 2.1.0` y drone mostró el aviso de versión nueva (`server/drone.cpp:92-96`).
    - No es tráfico generado por la prueba ni pasa por los puertos de Npcap, pero sí sale del equipo. No está en `docs/next/SECURITY_MODEL.md`.
    - La GUI no hace esta consulta: sus slots `onNewVersion`/`onLatestVersion` (`client/mainwindow.cpp:517`, `:546`) no tienen ningún `Updater` conectado.
    - Pendiente: decidir la corrección en una tarea propia y documentarla en el modelo de seguridad.

**Bloque 1 (2026-12-05), parte de la GUI: hecho.**
- La GUI se abrió con `out\live-test\dist\bin\ostinato.exe -c` y no arrancó ningún drone local. El usuario añadió el grupo de puertos `127.0.0.1:7878` y confirmó que conecta y lista los puertos.
- `Get-NetTCPConnection`: una sola conexión `Established` de `127.0.0.1:65178` (ostinato.exe) a `127.0.0.1:7878` (drone.exe).
- `drone.log`:
  - una sola conexión aceptada;
  - `checkVersion` (cliente 1.3.0, drone 1.3.0) → `kCompatible`;
  - `getPortIdList` y `getPortConfig` con los 6 puertos, `\Device\NPF_Loopback` entre ellos;
  - para cada puerto, `getDeviceGroupIdList`, `getStreamIdList`, `getDeviceList` y `getDeviceNeighbors`;
  - ningún error ni aviso, aparte de los `Error setting direction` del arranque.
- **Bloque 1: PASS.** Esto cubre lo que quedaba de OST-005b: la GUI conectada a drone en local, puertos y RPC. Los streams y las estadísticas se ven en los bloques 2 y 3.

**Bloque 2 (2026-12-05): el usuario lo da por hecho "Como se esperaba".**
- La importación ocurre en la GUI y no llama a drone hasta el Apply, así que Opus no pudo observar los streams ni el texto del error. La evidencia es la confirmación del usuario.
- Lo que sí se comprobó:
  - la GUI y drone siguen respondiendo (`Responding: True`);
  - `drone.log` no tiene ningún `addStream`/`modifyStream` en el puerto 4 (loopback), lo que cuadra con importar y borrar sin Apply.
- **Veredicto: PASS según el usuario, no observado por Opus.**

**Incidencia fuera del guion (2026-12-05, hacia las 07:39, hora local), vista en `drone.log` al revisar el bloque 2.**
- Desde la GUI se configuró en el **puerto 3 (`Ethernet`, NIC física Realtek, enlace activo a 1 Gbps)**, no en el loopback, un stream llamado "prueba":
  - Ethernet II / IPv4 / ICMP echo request (tipo 8);
  - destino IP `1.1.1.1` a través de la MAC del siguiente salto;
  - tramas de 1500 bytes, modo continuo.
- Hubo tres `startTransmit` en el puerto 3, cada uno seguido de un `stopTransmit`. El primero a 1 paquete/s; después, el stream se modificó a 1644,7 paquetes/s (unos 20 Mbit/s).
- Los tres `error -2 in sendQueueTransmit()` son el código de parada por el usuario (`server/pcaptxthread.cpp:390-391`, `:614-616`), no fallos de envío. No hay líneas `send failed`. Es decir, esos paquetes salieron por la red física hacia `1.1.1.1`.
- El log no tiene marcas de tiempo, así que no se puede saber cuántos paquetes fueron.
- Esto queda fuera de la checklist de seguridad de este guion: solo loopback, 10 paquetes/s, confirmación antes del bloque 3.
- Después:
  - la transmisión está parada (la última llamada es `stopTransmit`);
  - en 5 s, el adaptador `Ethernet` envió 279 paquetes de unos 93 bytes de media, tráfico normal del equipo.
- **Medida propuesta antes del bloque 3:** reiniciar drone con `[PortList]` / `Include=*NPF_Loopback` en el `drone.ini` de prueba (`server/portmanager.cpp:247-274`). Así drone solo expone el puerto de loopback y la GUI no puede transmitir por una NIC física.

**Medida aplicada (2026-12-05, con la aprobación del usuario: "Sí, solo loopback").**
- drone se paró con Ctrl+C y salió limpio (`Cleaning up ... done.`). Su log quedó en `out/live-test/drone-run1.log`, que es la evidencia de la incidencia.
- **Primer intento: `Include=*NPF_Loopback`.** drone rechazó los 9 dispositivos y se quedó sin puertos (`out/live-test/drone-run2.log`).
  - Motivo: en Windows el filtro compara con la **descripción** del adaptador, no con el nombre `\Device\NPF_...` (`server/portmanager.cpp:83-87`).
  - Hay que tenerlo en cuenta en `docs/next/SECURITY_MODEL.md`, donde la allowlist de interfaces figura como parcial.
- **Segundo intento: `[PortList]` / `Include=Adapter for loopback traffic capture`.**
  - drone acepta solo `\Device\NPF_Loopback` y rechaza las 8 interfaces restantes (`rejected by filter. Skipping!`).
  - Escucha solo en `127.0.0.1:7878`.
  - La GUI se reconectó sola (una conexión `Established`): `checkVersion` dio `kCompatible` y `getPortConfig` devolvió un único puerto, el loopback. No hay streams.

**Bloque 3, primer intento (2026-12-05, el usuario lo confirmó: "Confirmo el bloque 3").**
- **Primer aviso de "terminado":** a las 07:48 el usuario dijo que había terminado, pero `drone.log` no había recibido ninguna orden nueva desde las 07:46:47. No se había hecho nada; el usuario lo repitió ("Lo hago ahora").
- **Qué ejecutó drone (líneas 197-2167 de `drone.log`):** `modifyPort`, `build`, `addStream`, `modifyStream`, `build`, dos `startTransmit` y dos parejas de `stopTransmit`, todo en el puerto 0, el único que expone drone (`\Device\NPF_Loopback`).
- **El stream no es el del guion:** es otra vez "prueba" (Ethernet II / IPv4 / ICMP echo a `1.1.1.1`, 1500 bytes, modo **continuo**, 1644,7 paquetes/s), no UDP + Signature en modo Fixed, 100 paquetes a 10 paquetes/s. Así que la parte de T-Tag y estadísticas por stream no se probó.
- **Resultado de Npcap:** rechazó todos los envíos.
  - Cada intento escribe `PcapTxThread::run: send queue partly sent (0 of 149688 bytes), N failure(s) so far: Error queueing packets: Solicitud no compatible. (50)`, que es `ERROR_NOT_SUPPORTED`.
  - Cada cola lleva 99 paquetes: 99 × (1496 + 16 de cabecera pcap) = 149688.
  - **No salió ningún byte**, y por el filtro de puertos no podía salir por ninguna NIC física.
- **Lo que confirma de F-07:** los fallos se detectan y se registran con el mensaje y el límite de avisos de OST-005: 1284 líneas para 12 830 004 fallos (`server/pcaptxthread.cpp:356-363`). Por el código, `stats_->pkts` solo suma los paquetes enviados enteros, cero aquí (`:351-354`). **Falta ver Tx Frames en la GUI** para confirmarlo desde fuera.
- **Hallazgo nuevo: regresión de OST-005 (`7ffd90f`) en el ritmo de reintentos cuando la cola falla.**
  - Medido con `out/live-test/drone-block3-timed.log`: entre 07:52:32.834 (7 950 096 fallos) y 07:53:05.961 (12 830 004) hubo 4 879 908 fallos en 33,1 s. Son unos **147 000 paquetes fallidos por segundo**, unas 1490 colas por segundo, frente a los 1644,7 paquetes/s configurados: **unas 90 veces la tasa**. Las horas son las de lectura del log, con una resolución de unos 0,6 s.
  - Causa: si la cola se envía entera, el bucle descuenta la duración prevista de la cola en `overHead` (`server/pcaptxthread.cpp:339-346`). En la rama de envío parcial o fallido (`:347-389`) no lo hace, así que el siguiente intento solo espera `usecDelay_` (`:401-407`).
  - Antes de OST-005 (`474157d`), un fallo instantáneo sumaba `usecDuration_` a `overHead`. Contaba mal (F-07), pero mantenía la tasa.
  - Riesgo: con fallos parciales en una NIC real, los paquetes que sí salen podrían ir por encima de la tasa configurada (SEC-001), y el contador de intentos (`txPktsAttempted_`) se infla.
  - Necesita su propia tarea con un test. `tst_txpacket` solo cubre el recuento.
  - El aviso se limita por número de fallos y no por tiempo: con 147 000 fallos/s salen unas 15 líneas/s.
- **Parada:** el último fallo y el primer `stopTransmit` son de las 07:53:05.961. Desde entonces el log no crece, y drone sigue respondiendo.

**Bloque 3, segundo intento (2026-12-05, "Sí, repetimos").** Línea base: línea 2167 de `drone.log`, 07:56:59. Horas en `out/live-test/drone-block3b-timed.log`.
- **Qué ejecutó drone:** `stopTransmit` → `deleteStream` (el stream "prueba") → `addStream` → `modifyStream` → `build` → `modifyStream` → `build` → `startTransmit` a las 08:01:38.620, en el puerto 0 (loopback).
- **Stream:**
  - protocolos: MAC (modo resolve) / Ethernet II / IPv4 / UDP / Payload / **Signature**;
  - 100 bytes, modo **continuo**, 1 paquete/s.
  - Los protocolos son los del guion; el control no: no es Fixed, 100 paquetes a 10 paquetes/s.
- **Build:**
  - drone construyó una secuencia de 100 paquetes con `usecDuration = 99000000`, `FirstTtagPkt: 0` y marcadores de T-Tag cada 5 paquetes, es decir, cada `kTtagTimeInterval_` de 5 s a 1 paquete/s;
  - `build` devolvió `kRpcError` con la nota `Port 0: Source mac resolve failed for one or more streams - Device matching stream's source IP not found`: las MAC están en modo resolve y en el loopback no hay ningún equipo emulado.
- **Envío:**
  - con la T-Tag, drone envía paquete a paquete (`server/pcaptxthread.cpp:330`), y **Npcap acepta ese envío en el loopback**: ni una línea `send failed` en todo el intento;
  - el envío por cola (`pcap_sendqueue_transmit`) era el que fallaba con `ERROR_NOT_SUPPORTED` en el primer intento;
  - drone gastó 5,00 s de CPU en 5 s, la espera activa de la precisión "High".
- **Fallo de la GUI: `ostinato.exe` se cerró a las 08:04:14.** Fue al pulsar el usuario Stop o leer las cifras; no está confirmado con qué acción.
  - Registro de eventos (Application, Id 1000/1001 APPCRASH): excepción `0xc0000005` (violación de acceso), en `ostinato.exe` y desplazamiento `0x45126`.
  - Es el mismo binario que `out/build/msvc-release/ostinato.exe` (mismo SHA-256). No hay PDB de la compilación Release, ni `cdb`, y Windows no archivó el volcado (solo `Report.wer`). Queda sin diagnosticar.
  - drone registró `The remote host closed the connection` y **siguió transmitiendo sin cliente**: no le llegó ningún `stopTransmit`. Al cerrarse la conexión, `RpcConnection::on_clientSock_disconnected()` solo destruye la conexión y no para ningún puerto (`rpc/rpcconn.cpp:244-252`). Es relevante para SEC-006 (watchdog).
  - La GUI se volvió a abrir a las 08:06:34 para leer los contadores y parar.

- **Parada y contadores.**
  - La GUI reabierta se conectó a las 08:07:03 (`127.0.0.1:56059`), envió `stopTransmit` a las 08:07:12.390 y después reenvió el mismo stream sin cambios (`modifyStream` + `build` a las 08:07:16).
  - drone pasó a 0,00 s de CPU en 3 s y la GUI no volvió a caer.
  - Opus leyó la tabla `tvPortStats` del puerto 0 con UI Automation, solo lectura, sin clics ni teclas: Status `Link Up`, **Sent Frames 335**, **Sent Bytes 32 160**, Received Frames 9008, Received Bytes 768 248, Receive Drops 0, Receive Errors 0.
- **Lectura de los contadores.**
  - Es el mismo proceso drone desde las 07:46:47 y no hay ningún `clearStats` en su log, así que Sent Frames acumula los dos intentos.
  - El segundo intento duró 333,77 s (08:01:38.620 → 08:07:12.390) a 1 paquete/s, unos 334-335 paquetes. 335 × 96 bytes (100 menos 4 de FCS) = 32 160 bytes: el recuento es exacto.
  - **Los 12 830 004 paquetes fallidos del primer intento no se contaron como enviados.** Si se hubieran contado, Sent Frames pasaría de 12,8 millones. Esto confirma en vivo F-07 en el envío por cola (`server/pcaptxthread.cpp:347-357`).
  - Received Frames no sirve aquí: el adaptador de loopback captura todo el tráfico local por `127.0.0.1`, incluido el RPC entre la GUI y drone (8 tramas/s con el envío ya parado), y drone no puede separar la dirección (`isDirectional_ = false`).
- **No se obtuvo:** las estadísticas por stream (Rx y latencia con T-Tag). La ventana de Fetch Stream Stats no existe en la GUI reabierta y el usuario no pasó cifras. Tampoco se probó un fallo en el envío paquete a paquete, porque en el loopback no falla.

## Veredicto

| Bloque | Veredicto | Evidencia |
|---|---|---|
| 0, preparación | PASS | ctest 18/18, instalación, INI, PCAP |
| 1, conexión local | PASS | escucha solo en `127.0.0.1:7878`; una conexión GUI ↔ drone, `kCompatible`, puertos y RPC sin errores |
| 2, importar PCAP | PASS, según el usuario | confirmación del usuario; ningún stream llegó a drone sin Apply |
| 3, TX en el loopback: contadores y F-07 | PASS | 335 enviados = duración × tasa; 12,8 millones de fallos no contados |
| 3, T-Tag y estadísticas por stream | BLOCKED | no se llegó a leer; la GUI cayó a las 08:04:14 |

Hallazgos que esta prueba deja abiertos, cada uno para su propia tarea:
1. **Regresión de OST-005 (`7ffd90f`), prioridad alta.** Cuando la cola falla, el bucle no espera la duración de la cola y reintenta a unas 90 veces la tasa configurada (`server/pcaptxthread.cpp:347-389`, `:401-407`). Con fallos parciales en una NIC real podría superar la tasa (SEC-001). Necesita un test.
2. **Fallo de la GUI:** `0xc0000005` en `ostinato.exe+0x45126`, durante Stop o Fetch Stream Stats con un stream continuo con Signature. Para diagnosticarlo hace falta una compilación con PDB y reproducirlo.
3. **drone consulta actualizaciones por HTTP en claro en cada arranque,** enviando la versión del sistema, sin opción para desactivarlo y con una respuesta sin límite de tamaño (`server/drone.cpp:36-49`, `common/updater.cpp:53-93`). Hay que decidir si pasa a opcional o a HTTPS, y documentarlo en `docs/next/SECURITY_MODEL.md`.
4. **drone sigue transmitiendo cuando se cierra el cliente** (`rpc/rpcconn.cpp:244-252`). Va a SEC-006 (watchdog) en `docs/next/SECURITY_MODEL.md`.
5. **En Windows, `PortList/Include` y `Exclude` se comparan con la descripción del adaptador, no con `\Device\NPF_...`** (`server/portmanager.cpp:83-87`). Hay que documentarlo junto a la allowlist de interfaces.
6. **La parte BLOCKED del bloque 3 se repite después de corregir el punto 2,** con el stream exacto del guion (Fixed, 100 paquetes a 10 paquetes/s).

Todo esto lo produjo el uso real de la GUI, fuera del guion en parte: un stream ICMP a `1.1.1.1` primero en la NIC física y luego en el loopback, y streams en modo continuo. El filtro `PortList` añadido durante la prueba evitó que los intentos del bloque 3 pudieran salir por una NIC física.

## Cierre

- drone se paró con Ctrl+C y la GUI se cerró desde su ventana, sin forzarla. Después, `tasklist` no muestra ningún `drone.exe` ni `ostinato.exe`.
- La copia de prueba y sus logs se quedan en `out/live-test/`, fuera de git, como evidencia: `drone-run1.log`, `drone-run2.log`, `drone.log`, `drone-block3-timed.log` y `drone-block3b-timed.log`.
