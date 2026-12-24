# Brief de implementación — OST-400: línea base del TX

- **Plan:** `docs/superpowers/plans/2026-12-18-ostinato-next-fase3-motores-generacion-cli.md`, tarea OST-400 (E56, gate G5)
- **Riesgo (§34.7):** medio — solo tests, una herramienta y un header de `rpc/`; no cambia el comportamiento de drone ni de la GUI, pero la medida en vivo envía tráfico real por el loopback
- **Worktree:** `.claude/worktrees/next-fase3-a8861c`, base `9481889`

## Objetivo
Una línea base medible del TX antes de que OST-403 y OST-405 lo toquen:
- `tst_txbench`, con `QBENCHMARK`, mide los helpers del TX y el build de la lista de paquetes sin pcap, y comprueba sus resultados;
- `txbenchtool` y `run-txbench.ps1` miden un drone real en el loopback de Npcap, por RPC, con los mismos cuatro escenarios para `7132b35` y para este build;
- `docs/next/TX_BASELINE_REPORT.md` recoge el método y los datos.

El implementer hace los pasos 1 a 4 del plan (código, tests y la medida de `tst_txbench`). El build de `7132b35` y las medidas en vivo los hace Opus, con la aprobación del usuario.

## Comportamiento actual (evidencia del scout, comprobada por Opus)
- `server/abstractport.h:70`: `AbstractPort(int id, const char *device)`. Tiene 18 virtuales puras:
  - control exclusivo: `:87-88`;
  - lista de paquetes: `clearPacketList`, `loopNextPacketSet`, `appendToPacketList`, `setPacketListLoopMode` y `setPacketListTtagMarkers` (`:104-112`);
  - TX: `startTransmit`, `stopTransmit`, `isTransmitOn` y `lastTransmitDuration` (`:124-127`);
  - captura: `:129-132`;
  - emulación de dispositivos: `:150-152`.
- `server/abstractport.cpp:41-65`: el constructor crea un `DeviceManager` (`:57`) y toma `StreamTiming::instance()` (`:64`).
- La lista de paquetes:
  - `int updatePacketList()` es pública y no virtual (`server/abstractport.h:113`, `abstractport.cpp:231`). La llaman `server/myservice.cpp:462` (`startTransmit`) y `:829` (`build`), las dos solo si `isDirty()`;
  - `updatePacketListSequential()` y `updatePacketListInterleaved()` están en `abstractport.cpp:259` y `:520`.
- Helpers sin pcap:
  - `server/txpacket.h`: `sendTxPacket` (`:46-48`) y `sendQueueResult<Hdr>` (`:163-166`);
  - `server/packetlistcount.h`: `InterleavedStream` (`:140-144`) y `forEachInterleavedPacket` (`:160-164`);
  - `tests/tst_txpacket.cpp:36-43` define su propia `TestHdr` de 16 bytes.
- Tests que compilan fuentes de `server/`: `tst_timestamp` (`tests/CMakeLists.txt:137-141`: `linkstubs.cpp`, `server/streamtiming.cpp`, `LIBS ostproto ostversion`) y `tst_droneparams` (`:127-133`, con `ostpcap`). `ost_add_test()` (`:4-12`) no pasa argumentos ni etiquetas a CTest. Ningún test usa `QBENCHMARK` ni instancia `AbstractPort`.
- RPC de un TX:
  - `addStream` crea el stream vacío (`server/myservice.cpp:251-315`) y `modifyStream` le pone el contenido (`:364`);
  - `build` hace el build si el puerto está sucio y rechaza un puerto que transmite (`:809-851`);
  - `startTransmit` pone a cero las estadísticas por stream y arranca (`:420-479`);
  - `getStats` da `is_transmit_on` (`:658`), `tx_pkts` y `tx_bytes` (`:674-676`);
  - `StreamStats.tx_duration` (`common/protocol.proto:303`) da la duración del último TX.
- Cliente sin GUI:
  - `PbRpcChannel(QString serverName, quint16 port, const Message &notifProto)` (`rpc/pbrpcchannel.h:153`), con `establish()` (`:169`), la señal `connected()` (`:204`) y `setCallTimeout()` (`:194`). Cada `done` corre diferido, una vez (CLAUDE.md, RPC v2);
  - la GUI envía `checkVersion` con `client_name`, `version`, `rpc_features = kRpcFeatureCallId` y el token si lo hay (`client/portgroup.cpp:240-270`);
  - `tests/tst_pbrpcchannel.cpp:424` ya usa el canal sin `PortGroup`.
- drone:
  - lee `drone.ini` junto al exe si existe (modo portable, `server/drone_main.cpp:115-118`);
  - opciones `-a <address>`, `-d`, `-p <port>` (`server/params.cpp:48-53`; puerto por defecto 7878). `7132b35` no tiene `-a`, así que la dirección va en `RpcServer/Address`;
  - en `7132b35`, `PortList/Include` en Windows solo compara la descripción del adaptador, y el loopback es `Adapter for loopback traffic capture`. OST-020 añadió el nombre `\Device\NPF_Loopback` (`docs/ai/implementation-briefs/OST-020-npcap-loopback.md:31-35`, `:203`).
- La cola de envío en el loopback: en `7132b35`, cada `PacketSequence` de 1 s o menos usa `pcap_sendqueue_transmit` si ningún paquete de la lista lleva T-Tag (`pcaptxthread.cpp:323`). El loopback la rechaza y devuelve 0 bytes, y `7132b35` cuenta los paquetes como enviados (`ret >= 0`, `:325-329`). Desde OST-020 el loopback envía siempre paquete a paquete.
- `docs/next/FINDINGS-1.3.0.md`, citas desfasadas:
  - F-08 (`:20`): QPC está en `server/pcaptxthread.cpp:805`, `:809`, no en `:737-748`; `gettimeofday` está en `:824`, `:828`, no en `:762-766`;
  - F-09 (`:21`): `sendTxPacket` se usa en `:635-637`, la marca del T-Tag está en `:577-580`, y los `#if 0` están en `:570`, `:583` y `:663`;
  - F-10 (`:22`): el llamador y el test están sin comprobar;
  - F-13 (`:25`): `frameValue` está en `common/streambase.cpp:621`, y la copia por protocolo en `:642-651`.

## Comportamiento deseado

**1. `tests/benchport.h`** (cabecera GPL del repo):
- `class BenchPort : public AbstractPort` sin pcap: `explicit BenchPort(int id = 0)`, que pasa un nombre de dispositivo fijo (`"bench"`);
- `appendToPacketList()` copia el paquete en un único buffer reutilizado (sin reservar memoria por paquete) y cuenta paquetes y bytes; `loopNextPacketSet()` cuenta los conjuntos; `clearPacketList()` pone los contadores a cero;
- el TX, la captura y la emulación no hacen nada: `isTransmitOn()` es falso, `lastTransmitDuration()` es 0, `captureData()` es `nullptr` y `sendEmulationPacket()` devuelve 0;
- accesores `quint64 appendedPackets() const`, `quint64 appendedBytes() const` e `int packetSets() const`.

**2. `tests/tst_txbench.cpp`** (`QTEST_GUILESS_MAIN`). Cada fila mide con `QBENCHMARK` y además comprueba el resultado; la comprobación va fuera del bucle medido:
- `sendTxPacket_data` / `sendTxPacket`: 64 y 1518 bytes, con y sin T-Tag. Con un lambda que cuenta, hay 1 envío por llamada y el paquete queda igual después;
- `sendQueueResult_data` / `sendQueueResult`: un buffer de 1 MiB de paquetes de 64 bytes con una `TestHdr` de 16 bytes, como `tst_txpacket`. `sent.pkts` es el número de paquetes del buffer;
- `interleavedSchedule_data` / `interleavedSchedule`: 10 y 1000 streams iguales durante 1 s. Las visitas `Added` son las previstas por la tasa;
- `updatePacketList_data` / `updatePacketList`, con `BenchPort` y streams Ethernet II + IPv4 + UDP + payload de 64 bytes, todas las filas:
  - secuencial, 1 stream de 1000 paquetes, longitud fija;
  - secuencial, 1 stream de 1000 paquetes, longitud aleatoria 64-1518;
  - secuencial, 10 000 streams de 10 paquetes;
  - interleaved, 1000 streams de 100 paquetes a 10 pps.

  Cada fila comprueba `appendedPackets()` contra el número que dan las reglas de `updatePacketListSequential/Interleaved`. La fórmula va en un comentario de una línea junto al valor.

**3. `rpc/rpcsynccall.h`** (solo cabecera, en `pbrpc`):
```cpp
// Runs one call of a generated stub and waits for its done in a local event loop;
// false on failure or after timeoutMs, with the reason in *error
template <typename Stub, typename Request, typename Reply>
bool rpcSyncCall(Stub *stub,
                 void (Stub::*method)(google::protobuf::RpcController *, const Request *,
                                      Reply *, google::protobuf::Closure *),
                 const Request &request, Reply *reply, int timeoutMs, QString *error);
```
El `done` puede llegar después del plazo: el controlador y la respuesta tienen que seguir vivos hasta entonces, o la llamada se cancela con `StartCancel()`. La forma la eliges tú, pero sin escribir en memoria liberada (se revisa con ASan).

**4. `tests/txbenchtool.cpp`** (`QCoreApplication`; sin ctest, como `captureimporttool`):
- **Opciones:** `txbenchtool --drone 127.0.0.1:<port> --scenario <name> --label <text> --run <n> --json <file>`. Añade una línea JSON por ejecución al archivo; un error va a stderr con su código de salida.
- **Por ejecución:**
  1. conecta y envía `checkVersion` como la GUI (`client_name "txbenchtool"`, la versión de `ostversion`, `rpc_features = kRpcFeatureCallId`, sin token);
  2. busca el puerto. **Sale con 2 sin tocar nada si el elegido no es el loopback**: en Windows, si su nombre no contiene `NPF_Loopback`; en Linux, si no es `lo`;
  3. borra los streams del puerto, pone el modo de transmisión con `modifyPort`, crea los streams con `addStream` y `modifyStream` (una petición cada uno) y pide `build`;
  4. pide `startTransmit`, y `getStats` cada 100 ms hasta que `is_transmit_on` sea falso o pasen 30 s. En ese caso pide `stopTransmit` y marca `partial`;
  5. lee `getStats` y `getStreamStats`, y borra los streams.
- **Campos de cada línea:** `label`, `scenario`, `run`, `streams`, `frames_expected`, `target_pps`, `build_ms`, `tx_pkts`, `tx_bytes`, `tx_seconds` (`tx_duration`), `wall_seconds`, `achieved_pps` (`tx_pkts / tx_seconds`) y `partial`.
- **Escenarios** (todos con tramas de 64 bytes, Ethernet II + IPv4 + UDP + payload, con las dos MAC a cero). El primer stream lleva además Signature: con un T-Tag en la lista, `7132b35` envía paquete a paquete, como hace siempre el drone de hoy en el loopback:

  | Nombre | Modo | Streams | Tasa | Paquetes |
  |---|---|---|---|---|
  | `single-topspeed` | secuencial | 1 | 1 000 000 pps | 2 000 000 |
  | `single-10k` | secuencial | 1 | 10 000 pps | 100 000 |
  | `interleaved-1000` | interleaved | 1000 | 10 pps cada uno | 100 cada uno |
  | `sequential-10000` | secuencial, cada stream va al siguiente | 10 000 | 10 000 pps cada uno | 10 cada uno |

- **Enlace:** `pbrpc`, `ostproto`, `ostversion`, `Qt6::Network` y `linkstubs.cpp`.

**5. `tests/txbench/run-txbench.ps1` y `tests/txbench/drone.ini`:**
- **`drone.ini`** (plantilla):
  ```ini
  [RpcServer]
  Address=127.0.0.1
  [PortList]
  Include=Adapter for loopback traffic capture
  ```
- **El guion:** `run-txbench.ps1 -DroneDir <carpeta con drone.exe> -Tool <txbenchtool.exe> -Label <texto> [-Port 7878] [-Runs 3] [-Scenarios <lista>]`.
  - **Antes de arrancar**, comprueba que `<DroneDir>\drone.ini` existe, que tiene `Address=127.0.0.1` y que su `Include` es solo el del loopback. Si algo falla, sale sin arrancar nada. **Nunca escribe en `<DroneDir>`** ni en otra carpeta que no sea la de resultados.
  - **Durante la medida:**
    - arranca `drone.exe -d -p <Port>` con su salida a un log en `out/txbench/results/` y espera a que `127.0.0.1:<Port>` escuche;
    - por cada escenario y ejecución llama a `txbenchtool` una vez;
    - mide los segundos de CPU de drone (`TotalProcessorTime`, antes y después) y su `PeakWorkingSet64`, y los añade a la línea JSON.
  - **Al acabar**, para con `Stop-Process` solo el drone que arrancó, por su PID, también si algo falla (`try`/`finally`).
  - Los resultados van a `out/txbench/results/<label>-<yyyyMMdd-HHmmss>.jsonl`.

**6. `tests/CMakeLists.txt`:**
- `ost_add_test()` acepta `ARGS` (varios valores, pasados a `add_test`) y `LABELS`;
- `tst_txbench` con `ARGS -iterations 1` y `LABELS benchmark`; compila `benchport.h`, `server/abstractport.cpp`, lo que haga falta para enlazar, y `linkstubs.cpp`. Si una fuente arrastra pcap, enlaza `ostpcap` (en Windows se carga en diferido) sin llamar a pcap;
- `txbenchtool` como `add_executable`, sin `add_test`.

**7. Documentos:**
- `docs/next/TX_BASELINE_REPORT.md` (en inglés), con estas secciones:
  - método: los benchmarks, la herramienta, el guion y los escenarios;
  - por qué el primer stream lleva Signature, y por qué el loopback no mide `pcap_sendqueue_transmit`, que queda para OST-709;
  - entorno: CPU, sistema y Npcap, que rellena Opus;
  - la tabla de medianas de `tst_txbench -median 7` en `msvc-release`, con tu ejecución real;
  - la tabla de la medida en vivo, vacía, para Opus.
- `docs/next/README.md`: una línea en el índice.
- `docs/next/FINDINGS-1.3.0.md`: las citas de F-08, F-09, F-10 y F-13, corregidas contra el código de hoy. Comprueba cada una; F-10 está sin comprobar. Solo las citas: el estado y el texto no cambian.

## Alcance permitido
- Nuevos: `tests/benchport.h`, `tests/tst_txbench.cpp`, `tests/txbenchtool.cpp`, `tests/txbench/run-txbench.ps1`, `tests/txbench/drone.ini`, `rpc/rpcsynccall.h` y `docs/next/TX_BASELINE_REPORT.md`.
- Cambios: `tests/CMakeLists.txt`, `rpc/CMakeLists.txt` (solo si el header tiene que listarse), `docs/next/README.md` y `docs/next/FINDINGS-1.3.0.md`.

## Fuera de alcance
- Nada de `server/`, `common/`, `client/` ni de la otra parte de `rpc/` cambia: si una fuente de `server/` no enlaza en el test, para y dilo, sin tocarla.
- Ni el build de `7132b35` ni ninguna ejecución de drone en vivo ni de `run-txbench.ps1`: son de Opus, con aprobación.
- Ningún `.proto`, fixture, preset ni workflow de CI.

## Interfaces y compatibilidad
- **C++/Qt/API:** `rpcSyncCall` es nueva y la usará `ostinato-cli` (OST-401); `BenchPort` la reusan OST-403 y OST-406.
- **Protobuf:** sin cambios.
- **Sesiones y PCAP:** sin cambios.
- **Windows:** `txbenchtool` es de consola; el guion es Windows PowerShell 5.1.
- **Linux:** `tst_txbench` y `txbenchtool` compilan y `tst_txbench` pasa en las tres configuraciones de Linux.
- **Compatibilidad hacia atrás:** `txbenchtool` habla con un drone 1.3.0 (v1, sin `rpc_features`) y con el de hoy (v2). En `7132b35` hay que usar solo RPC que ya existen allí; todas las de arriba existen en 1.3.0.

## Dependencias y licencia
- Dependencia nueva o cambiada: ninguna.
- Aprobación: no hace falta para el código. Las descargas que pida el build de `7132b35`, si hacen falta, y cada medida en vivo las aprueba el usuario (Opus).

## Tests
- **Unitarios:** `tst_txbench` (filas de arriba). En ctest, con `-iterations 1`: cada fila corre una vez y comprueba su resultado.
- **Regresión:** los 45 tests de hoy siguen en verde.
- **Windows:** `msvc-release` y `msvc-debug`. Además, `out/build/msvc-release/tst_txbench.exe -median 7`, con la salida real al informe.
- **Linux:** `linux-release`, `linux-clang-release` y `linux-asan`, sin errores de ASan ni UBSan.
- **`txbenchtool`:**
  - `--help` sale con 0;
  - sin `--drone` sale con 1;
  - contra un puerto cerrado (127.0.0.1:1) sale con 3 en menos de 5 s.

  Todo esto, sin drone en marcha.
- **Fixtures offline o laboratorio aislado:** no hay laboratorio; la medida en vivo es de Opus, en el loopback.

## Criterios de aceptación
- [ ] `tst_txbench` pasa en las cinco configuraciones, y sus filas comprueban resultados, no solo miden.
- [ ] `BenchPort::appendToPacketList()` no reserva memoria por paquete.
- [ ] `txbenchtool` rechaza un puerto que no es el loopback (exit 2) antes de enviar nada al puerto; el código lo deja claro y Opus lo revisa.
- [ ] `run-txbench.ps1` no escribe fuera de `out/txbench/results/`, rechaza un `drone.ini` que no sea de solo loopback y solo para el drone que arrancó.
- [ ] `rpcSyncCall` no escribe en memoria liberada si el `done` llega tarde (`linux-asan`).
- [ ] Las citas de F-08, F-09, F-10 y F-13 coinciden con el código, comprobadas una a una.
- [ ] No se modificó ningún archivo fuera del alcance.
- [ ] Comandos de test exactos y resultados reales en el informe.

## Riesgos y rollback
- **`abstractport.cpp` arrastra medio `server/` al enlazar.** Lista lo que haga falta. Si hiciera falta cambiar código de `server/`, para y repórtalo.
- **Benchmarks ruidosos en un PC de escritorio.** Mediana de 7; el informe dice que son datos de un solo equipo.
- **Rollback:** revertir el commit; nada de producto cambia.

## Cambios de Opus tras las primeras medidas en vivo
- **MAC a cero:** con `02:00:00:00:00:02`, los 4 primeros bytes son la familia AF_INET en DLT_NULL, y Npcap rechaza cada trama (error 87).
- **Signature en el primer stream:** este brief suponía que un escenario de más de 1 s no usaba la cola de envío de `7132b35`. La condición mira cada `PacketSequence`, no el escenario, así que esas medidas contaban paquetes que no salieron.
- **Memoria reservada máxima** (`drone_peak_commit_bytes`) en el JSON, además de la residente. Probé también a apuntar `rx_pkts`, pero drone no cuenta ahí sus propios envíos (`server/pcapport.cpp:74`, `:118`), así que lo quité.
- **Contadores asentados:** drone copia los del hilo de TX una vez por segundo; la herramienta espera a dos lecturas iguales, separadas 1,2 s.

## Aprobaciones
- Revisión de Opus: aprobada para pasar al implementer.
- Aprobación del usuario:
  - el brief no la necesita (riesgo medio, sin dependencias);
  - el plan de la fase está aprobado (2026-12-18, «si», reenviado por la sesión principal);
  - el build de `7132b35` con sus posibles descargas y cada medida en vivo, pendientes; los pide Opus.
