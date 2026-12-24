# Fase 3 de Ostinato Next: motores, generación y CLI — plan de implementación

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking. En este repo el ciclo es el de `CLAUDE.md` ("AI workflow"): scout Haiku → brief → aprobación → implementer Sonnet con TDD → revisión de Opus → commit y log.

**Goal:** drone expone sus motores de tráfico detrás de un contrato común con un manifiesto de capacidades; el backend PCAP cuenta intentos, envíos correctos y fallos; los streams se describen en un escenario versionado con semilla, unidades de tasa explícitas, listas e IMIX propios; la firma lleva número de secuencia y la analítica da pérdida, duplicados, reordenamiento, percentiles e IPDV; una CLI sin GUI importa, ejecuta y exporta en la CI; y los adaptadores de TRex y MoonGen existen probados contra simuladores. Todo medido contra una línea base del TX tomada antes de tocarlo.

**Architecture:**
- **Contrato dentro de drone.** `TrafficBackend` (§13.1 del v1.8) vive en `server/`. El manifiesto (§31.1) es un tipo de `common/` con su JSON, así que drone lo produce y la GUI y la CLI lo leen con el mismo código. Viaja por un método RPC nuevo, `getCapabilities`, que el cliente solo llama si drone lo anuncia en `rpc_features` (bit 1, reservado por ADR-0004).
- **El modelo de stream de hoy es el modelo del motor.** `OstProto::Stream` ya es independiente del motor. El escenario versionado (GEN-001) es un documento JSON que envuelve los streams (en el JSON de protobuf) con lo que les falta: versión, semilla, puerto y agente, unidad de tasa y duración. Se convierte a `StreamConfigList` antes de aplicarlo.
- **Lo nuevo de generación** (semilla, listas de longitudes, modificadores en lista y con repetición, secuencia en la firma) entra en los `.proto` como campos `optional` y solo se envía a un drone que lo anuncia. Un drone que no lo anuncia no recibe la función: el cliente la rechaza antes (§31.1, "no degradar en silencio").
- **Motores externos** (TRex, MoonGen) se ejecutan como procesos que drone supervisa. El adaptador genera el perfil (Python de TRex o Lua de MoonGen) solo con valores validados, y los tests usan un motor falso. No hay dependencias nuevas en C++: el cliente Python de TRex lo pone la instalación de TRex en el laboratorio.

**Tech Stack:** C++20, Qt 6.12.1 (Core, Network, Test; Widgets solo en la GUI), protobuf 36.2 (vcpkg, con su `json_util`), Qt Test + CTest con `QBENCHMARK`, PowerShell para la medida en vivo, MSVC 14.51 y GCC 13/Clang 18.

**Spec:**
- **Plan maestro de la sesión** (`revisa-todo-el-c-digo-structured-milner.md`, en la carpeta de planes de Claude Code, fuera del repo): tabla "Fase 3" (`:310-321`), punto E56 (`:1013-1020`), hallazgos F-08, F-11 y F-12 (`:1129`), mejoras de las líneas `:50-53`, `:60-66` y `:69-74`.
- **Plan maestro v1.8** (`D:\Proyectos\ostinato-next-orchestrator-kit\Plan_Maestro_Ostinato_Next_2026_v1.8.docx`): §13 (motores, contrato y reglas de TRex y MoonGen), §27.2 (GEN-001…010), §27.3 (ENG-001…010), §27.5 (ANA-001…007), §27.6 (AUT-003, AGT-001, AGT-002), §31.1 (manifiesto) y §31.2 (ciclo de vida de un trabajo).
- **Hallazgos:** `docs/next/FINDINGS-1.3.0.md`, filas F-08, F-11, F-12 (y F-09, F-10, F-13 por sus citas).

## Contexto (scouts, 2026-12-18, base `07be535`)

- **TX** (`server/pcaptxthread.cpp`):
  - Windows usa `pcap_sendqueue_transmit` solo si la cola sirve, dura 1 s o menos y no hay T-Tag (`:389-396`). Si no, y en Linux siempre, `sendQueueTransmit()` envía paquete a paquete (`:554-681`). El loopback de Npcap (DLT_NULL) va siempre paquete a paquete desde OST-020 (`server/pcapfilters.h:79-81`).
  - Ya cuenta `txPktsAttempted_` y `txFailures_` (`:638-657`), pero no salen de drone: `PortStats` solo tiene `tx_pkts` y `tx_bytes` (`common/protocol.proto:273-278`).
  - `stats_` queda sin iniciar si falla `pcap_open_live` (`:50-64`), y `udelayFn_` no se inicia en el constructor (`:78-88`).
- **Helpers puros:** `server/txpacket.h` (`sendTxPacket`, `sendQueueResult`) y `server/packetlistcount.h` (`forEachInterleavedPacket`) no necesitan pcap. Nadie usa `QBENCHMARK`.
- **Build de la lista:** `AbstractPort::updatePacketListSequential/Interleaved()` (`server/abstractport.cpp:259-818`) llama a `StreamBase::frameValue()` por paquete. `frameValue()` crea un `QByteArray` por protocolo y lo copia (`common/streambase.cpp:645-651`; F-13 cita líneas viejas).
- **`server/` no es una biblioteca:** `drone` compila sus fuentes (`server/CMakeLists.txt:31-61`), y cada test vuelve a listar las que necesita (`tests/CMakeLists.txt:127-141`). Ningún test instancia `AbstractPort`.
- **Firma:** es un trailer TLV con magic al final (`common/sign.h:28-57`). Su tipo tiene 5 bits y su longitud 3 (`common/sign.cpp:280`), y un TLV desconocido se salta (`:288`). No hay número de secuencia. El T-Tag es de 8 bits, se escribe al enviar y se restaura siempre (`server/txpacket.h:46-79`).
- **RX y latencia:**
  - `PcapRxStats` cuenta por GUID sin tomar el mutex (`server/pcaprxstats.cpp:145-148`, carrera con `:224-236`).
  - `StreamTiming` es un singleton con un GC de 30 s por reloj de pared (`server/streamtiming.cpp:164-204`). Borra cada RX sin TX emparejado (`:156`) y nunca libera `PortTiming` (`:131-133`).
  - La "jitter" es la media de |ΔD| (`:84-85`), y el cliente la divide por otra base (`client/streamstatsmodel.cpp:201-202`).
  - `USE_NSEC_TIMESTAMP` no se define nunca, así que Linux mide con `gettimeofday` (`server/timestamp.h:49-54`).
- **Modelo de stream:**
  - Ya hay IMIX simple (7:4:1, `common/streambase.cpp:266-272`), modo continuo (`StreamControl.e_sm_continuous`), ráfagas y modificadores en incremento, decremento y aleatorio con máscara (`common/protocol.proto:105-125`).
  - Lo aleatorio no se puede repetir: la longitud usa la dirección del objeto (`common/streambase.cpp:256`), y los campos y el payload usan `QRandomGenerator::global()` (`common/abstractprotocol.cpp:1186`, `common/payload.cpp:157`, `common/ip4.cpp:436`, `:489`, `common/ip6.cpp:341`, `:404`, `common/arp.cpp:348`, `:456`, `common/iputils.h:64`, `:115`).
  - Un modo de longitud desconocido da 64 bytes con un aviso (`common/streambase.cpp:274-278`).
  - Los Bits/Sec de la GUI son L1, con 20 bytes de preámbulo e IFG (`client/ratecalc.h:30-45`).
- **CLI:** `client/main.cpp` crea `QApplication` antes de leer los argumentos (`:56`, `:90`), y `PortGroup` usa diálogos (`client/portgroup.cpp`). `tests/captureimporttool.cpp` ya es una herramienta con `QCoreApplication` que enlaza `ostprotogui` (`:205-207`; `tests/CMakeLists.txt:392-399`).
- **Inventario:** `Port` tiene `speed` y `mtu` (`common/protocol.proto:226-227`), que salen de sysfs y netlink en Linux y de `GetAdaptersAddresses` en Windows. No hay driver, firmware, colas ni NUMA.
- **Base para comparar (E56):** `7132b35` tiene `RpcServer/Address`, `PortList/Include` y `PortList/Exclude` (`server/drone.cpp`, `server/settings.h`) y compila con Qt 6.8.3 y protobuf 3.21.12 de vcpkg (`CMakePresets.json` de ese commit).
- **Tests:** 45 ejecutables con `ost_add_test()`.

## Global Constraints

- Qt **6.12.1**, C++20, protobuf **36.2**. **Ninguna dependencia nueva**: sin YAML (los escenarios son JSON), sin ZeroMQ y sin intérprete de Lua o de Python enlazado.
- **`.proto`:**
  - solo campos `optional` y valores de enum nuevos, con los números de la tabla "Números de campo" de este plan, y ningún número reutilizado;
  - cada campo nuevo va a `compatFieldsAfterFixtures()` (`tests/compatfixtures.h:183`), y cada valor de enum nuevo a la lista equivalente que crea OST-404b;
  - los fixtures de `tests/compat/` no se regeneran; un método RPC nuevo solo **añade** sus `.req` y `.resp`.
- **Compatibilidad:** un par 1.3.0 (GUI, drone o python-ostinato) ve exactamente los marcos de hoy. Una función nueva solo se envía a un drone que la anuncia en su manifiesto. Sin él, el cliente la rechaza con un error que la nombra: nunca la degrada en silencio (§31.1, §13.2).
- **Ruta caliente del TX:** ninguna reserva de memoria por paquete. Los benchmarks de OST-400 no empeoran más de un 10 % en la mediana sin que el informe lo explique.
- **Pruebas en vivo:**
  - solo en el adaptador de loopback de Npcap, con `PortList/Include` de solo loopback en el `drone.ini` de una copia aparte en `out/`, drone en `127.0.0.1`, y tasa, duración y número de paquetes acotados;
  - tu aprobación justo antes de cada una. La GUI, por UI Automation; sin teclas ni ratón sintéticos sin permiso.
- **Motores externos** (TRex, MoonGen): solo código y simuladores, nunca se ejecutan de verdad, y nada se descarga. DPDK nativo, AF_XDP y Pktgen-DPDK (ENG-006…008) siguen en el Laboratorio (OST-705, OST-706).
- **Procesos externos:** `QProcess` con lista de argumentos, nunca un shell. El programa de un motor y su ruta salen solo de `drone.ini`, nunca de una RPC. Los perfiles generados solo llevan valores numéricos o de enum validados, y los bytes del paquete en hexadecimal.
- **Entrada de la red acotada:** lo que drone guarda por GUID recibido (secuencia, latencia) tiene un tope de GUID y de memoria, porque una trama con firma falsa crea un GUID.
- **No se toca** `out/ostinato-windows`, ni el checkout principal, ni Windows Defender.
- **Repositorio:**
  - un commit por tarea, con su brief, su informe, el PASS de Opus y su entrada en `.claude/orchestrator-log.md`;
  - commits en inglés, sin atribución y sin datos personales; `git add` con rutas explícitas; un comando git por llamada;
  - archivos nuevos con la cabecera GPL del repo; documentos de `docs/next/` en inglés y planes y briefs en español.
- **Antes de cada PASS:** ctest en las cinco configuraciones (`msvc-release`, `msvc-debug`, `linux-release`, `linux-clang-release`, `linux-asan`).
- **Sin aprobación, nada de** push, PR, merge, tag, release ni NuGet.

## Números de campo y de método (reservados por este plan)

| Mensaje o enum | Nuevo | Tarea |
|---|---|---|
| `VersionInfo.rpc_features` / `VersionCompatibility.rpc_features` | bit 1 `kRpcFeatureCapabilities` | OST-402 |
| `OstService` | `rpc getCapabilities(PortIdList) returns (PortCapabilitiesList);` al final | OST-402 |
| mensajes nuevos | `PortCapabilities { required PortId port_id = 1; optional string manifest_json = 2; }`, `PortCapabilitiesList { repeated PortCapabilities port_capabilities = 1; optional string agent_json = 2; }` | OST-402 (`agent_json`, OST-408) |
| `PortStats` | `tx_attempts = 27`, `tx_failures = 28` (uint64) | OST-403 |
| `PortStats` | `tx_duration = 29` (double, s), `tx_windows = 30` (uint32), `tx_window_pps_min = 31`, `tx_window_pps_max = 32` (double) | OST-406c |
| `StreamCore` | `random_seed = 18` (uint64), `random_algorithm = 19` (uint32, 1 = SplitMix64 v1), `length_list = 20` (repeated `LengthEntry`); enum `FrameLengthMode.e_fl_list = 5` | OST-404b |
| mensaje nuevo | `LengthEntry { required uint32 length = 1; optional uint32 weight = 2 [default = 1]; }` | OST-404b |
| `VariableField` | `list_values = 8` (repeated uint32), `repeat = 9` (uint32, por defecto 1); enum `Mode.kList = 3` | OST-404b |
| `Sign` (`common/sign.proto`) | `sequence_numbers = 2` (bool) | OST-405 |
| `StreamStats` | `rx_unique = 15`, `rx_duplicates = 16`, `rx_reordered = 17`, `rx_max_reorder_depth = 18`, `rx_late = 19`, `rx_stale = 20` (uint64), `rx_gap_histogram = 21` (repeated uint64) | OST-406a |
| `StreamStats` | `latency_samples = 22`, `latency_min = 23`, `latency_max = 24`, `latency_p50 = 25`, `latency_p95 = 26`, `latency_p99 = 27`, `latency_p999 = 28` (uint64, ns), `latency_stddev = 29` (double, ns), `ipdv_min = 30`, `ipdv_max = 31` (sint64, ns), `ipdv_p99_abs = 32` (uint64, ns), `timestamp_source = 33` (string) | OST-406b |

## Review Focus

Lo que un usuario se encontraría y ningún test cubriría sin este plan. Cada punto tiene su test en la tarea dueña:
1. **Un escenario con funciones nuevas (lista de longitudes, modificador en lista, semilla, secuencia) aplicado a un drone 1.3.0, o a uno que no las anuncia:** se rechaza antes de tocar el puerto, con un error que nombra la función, y nunca se envía otra cosa. Tests `legacyAgentRejectsNewFeatures` y `runValidatesBeforeTouchingPort` (OST-404b).
2. **Una ejecución de N paquetes o de T segundos que termina, o que se para a mano:** los contadores finales cuadran (`tx_attempts == tx_pkts + tx_failures`) y parar dos veces no falla. Test `stopIsIdempotentAndCountersFinal` (OST-403).
3. **Números de secuencia que dan la vuelta a 2^32, y paquetes de la ejecución anterior que llegan tarde:** la vuelta no cuenta como reordenamiento, y lo de otra ejecución no cuenta como duplicado. Tests `seqWrapIsNotReorder` y `previousJobPacketsAreStale` (OST-406a).
4. **La CLI en la CI con el drone caído, el token mal o la huella TLS cambiada:** sale enseguida con el código 3 y un `error.code` distinto para cada causa en el JSON de stdout, y nunca se cuelga. Tests `unreachableDroneExitsQuickly`, `wrongTokenExits3` y `tlsPinMismatchExits3` (OST-401).
5. **Un motor externo que se cuelga o que lanza procesos hijos:** cancelar o pasar del plazo mata el árbol entero. Si drone muere, en Windows muere el árbol entero y en Linux el proceso del motor (el límite de Linux queda documentado). Tests `timeoutFailsJob` (OST-407a), `cancelKillsProcessTree` y `supervisorDeathKillsChildren` (OST-408).

## Patrones a imitar

| Categoría | Fuente | Patrón |
|---|---|---|
| Helpers del TX sin pcap | `server/txpacket.h:46-79`, `tests/tst_txpacket.cpp:36-43` | plantillas con un lambda de envío y cabeceras falsas en memoria |
| Programa externo falso | `tests/CMakeLists.txt:376` (`faketshark`) | un ejecutable de test que imita las salidas del programa real |
| Herramienta sin GUI | `tests/captureimporttool.cpp:205-225` | `QCoreApplication` que enlaza `ostprotogui` sin crear widgets |
| Servicio RPC falso | `tests/rpcservertest.h:41-101` | `OstProto::OstService` con métodos de test, en 127.0.0.1:0 |
| Campos nuevos frente a los fixtures | `tests/compatfixtures.h:178-187` | lista de campos posteriores que el test quita tras `fillMessage()` |
| Referencias regenerables | `tests/tst_capturecorpus.cpp:63-84` | una variable de entorno escribe la referencia; sin ella el test compara |
| ADR | `docs/next/ADR-0004-rpc-v2.md` | estado, contexto con etiquetas de evidencia, decisiones numeradas, alternativas, consecuencias y tests |
| Ajustes de drone | `server/settings.h:45-58` | claves de `drone.ini` por grupo; un valor no válido hace fallar el arranque |

## Estructura de archivos

```
tests/benchport.h                     AbstractPort sin pcap que cuenta lo que recibe (OST-400; lo reusan 403 y 406)
tests/tst_txbench.cpp                 QBENCHMARK de los helpers del TX y del build de la lista (OST-400)
tests/txbenchtool.cpp, tests/txbench/ herramienta y guion de la medida en el loopback (OST-400)
rpc/rpcsynccall.h                     una llamada síncrona con plazo sobre un stub (OST-400; la usa la CLI)
docs/next/TX_BASELINE_REPORT.md       datos brutos y medianas de la línea base (OST-400, cierre)
cli/                                  ostinato-cli: main.cpp, clicommands.*, droneclient.* (OST-401, 404a, 408)
tests/fakedrone.h, tests/tst_cli.cpp  drone falso y tests de la CLI de extremo a extremo (OST-401)
docs/next/ADR-0005-traffic-backend.md el contrato, el manifiesto y su transporte (OST-402)
common/enginecapabilities.{h,cpp}     manifiesto, JSON y validación de streams (OST-402)
server/trafficbackend.h               TrafficBackend y JobLifecycle (OST-402)
server/pcapbackend.{h,cpp}            TrafficBackend sobre AbstractPort (OST-403)
common/scenario.{h,cpp}               escenario versionado, validación y conversión (OST-404a)
docs/next/SCENARIO_FORMAT.md          el formato del escenario y las fórmulas de tasa (OST-404a)
common/streamrandom.h                 aleatorio repetible por semilla (OST-404b)
server/schedulereport.h               informe del horario de Interleaved (OST-404c)
server/seqtracker.h                   secuencia: únicos, duplicados, reordenamiento, huecos (OST-406a)
server/latencystats.h                 histograma, percentiles e IPDV (OST-406b)
common/ratelayers.h                   bytes L1, L2 y L3 (OST-406c)
server/externaljob.{h,cpp}            proceso de un motor externo supervisado (OST-407a, OST-408)
server/engines/                       engineport.*, trexstl.*, trexastf.*, moongen.*, trex/ost_trex_run.py (OST-407)
tests/fakeengine.cpp                  motor falso: ok, error, cuelgue, caída, hijos (OST-407a, 408)
server/nicinventory.{h,cpp}           inventario de la NIC (OST-408)
docs/next/ENGINE_ADAPTERS.md          los adaptadores y lo que solo se valida en el laboratorio (OST-407)
```

## Orden y ciclo

```
Paso 0 ─► 400 ─► 401 ─► 402 ─► 403 ─► 404a ─► 404b ─► 404c ─► 405 ─► 406a ─► 406b ─► 406c ─► 407a ─► 407b ─► 407c ─► 408 ─► Cierre
```

- **OST-400 primero:** es la línea base antes de que OST-403 y OST-405 toquen el TX.
- Cada tarea usa las interfaces de las anteriores:
  - OST-401 usa `rpc/rpcsynccall.h` (400);
  - OST-403, `TrafficBackend` (402) y `BenchPort` (400);
  - OST-404b, el manifiesto (402);
  - OST-406a, la secuencia (405);
  - OST-407, `JobLifecycle` (402) y la CLI (401);
  - OST-408, `ExternalJob` (407a).
- **Puntos de corte:** tras OST-401 hay CLI; tras OST-403, contrato y backend PCAP; tras OST-406c, toda la analítica.

| Tarea | Riesgo | Scout (además de lo ya mapeado) | Revisión de Opus | Tu aprobación |
|---|---|---|---|---|
| OST-400 | medio | `build` y `startTransmit` en `server/myservice.cpp:420`, `:809`; el stream de la prueba en vivo de OST-020; `abstractport.cpp` y lo que arrastra al enlazar | evidencias + `qt-cpp-review` | descargas de vcpkg para `7132b35` si hacen falta; cada medida en vivo |
| OST-401 | medio | `PbRpcChannel` (token y TLS), `PcapFileFormat::open/save`, `OstmFileFormat` | `qt-cpp-review` + `ecc:security-review` | — |
| OST-402 | alto | `rpc_features` en `server/myservice.cpp` y `client/portgroup.cpp`, `Port` del cliente | `ecc:architecture-decision-records` + `qt-cpp-review` + `ecc:security-review` | el ADR-0005 y el brief |
| OST-403 | alto | `PcapTransmitter`, `PcapTxStats`, `MyService::getStats`, las filas de `PortStatsModel` y lo que se guarde por número de fila | `qt-cpp-review` + `qt-ui-design` (fila nueva) | el brief; comprobación en vivo |
| OST-404a | medio | `json_util` de protobuf 36.2 en vcpkg, `client/ratecalc.h` | `qt-cpp-review` + `ecc:security-review` (JSON externo) | — |
| OST-404b | alto | los llamadores de aleatorio citados, `AbstractProtocol` y su stream, `StreamsWidget` | `qt-cpp-review` + `qt-ui-design` (aviso) | el brief |
| OST-404c | bajo | `updatePacketListInterleaved()` | `qt-cpp-review` | — |
| OST-405 | alto | el orden de los TLV (`common/sign.h:28-57`), `PacketSequence`, el build con firma | `qt-cpp-review` + `ecc:security-review` | el brief; comprobación en vivo |
| OST-406a | alto | `PcapRxStats::run()`, `adjustRxStreamStats`, `StreamStatsModel` | `qt-cpp-review` + `ecc:security-review` | el brief; comprobación en vivo |
| OST-406b | alto | `StreamTiming` entero, `PcapTxTtagStats` | `qt-cpp-review` | el brief |
| OST-407a | alto | la API STL de TRex (documentación pública, sin descargar nada); `PortManager` y lo mínimo de un `AbstractPort` sin pcap | `qt-cpp-review` + `ecc:security-review` | el brief |
| OST-407b | medio | la API ASTF de TRex | `qt-cpp-review` + `ecc:security-review` | — |
| OST-407c | medio | la API de MoonGen y su ciclo master/slave | `qt-cpp-review` + `ecc:security-review` | — |
| OST-408 | alto | `QProcess::setChildProcessModifier`, Job Objects, `ETHTOOL_GDRVINFO`, `GetIfEntry2` | `qt-cpp-review` + `ecc:security-review` | el brief |

---

### Paso 0 (Opus)

- [ ] Rama `JeshuF/next-fase3-a8861c`, desde `worktree-next-fase-s3` (`07be535`). Cuando el PR #5 se fusione en `main`, se trae `main` con un merge.
- [ ] Línea base: build y `ctest` de las cinco configuraciones dan `100% tests passed, 0 tests failed out of 45`.
- [ ] Commit de este plan: `docs: Phase 3 plan (engines, generation and CLI)`.

---

### Tarea OST-400: línea base del TX (E56, gate G5)

**Archivos:**
- Crear `tests/benchport.h`, `tests/tst_txbench.cpp`, `tests/txbenchtool.cpp`, `tests/txbench/run-txbench.ps1`, `tests/txbench/drone.ini` (plantilla de solo loopback), `rpc/rpcsynccall.h` y `docs/next/TX_BASELINE_REPORT.md`.
- Modificar `tests/CMakeLists.txt`: `tst_txbench` con la etiqueta `benchmark`, y en ctest con `-iterations 1` para que solo compruebe; `txbenchtool` sin ctest, como `captureimporttool`. Modificar también `docs/next/README.md` (índice) y `docs/next/FINDINGS-1.3.0.md` (citas de F-08, F-09, F-10 y F-13 corregidas).

**Interfaces:**
- Produce:
  ```cpp
  // tests/benchport.h: an AbstractPort without pcap; appendToPacketList() copies the
  // packet into one reused buffer and counts; transmit, capture and emulation do nothing
  class BenchPort : public AbstractPort {
  public:
      explicit BenchPort(int id = 0);
      quint64 appendedPackets() const;
      quint64 appendedBytes() const;
      int packetSets() const;              // loopNextPacketSet() calls
  };
  // rpc/rpcsynccall.h: runs one call of a generated stub and waits for its done;
  // false on failure or after timeoutMs, with the reason in *error
  template <typename Stub, typename Request, typename Reply>
  bool rpcSyncCall(Stub *stub,
                   void (Stub::*method)(google::protobuf::RpcController *, const Request *,
                                        Reply *, google::protobuf::Closure *),
                   const Request &request, Reply *reply, int timeoutMs, QString *error);
  ```
- `txbenchtool --drone 127.0.0.1:<port> --scenario <name> --runs 3 --json <file>` escribe una fila por ejecución: `drone_version`, `scenario`, `build_ms`, `tx_pkts`, `tx_bytes`, `tx_seconds`, `target_pps` y `achieved_pps`. **Sale con 2 sin tocar nada si el puerto elegido no es el loopback**: en Windows, si su nombre no contiene `NPF_Loopback`; en Linux, si no es `lo`.
- Escenarios (cada ejecución dura 30 s como máximo; pasado eso se para y se anota como parcial):

  | Nombre | Streams | Paquete | Tasa | Paquetes |
  |---|---|---|---|---|
  | `single-topspeed` | 1, secuencial | 64 B | 1 000 000 pps | 2 000 000 |
  | `single-10k` | 1, secuencial | 64 B | 10 000 pps | 100 000 |
  | `interleaved-1000` | 1000, interleaved | 64 B | 10 pps cada uno | 100 cada uno |
  | `sequential-10000` | 10 000, secuencial | 64 B | 10 000 pps cada uno | 10 cada uno |

  El primer stream lleva Signature. Sin un T-Tag en la lista, `7132b35` usa la cola de envío en cada `PacketSequence` de 1 s o menos; el loopback la rechaza y ese drone cuenta los paquetes igual (OST-020, B6).

- El guion arranca cada drone, con su `drone.ini` (`RpcServer/Address=127.0.0.1`, `PortList/Include` de solo el loopback). Anota los segundos de CPU de drone (`Get-Process`, antes y después) y su `PeakWorkingSet64`, y guarda los JSON brutos en `out/txbench/results/`.

- [x] **Paso 1: tests que fallan** (`tst_txbench`; cada fila mide con `QBENCHMARK` y además comprueba el resultado):
  - `sendTxPacket_data`: 64 y 1518 bytes, con y sin T-Tag; con un lambda que cuenta, se cuenta 1 por llamada y el paquete queda igual después.
  - `sendQueueResult_data`: 1 MiB de paquetes de 64 bytes con `TestHdr`; `sent` es el número de paquetes del buffer.
  - `interleavedSchedule_data`: 10 y 1000 streams; las visitas `Added` son las previstas.
  - `updatePacketList_data`: con `BenchPort`, 1, 100 y 10 000 streams, secuencial e interleaved, longitud fija y aleatoria; `appendedPackets()` es igual a la suma de paquetes distintos esperada.
- [x] **Paso 2:** ver que fallan (faltan `BenchPort` y el target).
- [x] **Paso 3:** implementar `BenchPort`, `rpcSyncCall`, `txbenchtool` y el guion. `tst_txbench` compila `server/abstractport.cpp` y las fuentes que pida para enlazar, como `tst_timestamp`. Si alguna arrastra pcap, enlaza `ostpcap`, que se carga en diferido, sin llamar a pcap.
- [x] **Paso 4:** ctest en las cinco configuraciones. Medida: `tst_txbench -median 7` en `msvc-release` (y en `linux-release`, como dato), con las medianas al informe.
- [x] **Paso 5 (Opus):** build de `7132b35` en `out/base-7132b35/`. Se extrae con `git archive` (nunca un worktree) y se compila solo `drone`, con su preset, Qt 6.8.3 y su manifiesto de vcpkg. Si vcpkg tiene que descargar algo, te pregunto antes.
- [x] **Paso 6 (Opus, con tu aprobación justo antes):** `run-txbench.ps1` con los dos drones (`7132b35` y este), 4 escenarios × 3 ejecuciones. El informe lleva los datos brutos, las medianas, la diferencia y por qué el loopback no mide `pcap_sendqueue_transmit` (OST-709).
- [x] **Paso 7:** commit `test: TX baseline benchmarks and loopback measurement against 7132b35`.

---

### Tarea OST-401: CLI sin GUI (AUT-003)

**Archivos:**
- Crear `cli/CMakeLists.txt`, `cli/main.cpp`, `cli/clicommands.{h,cpp}`, `cli/droneclient.{h,cpp}`, `tests/fakedrone.h` y `tests/tst_cli.cpp`.
- Modificar `CMakeLists.txt` (`add_subdirectory(cli)`, e instalar `ostinato-cli` en `bin/`), `tests/CMakeLists.txt`, `README.md` (uso de la CLI), `CLAUDE.md` (estructura y distribución) y `docs/next/ARCHITECTURE.md`.

**Interfaces:**
- Produce:
  ```cpp
  // cli/clicommands.h
  enum class CliExit { Ok = 0, Usage = 1, Input = 2, Connection = 3, Refused = 4, Timeout = 5 };
  // Every command writes exactly one JSON document to out: {"command": ..., "ok": true, ...}
  // or {"command": ..., "ok": false, "error": {"code": ..., "message": ...}}; logs go to err
  CliExit cliMain(const QStringList &arguments, QTextStream &out, QTextStream &err);
  // cli/droneclient.h
  struct DroneAddress { QString host; quint16 port = 7878; };
  struct DroneAuth { QByteArray token; bool tls = false; QByteArray pinnedSha256; };
  class DroneClient {
  public:
      bool connectTo(const DroneAddress &, const DroneAuth &, int timeoutMs, QString *error);
      OstProto::OstService_Stub *stub();
      bool grantedFeature(quint32 rpcFeatureBit) const;   // from checkVersion
  };
  ```
- Órdenes:
  - `import <captura> -o <archivo.ostm> [--legacy-importer] [--via-pdml]`;
  - `export <archivo.ostm> -o <archivo.pcap|.pcapng>`;
  - `ports --drone host[:puerto]`;
  - `run --drone host[:puerto] --port <id|nombre> --streams <archivo.ostm> [--replace-streams] [--timeout s] [--report archivo.json]`.
- `run` falla con `Refused` si el puerto ya tiene streams y falta `--replace-streams`. Espera a que el puerto deje de transmitir y escribe las estadísticas del puerto y de cada stream. Si llega `--timeout` (por defecto 300 s) con el TX en marcha, para el TX, escribe el informe igualmente y sale con `Timeout`.
- El token se lee de `--token-file` o de la variable `OSTINATO_DRONE_TOKEN` (`kRpcTokenEnvVar`, `rpc/rpctoken.h:84`, la misma que lee drone), nunca de la línea de órdenes, y se valida con `rpcTokenFromSetting()`. Con TLS, `--tls --pin <sha256>`: sin confianza en el primer uso.
- Los fallos de conexión salen con `Connection` y un `error.code` propio: `unreachable`, `auth_failed`, `tls_failed` (handshake) y `tls_pin_mismatch` (con las dos huellas en el JSON).

- [x] **Paso 1: tests que fallan** (`tst_cli`; ejecuta el `ostinato-cli` compilado con `QProcess`, contra `FakeDrone` en 127.0.0.1:0, en el mismo proceso que el test; espera a la CLI con `QSignalSpy(&process, &QProcess::finished).wait()`, nunca con `waitForFinished()`, que bloquearía el bucle de eventos de `FakeDrone`):
  - `importMatchesLibrary_data`: 4 capturas de `tests/corpus`; el `.ostm` de la CLI es igual (`MessageDifferencer`) al que da `PcapFileFormat` en el proceso del test, con los dos importadores;
  - `exportRoundTrip`: de `.ostm` a `.pcapng` y de vuelta, mismas tramas;
  - `portsListsFakePorts`: el JSON trae los dos puertos falsos con id, nombre, velocidad y MTU;
  - `runAppliesStartsAndReports`: `FakeDrone` recibe `modifyStream` y `startTransmit` y responde con TX apagado y 100 paquetes. Sale con 0, y el informe tiene `tx_pkts` 100;
  - `portWithStreamsNeedsReplace`: sale con 4 y `FakeDrone` no recibe ningún `modifyStream`;
  - `unreachableDroneExitsQuickly`: un puerto cerrado da 3 y `unreachable` en menos de 8 s (la CLI espera 4 s, y en Windows los agota);
  - `wrongTokenExits3` (`auth_failed`) y `tlsPinMismatchExits3` (`tls_pin_mismatch`), con los certificados de `tests/tls/`;
  - `runTimeoutStopsAndReports`: con TX que no acaba, `--timeout 1` da 5, `FakeDrone` recibe `stopTransmit` y el informe existe;
  - `usageErrorsExit1` y `missingFileExits2`.
- [x] **Paso 2:** ver que fallan.
- [x] **Paso 3:** implementar. `ostinato-cli` usa `QCoreApplication` y no crea widgets. Enlaza como `captureimporttool` (`tests/CMakeLists.txt:392-399`): `ostprotogui` (por `PcapFileFormat`, y con él el lector Rust), `pbrpc`, `ostproto`, `ostversion` y `Qt6::Widgets`. `cli/main.cpp` define los dos ganchos que hoy pone `tests/linkstubs.cpp` (`getDeviceMacAddress`, `getNeighborMacAddress`) devolviendo 0, porque la CLI no conoce los dispositivos de drone. Es de consola en Windows.
- [x] **Paso 4:** ctest en las cinco configuraciones; `cmake --install` en una carpeta nueva de `out/` lleva `bin/ostinato-cli.exe`, y `--help` funciona desde ahí.
- [x] **Paso 5:** commit `feat: ostinato-cli to import, export and run streams without the GUI`.

---

### Tarea OST-402: contrato `TrafficBackend` y manifiesto de capacidades (ENG-001, ENG-010)

**Archivos:**
- Crear `docs/next/ADR-0005-traffic-backend.md`, `common/enginecapabilities.{h,cpp}`, `server/trafficbackend.h` y `tests/tst_enginecapabilities.cpp`.
- Modificar:
  - `common/protocol.proto` (mensajes y método de la tabla de números), `common/CMakeLists.txt`;
  - `server/myservice.{h,cpp}` (`getCapabilities` y el bit 1 en `checkVersion`);
  - `client/portgroup.cpp` y `client/port.{h,cpp}` (pedir y guardar el manifiesto si drone concede el bit);
  - `cli/clicommands.cpp` (`ports` incluye el manifiesto);
  - `tests/compatfixtures.h` y `tests/compat/` (solo los fixtures nuevos de `getCapabilities`, con su línea en el `README.md`);
  - `tests/tst_rpcserver.cpp` y `tests/tst_cli.cpp`;
  - `docs/next/README.md`, `ARCHITECTURE.md` y `CLAUDE.md` (notas de arquitectura).

**Propuesta que el ADR examina** (puede cambiarla, con alternativas y evidencia):
1. El contrato vive en drone (el agente). En el cliente solo están el manifiesto y la validación, que son de `common/`.
2. El manifiesto tiene la forma de §31.1 y añade lo que Ostinato necesita validar: modos de transmisión, modos de longitud, modificadores, firmas y límites de trama. Los límites son valores descubiertos, nunca texto.
3. Transporte: `getCapabilities`, solo si drone concede `kRpcFeatureCapabilities`. Un drone 1.3.0 no lo concede, y entonces el cliente usa `legacyCapabilities()`: lo que 1.3.0 sabe hacer.
4. Ciclo de vida (§31.2): `Draft → Validating → Preparing → Running → Stopping → Completed | Failed | Cancelled`. `Reserving` y los leases esperan a AUT-005 (Fase 4). `stop()` es idempotente, y un fallo en `Preparing` limpia y acaba en `Failed`.
5. Alternativas: manifiesto en campos proto tipados; `Port.notes`; un servicio aparte; ninguna RPC nueva (solo el cliente sabe lo de 1.3.0).

**Interfaces:**
- Produce:
  ```cpp
  // common/enginecapabilities.h
  struct EngineCapabilities {
      QString engineId, engineVersion;
      QStringList platforms;
      bool tx = false, rx = false, statelessStreams = false, statefulTcp = false;
      QString hardwareTimestamps;           // "none" | "per-nic-capability"
      QStringList rateUnits;                // "pps", "bps_l1", "bps_l2", "line_percent"
      QStringList transmitModes;            // "sequential", "interleaved"
      QStringList lengthModes;              // "fixed", "increment", "decrement", "random", "imix"
      QStringList fieldModifiers;           // "increment", "decrement", "random"
      QStringList signatures;               // "guid", "ttag"
      QStringList features;                 // later tasks: "seed"
      int minFrameBytes = 0, maxFrameBytes = 0, maxPorts = 0;
      QString timestampSource;              // "software" | "nic-hardware" | "none"
      std::optional<qint64> timestampResolutionNs;
      bool timestampAccuracyKnown = false;
      QJsonObject toJson() const;
      static std::optional<EngineCapabilities> fromJson(const QJsonObject &, QString *error);
  };
  EngineCapabilities legacyCapabilities();  // a 1.3.0 drone
  struct ValidationIssue { QString code, field, reason, recommendation; };
  // code: "unsupported_feature" | "out_of_range" | "invalid_reference"
  QList<ValidationIssue> validateStreams(const EngineCapabilities &, const OstProto::StreamConfigList &);
  // server/trafficbackend.h
  enum class JobState { Draft, Validating, Preparing, Running, Stopping, Completed, Failed, Cancelled };
  class JobLifecycle {                      // pure; legal transitions of §31.2
  public:
      JobState state() const;
      bool moveTo(JobState next, const QString &reason = {});   // false and no change if illegal
      QString reason() const;
  };
  struct BackendResult { bool ok = true; QString error; };
  struct BackendStats {
      quint64 txAttempts = 0, txPkts = 0, txFailures = 0, txBytes = 0, rxPkts = 0, rxBytes = 0;
      QString source;                       // "software" | "hardware" | "engine"
      QString timestampSource;
  };
  class TrafficBackend {
  public:
      virtual ~TrafficBackend() = default;
      virtual EngineCapabilities capabilities() const = 0;
      virtual QList<ValidationIssue> validate(const OstProto::StreamConfigList &) const = 0;
      virtual BackendResult prepare(const OstProto::StreamConfigList &) = 0;
      virtual BackendResult start() = 0;
      virtual BackendResult stop() = 0;     // idempotent
      virtual BackendStats snapshot() = 0;
      virtual JobState state() const = 0;
      virtual void cleanup() = 0;
  };
  ```
- **Transiciones legales** de `JobLifecycle` (las demás son ilegales):

  | Desde | Hacia |
  |---|---|
  | `Draft` | `Validating`, `Cancelled` |
  | `Validating` | `Preparing`, `Failed`, `Cancelled` |
  | `Preparing` | `Running`, `Failed`, `Cancelled` |
  | `Running` | `Stopping`, `Completed`, `Failed`, `Cancelled` |
  | `Stopping` | `Completed`, `Failed`, `Cancelled` |

  `Completed`, `Failed` y `Cancelled` son finales. `stop()` de un backend acaba en `Completed`, con los contadores; `Cancelled` es un trabajo que se mata sin ellos (`ExternalJob::cancel()`, OST-407a). Un trabajo nuevo empieza con otro `JobLifecycle`, en `Draft`.

- [x] **Paso 1:** escribir el ADR-0005, con las decisiones, las alternativas, las consecuencias y los tests de OST-402 y OST-403.
- [x] **Paso 2 (tú):** aprobar el ADR, con o sin cambios.
- [x] **Paso 3: tests que fallan:**
  - **`tst_enginecapabilities`:**
    - `jsonRoundTrip`;
    - `fromJsonRejectsMissingOrWrongTypes`;
    - `unknownKeysIgnored` (un manifiesto más nuevo se lee);
    - `legacyMatches130`;
    - `validateFlagsUnsupportedLengthMode`, `validateFlagsFrameAboveMax` y `validateFlagsBadGotoId`, cada uno con `code`, `field` y `reason`;
    - `lifecycleLegalPaths_data`: todas las transiciones legales de §31.2;
    - `lifecycleRejectsIllegal_data`: por ejemplo `Completed → Running` y `Draft → Running`;
    - `stopFromRunningOrStoppingIsIdempotent`.
  - **`tst_rpcserver`:** `capabilitiesGrantedOnlyWhenOffered`; un cliente v1 no ve el método ni el bit.
  - **`tst_compatfixtures`:** pasa sin tocar los fixtures viejos; los nuevos están en `git status` como archivos nuevos.
  - **`tst_cli`:** `portsIncludesManifest` con `FakeDrone`, y `portsOnLegacyDroneUsesLegacyManifest`.
- [x] **Paso 4:** ver que fallan.
- [x] **Paso 5:** implementar. drone construye el manifiesto `pcap` de cada puerto con `pcapCapabilities(const OstProto::Port &)` (velocidad, MTU, `kMaxPktSize`, sello de tiempo `software`), que OST-403 traslada a `PcapBackend`.
- [x] **Paso 6:** ctest en las cinco configuraciones.
- [x] **Paso 7:** commit `feat: traffic backend contract and engine capability manifest (ADR-0005)`.

---

### Tarea OST-403: backend PCAP normalizado (ENG-002) e intentos frente a envíos correctos (ANA-001)

**Archivos:**
- Crear `server/pcapbackend.{h,cpp}` y `tests/tst_pcapbackend.cpp`.
- Modificar:
  - `server/abstractport.{h,cpp}` (`PortStats` con `txAttempts` y `txFailures`);
  - `server/pcaptxthread.{h,cpp}` y `server/pcaptransmitter.*` (`StatsTuple` con intentos y fallos; `stats_` y `udelayFn_` iniciados en su declaración);
  - `server/portmanager.cpp` (un `PcapBackend` por puerto) y `server/myservice.cpp` (`startTransmit`, `stopTransmit`, `getStats` y `getCapabilities` por el backend);
  - `common/protocol.proto` (`tx_attempts`, `tx_failures`) y `tests/compatfixtures.h`;
  - `client/portstatsmodel.{h,cpp}` (fila "Tx Failures" tras "Bytes Sent", cero cuando drone no la envía), `tests/benchport.h` y `cli/clicommands.cpp` (los dos contadores en el informe);
  - `docs/next/ARCHITECTURE.md`.

**Interfaces:**
- Consume `TrafficBackend`, `JobLifecycle` y `EngineCapabilities` (OST-402), y `BenchPort` (OST-400).
- Produce `class PcapBackend : public TrafficBackend { public: explicit PcapBackend(AbstractPort *port); };`. Es dueño de su `JobLifecycle`, no del puerto.
  - `prepare()` empieza un trabajo nuevo (un `JobLifecycle` nuevo si el anterior acabó), hace el build de la lista si el puerto está sucio, como hoy `MyService::startTransmit`, y convierte `MemoryLimitError` y `OutOfMemoryError` en un `BackendResult` con la causa.
  - `state()` y `snapshot()` pasan de `Running` a `Completed` cuando `isTransmitOn()` del puerto es falso: sin hilo ni temporizador propios.
  - El destructor para el TX si está en marcha.
- `BenchPort` (OST-400) gana `void failSendsFrom(quint64 n);`: su `startTransmit()` recorre la lista una vez en el hilo que llama, cuenta un intento por paquete, falla desde el n-ésimo y actualiza `txAttempts`, `txPkts` y `txFailures`.
- Invariante, al terminar cada ejecución: `txAttempts == txPkts + txFailures`.

- [x] **Paso 1: tests que fallan** (`tst_pcapbackend`, con `BenchPort`):
  - `prepareStartStopReachesCompleted`;
  - `stopIsIdempotentAndCountersFinal`: parar dos veces da `ok`, el estado es `Completed`, y se cumple el invariante;
  - `sendFailuresAreCounted`: `failSendsFrom(50)` sobre 100 paquetes da `txPkts` 50 y `txFailures` 50;
  - `memoryLimitFailsPrepare`: `Failed`, con la causa en el texto;
  - `destroyWhileRunningStops`: sin fugas ni avisos con ASan;
  - `capabilitiesFromPort`: velocidad, MTU y `maxFrameBytes` = `kMaxPktSize`;
  - `validateRejectsFrameAboveMax`.
- [x] **Paso 2:** ver que fallan.
- [x] **Paso 3:** implementar. `MyService` sigue respondiendo igual a un cliente 1.3.0: los campos nuevos son `optional`.
- [x] **Paso 4:** ctest en las cinco configuraciones; `tst_txbench -median 7` dentro del margen de OST-400.
- [x] **Paso 5 (Opus, con tu aprobación):** en el loopback, 1000 paquetes con la GUI por UIA. La fila "Send Failures" da 0, y "Sent Frames" sube lo mismo que los intentos que da la CLI (1000).
- [x] **Paso 6:** commit `feat: PCAP traffic backend with attempted, sent and failed TX counters`.

---

### Tarea OST-404a: escenario versionado (GEN-001), unidades de tasa (GEN-003) y duración (GEN-004)

**Archivos:**
- Crear `common/scenario.{h,cpp}`, `docs/next/SCENARIO_FORMAT.md`, `tests/tst_scenario.cpp` y `tests/data/scenarios/` (escenarios válidos y no válidos).
- Modificar `common/CMakeLists.txt`, `cli/clicommands.cpp` (`validate <escenario> [--drone ...]` y `run --scenario <escenario>`, que aplica cada puerto en su agente) y `client/streamconfigdialog.ui` (el tooltip de Bits/Sec dice "L1: frame + FCS + 20 bytes of preamble and inter-frame gap").

**Interfaces:**
- Produce:
  ```cpp
  // common/scenario.h
  struct ScenarioRate { enum Unit { Pps, BpsL1, BpsL2, LinePercent }; double value = 0; Unit unit = Pps; };
  struct ScenarioStream { OstProto::Stream stream; std::optional<ScenarioRate> rate;
                          std::optional<double> durationSec; };
  struct ScenarioPort { QString agent;  // "host:port"
                        QString port;   // port name or id
                        OstProto::TransmitMode mode = OstProto::kSequentialTransmit;
                        QList<ScenarioStream> streams; };
  struct Scenario { int version = 1; std::optional<quint64> seed; QList<ScenarioPort> ports; };
  std::optional<Scenario> scenarioFromJson(const QByteArray &json, QList<ValidationIssue> *issues);
  QByteArray scenarioToJson(const Scenario &);
  QList<ValidationIssue> validateScenario(const Scenario &);
  // Rate units and duration become packets_per_sec, num_packets or num_bursts
  OstProto::StreamConfigList scenarioStreams(const ScenarioPort &, double portSpeedMbps,
                                             QList<ValidationIssue> *issues);
  ```
- **Documento:** `{"format": "ostinato-scenario", "version": 1, "seed": ..., "ports": [...]}`. Cada stream va en el JSON de `google::protobuf::util::MessageToJsonString`.
  - Una clave desconocida es un error: un archivo más nuevo no se ejecuta a medias.
  - Una `version` mayor que 1 es un error que dice cuál se soporta.
  - Límites: 16 MiB por archivo, 64 puertos, 100 000 streams por puerto.
- **Fórmulas** (en `SCENARIO_FORMAT.md`). L es la longitud media con FCS; con IMIX, la media ponderada.
  - `pps`, tal cual;
  - `bps_l2`: pps = bps / (8·L);
  - `bps_l1`: pps = bps / (8·(L+20));
  - `line_percent`: pps = p/100 · velocidad / (8·(L+20)). Sin velocidad conocida, es un error `out_of_range`.
- **Duración:** `num_packets = round(pps · T)` o `num_bursts = round(bursts/s · T)`. La parada es determinista, porque es un recuento.

- [x] **Paso 1: tests que fallan** (`tst_scenario`):
  - `roundTripKeepsEverything`;
  - `rejectsUnknownKey`, `rejectsNewerVersion` y `rejectsOversized`;
  - `rejectsDuplicateStreamId` (sin `rejectsMissingGotoTarget`: `e_nw_goto_id` no tiene campo de destino, vuelve al primer stream);
  - `rateUnits_data`: 1 Gb/s de L1 con 64 bytes da 1 488 095,24 pps, y de L2 da 1 953 125 pps; 10 % de 1000 Mb/s con 1518 bytes da 8 127,44 pps; `line_percent` sin velocidad da `out_of_range`;
  - `durationToCount_data`: 10 000 pps durante 2,5 s dan 25 000 paquetes, y con ráfagas, las ráfagas;
  - `rejectsNegativeOrNaN_data`.
  - **`tst_cli`:** `validateReportsIssuesAsJson` (sale con 2) y `runScenarioAgainstFakeDrone`.
- [x] **Paso 2:** ver que fallan.
- [x] **Paso 3:** implementar.
- [x] **Paso 4:** ctest en las cinco configuraciones.
- [x] **Paso 5:** commit `feat: versioned scenario documents with explicit rate units and durations`.

---

### Tarea OST-404b: semilla (GEN-007), lista de longitudes (GEN-006) y modificadores en lista y con repetición (GEN-005)

**Archivos:**
- Crear `common/streamrandom.h` y `tests/tst_generation.cpp`.
- Modificar:
  - `common/protocol.proto` (los números de la tabla);
  - `common/streambase.{h,cpp}` (`frameLen`, `frameLenAvg`, `largestFrameLen` y el recuento de variaciones con `e_fl_list`; aleatorio por semilla);
  - `common/abstractprotocol.cpp` (modificadores `kList` y `repeat`, y aleatorio por semilla), y `common/payload.cpp`, `ip4.cpp`, `ip6.cpp`, `arp.cpp` e `iputils.h` (aleatorio por semilla cuando el stream la tiene);
  - `common/enginecapabilities.cpp` (`pcapCapabilities` anuncia `list`, `repeat` y `seed`) y `common/scenario.cpp` (la semilla del escenario pasa a cada stream);
  - `client/streamswidget.cpp`: un stream con funciones que el editor no muestra abre un aviso en lugar del diálogo;
  - `client/portgroup.cpp` (Apply valida con el manifiesto del puerto antes de enviar) y `cli/clicommands.cpp` (`run` valida igual antes de tocar el puerto, y sale con `Refused` y la lista de problemas);
  - `tests/compatfixtures.h`: `compatFieldsAfterFixtures()` y `compatEnumValuesAfterFixtures()` (nueva), para que `fillMessage()` siga poniendo `e_fl_imix` y `kRandom` como últimos valores;
  - `docs/next/SCENARIO_FORMAT.md`.

**Interfaces:**
- Consume `validateStreams` y `pcapCapabilities` (OST-402), y `scenarioStreams` (OST-404a).
- Produce:
  ```cpp
  // common/streamrandom.h: the same value for the same (seed, salt, index) on every platform
  constexpr quint32 kStreamRandomAlgorithm = 1;     // SplitMix64 v1
  constexpr quint64 kGolden = 0x9E3779B97F4A7C15ull;
  quint64 splitMix64(quint64 z);   // the finalizer that common/streambase.cpp:258-260 uses today, moved here
  // splitMix64(splitMix64(seed + (salt + 1) * kGolden) + (index + 1) * kGolden)
  quint64 streamRandom(quint64 seed, quint32 salt, quint64 index);
  // salt: 0 frame length, 1 payload, 0x100 + n variable field n, 0x200 + protocol id for protocol fields
  // splitMix64(scenarioSeed + (streamId + 1) * kGolden): the stream seed from the scenario seed (OST-404a)
  quint64 streamSeed(quint64 scenarioSeed, quint32 streamId);
  bool streamUsesEditorUnknownFeatures(const OstProto::Stream &);  // client/streamswidget.cpp
  ```
- **Sin semilla, todo es como hoy**: la longitud aleatoria por la dirección del objeto y los campos por `QRandomGenerator::global()`.
- **Lista de longitudes:** un round-robin ponderado suave (el de nginx), con un periodo igual a la suma de los pesos. Ese periodo entra en el recuento de variaciones del stream.
- **`repeat = N`:** cada valor se repite N paquetes. El desbordamiento da la vuelta dentro de `count`, como hoy (la política queda documentada).

- [x] **Paso 1: tests que fallan:** (el brief cambia las sales y el código de salida de `run`: 2, no 4)
  - **`tst_generation`:**
    - `sameSeedSameFrames`: dos `StreamBase` del mismo stream con semilla, objetos distintos, dan los mismos bytes en 1000 tramas con longitud, campo y payload aleatorios;
    - `differentSeedDifferentFrames`;
    - `noSeedKeepsTodaysBehaviour`;
    - `streamRandomVectors`, iguales en Windows y en Linux: `splitMix64(k·kGolden)` para k = 1, 2, 3 da `0xE220A8397B1DCDAF`, `0x6E789E6AA1B965F4` y `0x06C45D188009454F` (SplitMix64 de referencia con semilla 0); `streamRandom(0,0,0)` = `0xA706DD2F4D197E6F`, `streamRandom(1,0,0)` = `0x5E41AB087439611E`, `streamRandom(0,1,0)` = `0x46B73E79F0C37C00`, `streamRandom(0,0,1)` = `0xB382A305F4414F5E`, `streamRandom(0x0123456789ABCDEF, 0x203, 1000)` = `0x26480722D0E86FCD`, y `streamSeed(42, 7)` = `0xCCF635EE9E9E2FA4`;
    - `lengthListWeights`: (64 ×7, 570 ×4, 1518 ×1) da, en 12 tramas, 7, 4 y 1 de cada una, y la media es la ponderada;
    - `listModifierCycles`;
    - `repeatHoldsValue`: con `repeat` 3, cada valor dura 3 tramas;
    - `repeatAndCountWrap`.
  - **`tst_enginecapabilities`:** `legacyAgentRejectsNewFeatures`: `validateStreams(legacyCapabilities(), ...)` da `unsupported_feature` para la lista, `kList`, `repeat` y la semilla, cada una con su campo.
  - **`tst_cli`:** `runValidatesBeforeTouchingPort`: contra un `FakeDrone` sin el bit de capacidades, un escenario con lista de longitudes sale con 4, nombra la función, y `FakeDrone` no recibe ningún `deleteStream`, `addStream` ni `modifyStream`.
  - **`tst_compatfixtures`:** pasa sin regenerar.
  - **`tst_streamrandom`:** sigue igual.
- [x] **Paso 2:** ver que fallan.
- [x] **Paso 3:** implementar.
- [x] **Paso 4:** ctest en las cinco configuraciones; `tst_txbench` dentro del margen.
- [x] **Paso 5:** commit `feat: seeded repeatable generation, weighted length lists and list or repeat field modifiers`.

---

### Tarea OST-404c: informe del horario de Interleaved (GEN-002)

**Archivos:** crear `server/schedulereport.h` y `tests/tst_schedulereport.cpp`; modificar `cli/clicommands.cpp` (`schedule <escenario> [--port n] [--seconds s]`, sin conexión) y `docs/next/SCENARIO_FORMAT.md`.

**Interfaces:**
```cpp
// server/schedulereport.h (header only, over forEachInterleavedPacket)
struct StreamShare { quint32 streamId; double targetPps, scheduledPps, deviationPct; quint64 maxGapNs; };
struct ScheduleReport { QList<StreamShare> streams; double jainFairness; quint64 orderHash; bool starvation; };
ScheduleReport interleavedScheduleReport(const QList<InterleavedStream> &, quint64 minGapNs, double seconds);
```
- Hay inanición si el hueco máximo de un stream pasa de 2 veces su periodo.
- `orderHash` es FNV-1a de la secuencia de ids, y sirve para ver que el orden se reproduce.
- No hay algoritmos nuevos (round-robin, deficit): el horario de hoy ya pondera por tasa. Se añaden si un usuario los pide.

- [x] **Paso 1: tests que fallan:**
  - `equalRatesAreFair`: Jain > 0,999 y desviación < 1 %;
  - `ratiosFollowRates` (1:10);
  - `orderIsReproducible`: el mismo hash dos veces;
  - `saturatedPortFlagsStarvation`: con más tasa que la del puerto, inanición y desviación negativa.
- [x] **Paso 2:** ver que fallan.
- [x] **Paso 3:** implementar.
- [x] **Paso 4:** ctest en las cinco configuraciones.
- [x] **Paso 5:** commit `feat: fairness and deviation report of the interleaved schedule`.

---

### Tarea OST-405: firma con secuencia y ejecución (GEN-009, GEN-010)

**Archivos:**
- Modificar:
  - `common/sign.{h,cpp}` y `common/sign.proto` (`sequence_numbers`);
  - `server/txpacket.h` (sellado al enviar), `server/pcaptxthread.{h,cpp}` (con secuencia se envía paquete a paquete, como con T-Tag; la ejecución sube en cada `start()`), y `server/abstractport.cpp` (el build escribe el ordinal del stream en el hueco de la secuencia);
  - `common/enginecapabilities.cpp` (firma `sequence`), `tests/tst_sign.cpp`, `tests/tst_txpacket.cpp` y `tests/compatfixtures.h`;
  - `docs/next/ARCHITECTURE.md` (formato del trailer).

**Interfaces:**
- **TLV nuevos:**
  - secuencia: tipo 5, longitud 4, byte `0x85`, u32 big endian;
  - ejecución: tipo 6, longitud 2, byte `0x46`, u16.
  - Van **antes** de los TLV de hoy, más lejos del final, así que las posiciones del T-Tag (`server/txpacket.h:34-40`) no se mueven, y un drone 1.3.0 los salta y sigue contando el GUID (`common/sign.cpp:288`).
  - Sus posiciones desde el final son constantes de `server/txpacket.h`, junto a las del T-Tag: una con T-Tag y otra sin él, porque los TLV del T-Tag quedan en medio.
- Produce:
  ```cpp
  // common/sign.h
  static bool packetSequence(const uchar *pkt, int len, uint *guid, quint32 *seq, quint16 *job);
  // false, with *guid = kInvalidGuid, when the signature or the two TLVs are not whole
  // server/txpacket.h
  struct SeqStamp { quint32 *counters; quint32 counterCount; quint16 job; };
  // The build leaves the stream's ordinal in the sequence slot; sending reads it, writes
  // counters[ordinal]++ and the job id, sends, and restores the ordinal and the job slot
  template <typename SendFn>
  bool sendTxPacket(SendFn &&send, uchar *pkt, int pktLen, bool ttag, quint8 ttagId, const SeqStamp *stamp);
  ```

- [x] **Paso 1: tests que fallan:**
  - **`tst_sign`:** `sequenceRoundTrip`, `sequenceShortPackets_data`, `sequenceForgedLen`, `sequenceAbsentIsFalse` y `oldParserSkipsNewTlvs` (`packetGuid` y `packetTtagId` siguen dando lo mismo).
  - **`tst_txpacket`:**
    - `stampWritesSeqAndJobAndRestores`;
    - `stampCountsPerStream`: dos ordinales con contadores independientes;
    - `stampWithTtagKeepsBoth`;
    - `shortPacketNotStamped`: se envía igual, sin sellar, y se restaura;
    - `ordinalOutOfRangeNotStamped`.
  - **`tst_txbench`:** filas con sello; sin reservas.
- [x] **Paso 2:** ver que fallan.
- [x] **Paso 3:** implementar.
- [x] **Paso 4:** ctest en las cinco configuraciones; `tst_txbench` dentro del margen para las filas sin sello. **El margen no se cumple** (de +10 a +19 %, menos de 1 ns por paquete; aceptado, ver el brief).
- [x] **Paso 5 (Opus, con tu aprobación):** captura del loopback durante 1000 paquetes con secuencia; la secuencia va de 0 a 999 y la ejecución es la misma en todos.
- [x] **Paso 6:** commit `feat: per-stream sequence numbers and job ids in the packet signature`.

---

### Tarea OST-406a: pérdida, duplicados, reordenamiento y huecos (ANA-002, ANA-003)

**Archivos:**
- Crear `server/seqtracker.h` y `tests/tst_seqtracker.cpp`.
- Modificar:
  - `server/pcaprxstats.{h,cpp}`: un `SequenceTracker` por GUID, y el recuento bajo `streamStatsLock_`, que cierra la carrera de `:145-148`;
  - `server/abstractport.cpp` (`streamStats` y `streamStatsAll` con los campos nuevos), `common/protocol.proto` y `tests/compatfixtures.h`;
  - `client/streamstatsmodel.{h,cpp}`: columnas Duplicates, Reordered y Late, que solo aparecen si algún stream las trae, y "Pkt Loss" como tx − rx únicos cuando hay secuencia;
  - `cli/clicommands.cpp` (todos los campos en el informe) y `docs/next/ARCHITECTURE.md` (la fórmula de pérdida).

**Interfaces:**
```cpp
// server/seqtracker.h (pure, bounded: one window of kSeqWindow bits per GUID)
constexpr quint32 kSeqWindow = 4096;
struct SeqCounts { quint64 unique, duplicates, reordered, maxReorderDepth, late, stale;
                   std::array<quint64, 5> gapHistogram; };  // gaps of 1, 2-3, 4-7, 8-15, 16+
class SequenceTracker {
public:
    void add(quint32 seq, quint16 job);   // a new job resets the window; an older job is stale
    SeqCounts counts() const;             // gaps are counted when they leave the window
};
```
- **Pérdida** (en `ARCHITECTURE.md`), por dirección (puerto TX → puerto RX) y GUID, tras parar y esperar 1 s: `tx_pkts − rx_unique`.
- **Comparación de secuencias:** aritmética serial (RFC 1982), así que la vuelta a 2^32 no es reordenamiento. Un paquete más viejo que la ventana es `late`.
- **Tope:** `constexpr int kMaxSeqGuids = 16384;` por puerto. Un GUID nuevo por encima del tope se cuenta como hoy, sin estadísticas de secuencia, y drone lo avisa una vez en el log.

- [x] **Paso 1: tests que fallan** (`tst_seqtracker`):
  - `inOrderAllUnique`;
  - `duplicatesCounted`;
  - `reorderDepth`: 0, 1, 3, 2, 4 da 1 reordenado de profundidad 1;
  - `gapHistogram_data`;
  - `seqWrapIsNotReorder`: de 0xFFFFFFFE a 0x1;
  - `previousJobPacketsAreStale`: tras pasar a la ejecución 8, un paquete de la 7 es `stale`, no un duplicado;
  - `lateBeyondWindow`;
  - `memoryIsBounded`: 10 000 GUID caben en 6 MiB;
  - `guidCapBoundsMemory`: 100 000 GUID distintos (firmas falsas) dejan `kMaxSeqGuids` trackers y siguen contando los paquetes.
- [x] **Paso 2:** ver que fallan.
- [x] **Paso 3:** implementar.
- [x] **Paso 4:** ctest en las cinco configuraciones.
- [x] **Paso 5 (Opus, con tu aprobación):** en el loopback, TX y RX en el mismo adaptador, 10 000 paquetes con secuencia. `rx_unique` 10 000, y duplicados, reordenados y huecos a 0.
- [x] **Paso 6:** commit `feat: loss, duplicate, reorder and gap statistics from packet sequence numbers`.

---

### Tarea OST-406b: percentiles, IPDV, capas de tasa, precisión de la tasa y temporización (ANA-004, ANA-006, ANA-007, GEN-008; F-08, F-11, F-12)

> **Dividida el 2026-12-23, antes de empezar.** OST-406b es la latencia (ANA-006, ANA-007; F-11, F-12), con los cambios de su brief: percentiles solo con muestras suficientes, el puerto TX en la clave, una marca por segundo en lugar de cada 5 s, ids de marca por GUID, emparejado al anotar, y `latency_min` y `latency_max` con signo. OST-406c es la tasa: `common/ratelayers.h`, el reloj monótono de Linux en `server/timestamp.h`, la tasa pedida frente a la conseguida (ANA-004, GEN-008; F-08) y activar "Stream Statistics" desde la CLI, que hoy solo puede la GUI. Cada una, con su brief, su aprobación y su commit.

**Archivos:**
- Crear `server/latencystats.h`, `common/ratelayers.h`, `tests/tst_latencystats.cpp` y `tests/tst_streamtiming.cpp`.
- Modificar:
  - `server/streamtiming.{h,cpp}`:
    - un `LatencyStats` por (puerto, GUID);
    - los registros del puerto se borran al empezar cada TX (contexto por ejecución, F-12) y `PortTiming` se libera;
    - el GC usa un reloj monótono que se puede inyectar;
    - un RX sin su TX espera hasta 2 s en lugar de borrarse (`:156`);
  - `server/timestamp.h` (F-08): la rama de Linux pasa a `timespec` con `clock_gettime(CLOCK_MONOTONIC)`, con el mismo `udiffTimeStamp()` en µs, y se borra la rama `USE_NSEC_TIMESTAMP`, que nunca se compila (`:30-48`). La espera activa de `server/pcaptxthread.cpp:824-829` pasa de `gettimeofday` a `getTimeStamp()`. La latencia no cambia: el TX y el RX se sellan con la hora de las cabeceras de pcap (`server/pcaptxttagstats.cpp:117`, `server/pcaprxstats.cpp:138-142`);
  - `server/abstractport.cpp`, `common/protocol.proto` y `tests/compatfixtures.h`;
  - `client/streamstatsmodel.cpp`: la media de la jitter con la misma base que drone, y columnas p99 e IPDV máx. cuando las hay;
  - `cli/clicommands.cpp`: en el informe, `rate_layers` y, para F-08 y GEN-008, la tasa objetivo frente a la conseguida, por ventana de 1 s;
  - `docs/next/FINDINGS-1.3.0.md` (F-08, F-11 y F-12 a `fixed`) y `docs/next/ARCHITECTURE.md` (definiciones).

**Interfaces:**
```cpp
// server/latencystats.h (pure, bounded: sparse log-linear histogram, QMap<bucket, count>,
// 128 sub-buckets per power of two, so the relative error is <= 1 %; memory follows the
// buckets seen; StreamTiming keeps at most kMaxSeqGuids (OST-406a) streams per port)
struct LatencySummary { quint64 samples; qint64 minNs, maxNs; double meanNs, stddevNs;
                        qint64 p50, p95, p99, p999; qint64 ipdvMin, ipdvMax; quint64 ipdvP99Abs; };
class LatencyStats {
public:
    void add(qint64 delayNs);   // IPDV (RFC 3393) with the previous sample, consecutive selection
    LatencySummary summary() const;  // 0 samples: everything 0; 1 sample: no IPDV
};
// common/ratelayers.h: bytes counted by drone exclude the FCS
struct RateLayers { quint64 l1, l2, l3; };
RateLayers rateLayers(quint64 pkts, quint64 bytesNoFcs, quint32 l2HeaderBytes);
// l2 = bytes + 4*pkts; l1 = l2 + 20*pkts; l3 = bytes - l2HeaderBytes*pkts
```
- `jitter` (campo 5) se queda para 1.3.0 y queda documentada como la media de |IPDV|.
- `timestamp_source` es `"software-pcap"`.

- [x] **Paso 1: tests que fallan:**
  - **`tst_latencystats`:**
    - `knownDatasetQuantiles`: 1..10 000 µs da p50, p95, p99 y p99.9 dentro del 1 %, y media y desviación exactas;
    - `emptyAndSingle`: sin NaN;
    - `ipdvSigned`: 10, 15, 12 da IPDV mín. −3 y máx. +5;
    - `hugeDelaysNoOverflow`: 2^62 ns.
  - **`tst_streamtiming`:**
    - `rxBeforeTxIsPaired`;
    - `newJobClearsPort`;
    - `startStopStress`: 1000 ciclos sin fugas con ASan;
    - `gcUsesInjectedClock`.
  - **`tst_timestamp`:** `linuxClockIsMonotonic` (solo Linux; en Windows, `QSKIP` con el motivo, y no cuenta).
  - **`tst_scenario`:** `rateLayers_data`, con 64 bytes y 14 de cabecera.
- [x] **Paso 2:** ver que fallan.
- [x] **Paso 3:** implementar.
- [x] **Paso 4:** ctest en las cinco configuraciones.
- [x] **Paso 5:** commit `feat: latency percentiles, IPDV, rate layers and job-scoped stream timing`.

### Tarea OST-406c: tasa pedida y conseguida, y puertos que solo reciben (ANA-004, GEN-008; F-08)

Separada de OST-406b el 2026-12-23. Archivos, interfaces y tests: su brief, `docs/ai/implementation-briefs/OST-406c-rate-accuracy.md`. De la lista de OST-406b son suyos `common/ratelayers.h`, `rateLayers_data` y `linuxClockIsMonotonic`.

- [x] **Paso 1:** aprobación del brief (riesgo alto).
- [x] **Paso 2:** tests que fallan.
- [x] **Paso 3:** implementar.
- [x] **Paso 4:** ctest en las cinco configuraciones.
- [x] **Paso 5:** commit.

---

### Tarea OST-407a: trabajo externo supervisado y adaptador TRex STL (ENG-003)

> El diseño final está en el brief `docs/ai/implementation-briefs/OST-407a-trex-stl.md`: el trabajo es un archivo de datos y no un perfil de Python, y la longitud variable y el IMIX se rechazan.

**Archivos:**
- Crear `server/externaljob.{h,cpp}`, `server/engines/engineport.{h,cpp}`, `server/engines/trexstl.{h,cpp}`, `server/engines/trex/ost_trex_run.py`, `tests/fakeengine.cpp`, `tests/tst_externaljob.cpp`, `tests/tst_trexstl.cpp`, `tests/data/trex/` (perfiles de referencia) y `docs/next/ENGINE_ADAPTERS.md`.
- Modificar `server/CMakeLists.txt`, `server/settings.h` (`Engines/TRex/Python`, `Engines/TRex/Server`, `Engines/TRex/Ports`), `server/portmanager.cpp` (un `EnginePort` por puerto de `Engines/TRex/Ports`, solo si `Engines/TRex/Python` está puesto) y la instalación (`bin/engines/trex/`).

**Interfaces:**
```cpp
// server/externaljob.h
struct ExternalJobSpec { QString program; QStringList arguments; QString workDir;
                         int timeoutMs; qint64 maxOutputBytes = 1 << 20; };
class ExternalJob : public QObject {
    Q_OBJECT
public:
    bool start(const ExternalJobSpec &);          // Draft -> Validating (program exists) -> Preparing -> Running
    void cancel();                                // terminate, kill after 3 s; Cancelled
    JobState state() const;
    int exitCode() const;
    QByteArray standardOutput() const;            // bounded; truncated() says so
    QByteArray standardError() const;
    bool truncated() const;
signals:
    void finished(JobState);
};
// server/engines/engineport.h: a drone port that an external engine drives, so the stream
// RPC of today (modifyStream, build, startTransmit, getStats) reaches it; no pcap. The build
// keeps the frames for the profile; start, stop and stats go through the backend
class EnginePort : public AbstractPort {
public:
    EnginePort(int id, const QString &name, std::unique_ptr<TrafficBackend> backend);  // name "trex:0"
};
// server/engines/trexstl.h
EngineCapabilities trexStlCapabilities();
QList<ValidationIssue> validateForTrexStl(const OstProto::StreamConfigList &);
QByteArray trexStlProfile(const OstProto::StreamConfigList &, const QList<QByteArray> &frames);
class TrexStlBackend : public TrafficBackend { /* prepare writes the profile, start runs ost_trex_run.py */ };
std::optional<BackendStats> parseTrexStats(const QByteArray &stdoutJson, QString *error);
```
- **Correspondencia** (en `ENGINE_ADAPTERS.md`):
  - paquetes → `STLTXSingleBurst`, ráfagas → `STLTXMultiBurst`, continuo → `STLTXCont`, siguiente stream → `next` con `self_start=False`;
  - incremento, decremento, aleatorio y lista → `STLVmFlowVar` (`value_list`) más `STLVmWrMaskFlowVar`; longitud variable → `STLVmTrimPktSize`.
  - IMIX simple → tres streams con su peso; `repeat`, secuencia y T-Tag → `unsupported_feature` (TRex tiene sus propias estadísticas de flujo).
- **El perfil solo lleva** números, nombres de enum fijos y los bytes en `bytes.fromhex("...")`, nunca texto del usuario. `ost_trex_run.py` usa el cliente Python de la instalación de TRex, que pone el laboratorio, y escribe una línea JSON con las estadísticas cada segundo y otra al acabar.

- [x] **Paso 1: tests que fallan:**
  - **`tst_externaljob`**, con `fakeengine`:
    - `okJobCompletes`;
    - `errorExitFails`, con el stderr;
    - `timeoutFailsJob`: un motor colgado acaba en `Failed` pasado el plazo y el proceso ya no existe;
    - `cancelEndsCancelled`;
    - `outputIsBounded`;
    - `crashFails`;
    - `noShell`: un argumento con `;` y `$(...)` llega literal.
  - **`tst_trexstl`:**
    - `profileMatchesReference_data`: perfiles de referencia regenerables con `OST_TREX_WRITE_REFERENCES=1`;
    - `profileHasNoUserText`: un nombre de stream con comillas y saltos de línea no aparece en el perfil;
    - `unsupportedFeaturesFlagged`;
    - `parseStats_data`, con JSON válido, truncado y con tipos erróneos;
    - `profileCompiles`: `python -I -m py_compile` sobre el perfil y sobre `ost_trex_run.py` con un `trex_stl_lib` falso, o `QSKIP` si no hay Python (no cuenta como pasado);
    - `enginePortRunsFakeEngine`: un `EnginePort` con `TrexStlBackend` y `fakeengine` como Python; un stream de 100 paquetes se aplica, arranca y acaba en `Completed`, y las estadísticas del puerto dan los 100 paquetes del JSON falso.
- [x] **Paso 2:** ver que fallan.
- [x] **Paso 3:** implementar.
- [x] **Paso 4:** ctest en las cinco configuraciones.
- [x] **Paso 5:** commit `feat: supervised external engine jobs and a TRex STL adapter tested against a fake engine`.

---

### Tarea OST-407b: adaptador TRex ASTF (ENG-004)

> El diseño final está en el brief `docs/ai/implementation-briefs/OST-407b-trex-astf.md`: el perfil es un archivo de datos y no un programa de Python, y los nombres de los tests son los del brief.

**Archivos:** crear `server/engines/trexastf.{h,cpp}`, `tests/tst_trexastf.cpp` y referencias en `tests/data/trex/`. Modificar `server/engines/trex/ost_trex_run.py` (modo ASTF) y `ENGINE_ADAPTERS.md`.

**Alcance:** el adaptador (perfil, validación, estadísticas y proceso) probado con el motor falso. ASTF no son streams, así que no entra por el RPC de streams de hoy: un cliente lo podrá lanzar con la API de trabajos de AUT-005 (Fase 4), y hasta entonces no hay sección `astf` en el escenario. `ENGINE_ADAPTERS.md` lo dice.

**Interfaces:**
```cpp
struct AstfProfile { QString clientNet, serverNet;        // CIDR, validated
                     double connectionsPerSec; double durationSec;
                     quint32 requestBytes, responseBytes; quint16 serverPort; };
QList<ValidationIssue> validateAstf(const AstfProfile &);
QByteArray trexAstfProfile(const AstfProfile &);          // ASTFProfile, ASTFIPGen, ASTFProgram
struct AstfStats { quint64 established, attempted, errors; double cps; };
std::optional<AstfStats> parseAstfStats(const QByteArray &json, QString *error);
```

- [x] **Paso 1: tests que fallan:**
  - `profileMatchesReference`;
  - `rejectsBadCidrAndZeroCps_data`;
  - `parseStats_data`;
  - `errorStatesReported`: el motor falso con conexiones fallidas da un error que dice cuántas;
  - `cleanupAfterCancel`.
- [x] **Paso 2:** ver que fallan.
- [x] **Paso 3:** implementar.
- [x] **Paso 4:** ctest en las cinco configuraciones.
- [x] **Paso 5:** commit `feat: TRex ASTF adapter for stateful client and server profiles`.

---

### Tarea OST-407c: adaptador MoonGen (ENG-005)

> El diseño final está en el brief `docs/ai/implementation-briefs/OST-407c-moongen.md`: un solo worker en modo secuencial, sin duración ni puerto de recepción, y los nombres de los tests son los del brief. Los procesos hijos (`cancelStopsMasterAndWorkers`) van en OST-408: los workers de MoonGen son hilos.

**Archivos:** crear `server/engines/moongen.{h,cpp}`, `server/engines/moongen/ost_moongen.lua.in` (plantilla), `tests/tst_moongen.cpp` y referencias en `tests/data/moongen/`. Modificar `server/settings.h` (`Engines/MoonGen/Path`, `Engines/MoonGen/Ports`), `server/portmanager.cpp` (un `EnginePort` de OST-407a por puerto de `Engines/MoonGen/Ports`, solo si `Engines/MoonGen/Path` está puesto) y `ENGINE_ADAPTERS.md`.

**Interfaces:**
```cpp
EngineCapabilities moonGenCapabilities();
QList<ValidationIssue> validateForMoonGen(const OstProto::StreamConfigList &);
// Fills the template: only numbers and hex bytes; a value outside its range is an error
std::optional<QByteArray> moonGenScript(const OstProto::StreamConfigList &,
                                        const QList<QByteArray> &frames, QString *error);
ExternalJobSpec moonGenRunSpec(const QString &moonGenPath, const QString &scriptPath,
                               int txPort, int rxPort, double durationSec);
std::optional<BackendStats> parseMoonGenStats(const QByteArray &stdoutLines, QString *error);
// one "OSTSTATS {json}" line per second
class MoonGenBackend : public TrafficBackend { /* prepare writes the script, start runs MoonGen */ };
```
- El master lanza un worker por stream y para todo al acabar la duración, o al cancelar.
- La validación del script comprueba la plantilla y sus parámetros. `luajit -bl` en el laboratorio, no aquí.

- [x] **Paso 1: tests que fallan:**
  - `scriptMatchesReference`;
  - `scriptHasOnlyTemplateAndNumbers`: ninguna línea fuera de la plantilla;
  - `rejectsOutOfRange_data`;
  - `parseStats_data`;
  - `cancelStopsMasterAndWorkers` (motor falso con hijos).
- [x] **Paso 2:** ver que fallan.
- [x] **Paso 3:** implementar.
- [x] **Paso 4:** ctest en las cinco configuraciones.
- [x] **Paso 5:** commit `feat: MoonGen adapter with a generated Lua script and a fake engine`.

---

### Tarea OST-408: descubrimiento del agente, inventario de NIC y supervisión de trabajos (ENG-009, AGT-001, AGT-002)

> El diseño final está en el brief `docs/ai/implementation-briefs/OST-408-agente-nic-trabajos.md`, con sus firmas y los nombres de sus tests. Si drone muere, el script de TRex no muere con él: para el tráfico, que lo envía el servidor, y acaba en 8 s. El inventario del loopback por la CLI (paso 4) va en la comprobación en vivo del cierre.

**Archivos:**
- Crear `server/nicinventory.{h,cpp}`, `tests/tst_nicinventory.cpp`, `tests/data/sysfs/` (árboles falsos) y `server/jobstore.{h,cpp}`.
- Modificar:
  - `server/externaljob.cpp`, árbol de procesos:
    - **Windows:** un Job Object con `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE` por trabajo. El proceso nace ya dentro, con `PROC_THREAD_ATTRIBUTE_JOB_LIST` puesto en `QProcess::setCreateProcessArgumentsModifier()`: un `STARTUPINFOEXW` del `ExternalJob` (tiene que durar más que el modificador) que copia el `STARTUPINFOW` de Qt, con `EXTENDED_STARTUPINFO_PRESENT`. Así ningún nieto se escapa antes de la asignación. `cancel()` cierra el trabajo con `TerminateJobObject`.
    - **Linux:** `QProcess::UnixProcessFlag::CreateNewSession` (Qt 6.7) y, en `setChildProcessModifier()`, `prctl(PR_SET_PDEATHSIG, SIGKILL)` seguido de `if (getppid() != <pid de drone>) _exit(127)`, por si drone murió antes del `prctl`. `cancel()` mata el grupo (`kill(-pid, SIGTERM)` y `SIGKILL` a los 3 s).
    - **Límite de Linux, documentado:** si drone muere, muere el proceso del motor, pero un nieto suyo no (`PR_SET_PDEATHSIG` no se hereda). Los motores reales corren en un solo proceso;
  - `server/myservice.cpp`: `agent_json` en `getCapabilities` con la lista vacía, con motores, versión de drone, sistema y puertos excluidos con su motivo;
  - `server/portmanager.cpp` (anota los puertos excluidos o que no se pueden usar, con el motivo);
  - `server/drone_main.cpp` (recupera los trabajos al arrancar);
  - `cli/clicommands.cpp`: `agents --drone ...`;
  - `tests/tst_externaljob.cpp`, `tests/tst_cli.cpp` y `docs/next/ARCHITECTURE.md`.

**Interfaces:**
```cpp
// server/nicinventory.h
struct NicInfo { QString vendorId, deviceId, driver, driverVersion, firmware, busInfo;
                 double speedMbps = 0; int mtu = 0, txQueues = 0, rxQueues = 0, numaNode = -1;
                 QStringList offloads; QString unsupportedReason; QJsonObject toJson() const; };
NicInfo linuxNicInfo(const QString &sysfsNetRoot, const QString &ifName);  // pure: files only
NicInfo platformNicInfo(const OstProto::Port &);  // Linux: sysfs + ETHTOOL_GDRVINFO; Windows: GetIfEntry2; unknown left empty
// server/jobstore.h: one JSON per job, written with QSaveFile
class JobStore {
public:
    explicit JobStore(const QString &dir);
    void save(const QString &jobId, JobState, const QString &program, qint64 pid);
    QStringList recoverAfterRestart();  // Running or Stopping become Failed "agent restarted"
};
```

- [x] **Paso 1: tests que fallan:**
  - **`tst_nicinventory`:**
    - `sysfsFull`: vendor, device, driver, colas, NUMA y velocidad;
    - `sysfsVirtualNoDevice`: `vendorId` vacío y sin error;
    - `sysfsGarbageValues_data`;
    - `symlinkLoopSafe`.
  - **`tst_externaljob`:**
    - `cancelKillsProcessTree`: el motor falso lanza un nieto que escribe su pid; tras `cancel()` ninguno de los dos vive;
    - `supervisorDeathKillsChildren`: el test lanza un proceso supervisor aparte (`fakeengine --supervise`, con un `ExternalJob`) y lo mata. En Windows mueren el motor y el nieto; en Linux, el motor (el nieto, por el límite documentado, lo mata el test al acabar);
    - `watchdogKillsHang`;
    - `jobStoreRecoversRunningAsFailed`;
    - `jobStoreAtomicWrite`.
  - **`tst_cli`:** `agentsListsEnginesAndExcludedPorts`.
- [x] **Paso 2:** ver que fallan.
- [x] **Paso 3:** implementar.
- [x] **Paso 4:** ctest en las cinco configuraciones; en Windows, el inventario del loopback por la CLI (solo lectura).
- [x] **Paso 5:** commit `feat: agent capability discovery, NIC inventory and supervised engine jobs`.

---

### Cierre (Opus)

- [ ] `tst_txbench -median 7` frente a OST-400; las diferencias al informe.
- [ ] **Con tu aprobación:** `run-txbench.ps1` con el drone final y los cuatro escenarios, contra los datos de OST-400.
- [ ] `docs/next/FINDINGS-1.3.0.md`, `ARCHITECTURE.md`, `README.md` y `CLAUDE.md` al día; este plan con sus casillas marcadas.
- [ ] **Con tu aprobación:** push de la rama y PR de la fase.

## Comandos de verificación

**Windows:**
```powershell
& 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\Tools\Launch-VsDevShell.ps1' -Arch amd64 -HostArch amd64 -SkipAutomaticLocation
$env:PATH = "C:\Qt\6.12.1\msvc2022_64\bin;$env:USERPROFILE\.cargo\bin;$env:PATH"; $env:CARGO_TARGET_DIR = 'out/cargo/windows'
cmake --preset msvc-release; cmake --build --preset msvc-release; ctest --preset msvc-release
cmake --preset msvc-debug;   cmake --build --preset msvc-debug;   ctest --preset msvc-debug
out/build/msvc-release/tst_txbench.exe -median 7
```

**WSL** (`VCPKG_ROOT=$HOME/vcpkg`, `CARGO_TARGET_DIR=out/cargo/linux`):
```bash
for p in linux-release linux-clang-release linux-asan; do
  cmake --preset $p && cmake --build --preset $p && ctest --preset $p || break
done
```

Al final de la fase: 60 tests en verde (45 y 15 nuevos) en las cinco configuraciones, `tst_compatfixtures` sin regenerar los fixtures viejos, y la CI de Windows y Linux en verde tras el push aprobado.

## Aprobaciones que necesito de ti

1. **El plan**, con sus decisiones de alcance:
   - OST-404, OST-406 y OST-407 se parten en subtareas;
   - GEN-002 es el informe del horario de hoy, sin algoritmos nuevos;
   - lo nuevo de generación no se edita en la GUI hasta GUI-001 (Fase 4): el editor avisa y no lo pisa;
   - las capas de tasa y la tasa conseguida van en el informe de la CLI; el panel en vivo es ANA-011 (Fase 4);
   - escenarios solo en JSON (YAML sería una dependencia);
   - TRex se usa por perfiles generados y su propio cliente Python en el laboratorio, sin ZeroMQ en C++;
   - TRex STL y MoonGen se ven como puertos de drone (`EnginePort`, configurados en `drone.ini`), así que la GUI y la CLI los usan con el RPC de streams de hoy; ASTF queda en adaptador hasta la API de trabajos de la Fase 4;
   - el RPC del manifiesto entra ya en OST-402, con el bit 1 de `rpc_features`;
   - ENG-006, ENG-007 y ENG-008 siguen en el Laboratorio.
2. **OST-400:** compilar `7132b35` en `out/base-7132b35/` (con descargas de vcpkg solo si las pide, y te pregunto antes), y cada medida en vivo en el loopback.
3. **El ADR-0005** (OST-402).
4. **Los briefs de riesgo alto:** OST-402, 403, 404b, 405, 406a, 406b, 407a y 408. Te los enseño antes de pasarlos al implementer.
5. **Las comprobaciones en vivo en el loopback:** OST-403, OST-405, OST-406a y el cierre.
6. **Push y PR** al final.

## Riesgos

| Riesgo | Prob. | Mitigación |
|---|---|---|
| `7132b35` no compila hoy (Qt 6.8.3, vcpkg de otra época) | Media | Su preset y su manifiesto, tal cual; si no hay manera, BLOCKED con el error, y la línea base se queda con los `QBENCHMARK` y la medida del build actual |
| Los benchmarks varían mucho en un PC de escritorio | Alta | Mediana de 7, sin otras cargas, con el margen del 10 % y los datos brutos |
| La secuencia por paquete ralentiza el TX en Windows con NIC real (sin cola de envío) | Media | Es opcional y viene desactivada; se mide en OST-709 |
| `fillMessage()` cambia con valores de enum nuevos y rompe los fixtures | Alta | `compatEnumValuesAfterFixtures()` en OST-404b, antes de tocar los enums |
| Un drone 1.3.0 recibe un modo nuevo y envía otra cosa | Media | Validación por manifiesto en la CLI y en Apply; el test `legacyAgentRejectsNewFeatures` |
| La GUI pisa al guardar lo que no sabe mostrar | Media | El editor no se abre para esos streams; se avisa |
| Los perfiles de TRex o los scripts de MoonGen no corren en el motor real | Alta | Se documenta como no validado hasta OST-702…704; perfiles de referencia y `py_compile` |
| Matar el árbol de procesos falla en algún caso (`PROC_THREAD_ATTRIBUTE_JOB_LIST` en un Windows sin él, un nieto en Linux tras morir drone) | Media | Tests de árbol en las dos plataformas; el límite de Linux, documentado; el registro de trabajos marca como fallidos los que corrían al arrancar |
| Tramas con firma falsa llenan la memoria de drone con GUID | Media | Tope `kMaxSeqGuids` y test `guidCapBoundsMemory` (OST-406a); histograma disperso (OST-406b) |
| `json_util` de protobuf 36.2 no viene en el port de vcpkg | Baja | Lo comprueba el scout de OST-404a; si falta, serializar los streams con `QJsonObject` a mano, solo los campos usados |
| OST-406a, el bloqueo del recuento RX, frena la captura | Baja | El bloqueo corto que ya usa `updateRxStreamStats()`; medida en vivo |

## Complejidad

**Alta.** Estimación, con la revisión de Opus:
- OST-400: 2-3 días, más el build de `7132b35`;
- OST-401: 3-4 días;
- OST-402: 3-4 días con el ADR;
- OST-403: 3-4 días;
- OST-404a, b y c: 3, 4-5 y 1 días;
- OST-405: 3 días;
- OST-406a y b: 3 y 4 días;
- OST-407a, b y c: 5, 2 y 3 días;
- OST-408: 4-5 días.

Total: **8-10 semanas**.

## Aceptación

- [ ] OST-400 a OST-408 (con sus subtareas) commiteadas en `JeshuF/next-fase3-a8861c`, cada una con su brief, su informe, el PASS de Opus y su entrada en el log.
- [ ] `TX_BASELINE_REPORT.md` con los datos de `7132b35` y de este build, y el control de regresión del cierre.
- [ ] `ostinato-cli` importa, exporta, valida y ejecuta con JSON y códigos de salida, y está en la distribución.
- [ ] Manifiesto en `getCapabilities` y validación antes de tocar el puerto, sin degradar en silencio con un drone 1.3.0.
- [ ] Intentos, envíos y fallos; secuencia, pérdida, duplicados, reordenamiento, percentiles e IPDV, con definiciones en `ARCHITECTURE.md`.
- [ ] F-08, F-11 y F-12 en `fixed`; las citas de F-09, F-10 y F-13, corregidas.
- [ ] Adaptadores TRex STL, TRex ASTF y MoonGen con simuladores, y `ENGINE_ADAPTERS.md` con lo que queda para el laboratorio.
- [ ] Las cinco configuraciones en verde, sin avisos nuevos ni errores de ASan o UBSan; `tst_compatfixtures` sin regenerar.
- [ ] Ningún dato personal en los commits; push y PR solo con tu aprobación.

## Fuera de alcance

- Edición en la GUI de las listas de longitudes, los modificadores nuevos, la semilla y la secuencia (GUI-001, OST-530).
- Leases de puertos y `Reserving` (AUT-005), REST, WebSocket, SDK de Python y panel en vivo (Fase 4).
- Pérdida multicast (ANA-010), latencia one-way entre equipos (ANA-005), xstats (ANA-008) y salud del agente (ANA-009).
- Ejecutar TRex, MoonGen, DPDK o AF_XDP; Pktgen-DPDK (Laboratorio).
- Lanzar ASTF desde un cliente: necesita la API de trabajos de AUT-005 (Fase 4).
- F-13 (copias de `frameValue`) y F-14 (`findReplace` en combos): solo se corrigen sus citas, salvo que OST-400 muestre que F-13 pesa.
