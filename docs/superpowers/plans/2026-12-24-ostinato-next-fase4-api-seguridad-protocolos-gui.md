# Fase 4 de Ostinato Next: API, seguridad, protocolos y GUI — plan de implementación

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking. En este repo el ciclo es el de `CLAUDE.md` ("AI workflow"): scout Haiku → brief → aprobación → implementer Sonnet con TDD → revisión de Opus → commit y log.

**Goal:** Ostinato se puede manejar por una API con permisos y registro de lo que pasa, drone deja de fiarse de quien le habla (reservas, topes, destinos permitidos), hay un contrato para añadir protocolos sin tocar el núcleo y doce familias de protocolos hechas con él, y la GUI edita todo lo que el modelo sabe hacer, recupera el trabajo tras un corte y saca informes.

**Architecture:**
- **La seguridad vive en drone, no en el Controller.** Las reservas de puertos, los topes y la lista de destinos los comprueba drone, porque la GUI y la CLI le hablan sin pasar por el Controller. Todo es optativo: sin configurarlo, drone hace lo de hoy.
- **El Controller es un programa aparte y optativo** (`ostinato-controller`). Es un cliente más de los drones: da REST y WebSocket, guarda usuarios, agentes y trabajos en SQLite, y nunca construye ni envía paquetes. Ejecuta escenarios con el mismo código que `ostinato-cli`, sacado a una biblioteca.
- **Un protocolo nuevo es una tabla de campos y un mensaje de protobuf.** De la tabla salen los bytes, la lectura, la validación y el formulario. Los 30 protocolos de hoy no se tocan.
- **La GUI sigue siendo la de hoy** (Qt Widgets, un cliente de drone). No depende del Controller.

**Tech Stack:** C++20, Qt 6.12.1 (Core, Gui, Widgets, Network, Test, **Sql** —ya instalado—, y si se aprueba D3, **HttpServer** y **WebSockets**), SQLite de Qt, protobuf 36.2, Python 3.10+ solo con su biblioteca estándar (SDK), Qt Test + CTest, MSVC 14.51, GCC 13 y Clang 18.

**Spec:**
- **Plan maestro de la sesión** (`revisa-todo-el-c-digo-structured-milner.md`, fuera del repo): tabla "Fase 4" (`:323-334`), "Protocolos" (`:417-448`), E42 y G35.
- **Plan maestro v1.8** (Word del kit, fuera del repo): §7, §14, §17.1, §25, §27.4 a §27.8, §29.5, §29.6, §30.1, §30.2, §31.2 a §31.4 y §32.2.
- **Del repo:** `docs/next/SECURITY_MODEL.md`, `FINDINGS-1.3.0.md`, `ENGINE_ADAPTERS.md`, `SCENARIO_FORMAT.md` y ADR-0003 a 0005.

---

## Decisiones que te tocan a ti

Con un "apruebo" vale mi recomendación en todas. Si alguna no te convence, basta con su número.

| Nº | Decisión | Mi recomendación | La alternativa y su precio |
|---|---|---|---|
| **D1** | **Cómo se parte la fase** | Cinco entregas, cada una con su rama y su PR: **4A** arreglos y drone seguro → **4B** Controller y API → **4C** contrato y protocolos (crear paquetes) → **4D** GUI e informes → **4E** emulación (DHCP, BFD, OSPF/BGP, IGMP/MLD). Se puede parar después de cualquiera | Si lo que más te urge es la GUI, 4D puede ir después de 4A: solo pierde el formulario automático de los protocolos nuevos, que llegaría con 4C |
| **D2** | **Controller y SQLite** (ADR-0006) | Sí: programa aparte, optativo, que escucha solo en `127.0.0.1` si no se dice otra cosa. SQLite viene con el Qt que ya tienes | Poner la API dentro de drone: menos piezas, pero mete un servidor web en el programa que suele correr con más permisos. O no hacer 4B |
| **D3** | **Dependencias nuevas** | Solo dos módulos oficiales de Qt 6.12.1: **Qt HTTP Server** y **Qt WebSockets** (572 KB en Windows, 225 KB en Linux; GPLv3, como Ostinato). Hay que descargarlos en tu PC, en WSL y en la CI, con el SHA-256 fijado. Qt avisa de que ese servidor no está endurecido para Internet: por eso el `127.0.0.1` por defecto, y para salir de la red local, un proxy delante | Un servidor HTTP propio: sin descargas, pero es escribir y mantener un analizador de entrada hostil. Para el SDK, los informes PDF y las gráficas no hace falta nada nuevo |
| **D4** | **Quién entra en la API** | Claves al azar con un papel (`viewer`, `operator`, `admin`), creadas en la línea de órdenes, con caducidad y anulables. Se guarda solo su huella. Fuera de `127.0.0.1`, TLS obligatorio | Usuarios con contraseña, OAuth/JWT o certificados de cliente (los nombra el Word): más código y más que administrar, para una herramienta de laboratorio |
| **D5** | **Topes por defecto** (SEC-001 y SEC-002) | En drone, **apagados**: tu GUI de siempre no cambia. En los trabajos de la API, **encendidos**: 1 Gbit/s por puerto y 1 hora por trabajo; un `admin` puede saltárselos y queda anotado | Encendidos también en drone: más seguro, pero sesiones que hoy funcionan darían error |
| **D6** | **Tasas del modo Interleaved** (hoy se desvían hasta un 43 %, como en la 1.3.0) | Una **opción por puerto**, "tasas exactas", apagada por defecto; la GUI avisa cuando la desviación pasa del 1 %. Con ella el error queda en el 1 % como mucho, a cambio de más memoria | (a) Dejarlo como está, que ya se ve en `schedule`. (b) Corregirlo siempre: cambia el tráfico de sesiones ya guardadas |
| **D7** | **Contrato de protocolos** (ADR-0007) | Protocolos compilados con el programa y descritos por una tabla, con formulario automático. Los que ya existen no se migran | Cargar DLL de terceros: más abierto, pero ejecuta código ajeno dentro de drone |
| **D8** | **Qué protocolos van primero** | El orden del plan maestro: LLDP, extensiones IPv6, MPLS, VXLAN, Geneve, GTP-U, SCTP/PPP/PPPoE, DHCP/DNS | Si usas unos y otros no, dímelo: cada uno es independiente y se puede quitar o adelantar |
| **D9** | **OSPF y BGP con FRR** (necesita `sudo` en WSL) | Decidirlo al llegar a 4E, no ahora. Hasta ahí se hace todo con un FRR falso. Te pediré entonces instalar `frr` en WSL con tu `sudo` | Dejarlo fuera de la fase. Es la tarea más cara y la única solo de Linux |
| **D10** | **Fallos ya conocidos** | Corregirlos todos al principio (OST-500a y OST-500b). Los de drone importan: un cliente puede tumbarlo o dejarlo colgado con un solo mensaje | Dejar fuera los de la GUI, que solo molestan |

**Lo que recorto y conviene que sepas:** no hay emulación de DHCPv6 (sí crear sus paquetes), ni planificador con cola de trabajos, ni publicación del SDK en PyPI, ni reglas de color en el visor de capturas, ni almacén de claves del sistema para el token de la GUI (en Linux pide otra dependencia), ni importación de los protocolos nuevos desde una captura con sus campos (se siguen importando como bytes, igual que hoy).

---

## Contexto (scouts y Opus, 2026-12-24, base `f963b9a`)

### Lo que el plan maestro daba por hecho y ha cambiado

| Decía | En el código |
|---|---|
| 18 divisiones por un recuento sin proteger en ARP, IPv4, IPv6 y MAC | Confirmado: `common/arp.cpp:281, 286, 328, 337, 390, 395, 437, 446`, `common/ip4.cpp:421, 428, 475, 482`, `common/ip6.cpp:331, 395`, `common/mac.cpp:120, 125, 174, 179`. **Faltaban IGMP y MLD**, que pasan `group_count()` a `common/iputils.h:51, 58, 96`. La GUI no deja poner 0; una sesión o una RPC, sí, y drone cae |
| Ráfagas de 0 paquetes con una tasa muy baja | No dividen entre cero. El problema es otro: en Interleaved, el paso es el hueco más corto y la vuelta el más largo (hasta 1e18 ns, `server/packetlistcount.h:239-292`), y el bucle (`:162-201`) da todos los pasos aunque no añada ningún paquete, así que el tope de memoria no lo para. Drone se queda en él con el cerrojo del puerto cogido |
| `processPortConfigList()` usa un id sin comprobar | Confirmado (`client/portgroup.cpp:692-694`), y lo mismo en `:1357-1359` y `:2349-2351` |
| `tst_userscript` depende del reloj del sistema | Es el test, no el producto: la fila usa `Date.now()` (`tests/tst_userscript.cpp:935-936`), y el límite del motor es monótono (`common/userscript.cpp:94`) |
| La GUI no limita el saludo TLS | Confirmado: `establish()` no arranca ningún temporizador (`rpc/pbrpcchannel.cpp:221-242`); drone sí tiene 10 s (`rpc/rpctls.h:63`) |
| Los temas `material-*` cortan los títulos de las estadísticas | El tema pone las cabeceras en mayúsculas y con 16 px a cada lado (`client/themes/material-*.qss:1199-1204`), y las columnas se ajustan con `resizeColumnsToContents()` (`client/streamstatswindow.cpp:53`). Que esa sea la causa es una hipótesis: el test la confirma antes de tocar nada |
| Un protocolo nuevo no afecta a los fixtures | **Sí afecta:** `compatStreams()` recorre todos los valores de `Protocol::k` (`tests/compatfixtures.h:292-302`), y uno nuevo cambia los bytes esperados. Hay que congelar la lista de la 1.3.0 |

**Uno más, visto al revisar el plan:** las máscaras de prefijo de `common/iputils.h`. La de IPv4 (`:42`) es un desplazamiento no definido con prefijo 0, 31 y 32, y con 32 sale 0 en x86. La de IPv6 (`:104-107`), que usa MLD, solo acierta con 32, 64, 96 y 128: con `/120` las direcciones al azar se salen de la subred. `server/device.cpp:99` tiene el mismo desplazamiento con prefijo 0.

### Lo que falta hoy, visto para este plan

- **Drone no sabe quién le llama.** Todas las conexiones comparten un `MyService` cuyos métodos no reciben la conexión (`rpc/rpcconn.cpp:657`, `server/myservice.h:53-130`). El `PbRpcController` sí es uno por llamada, y ahí cabe.
- **`user_name` es un letrero, no una reserva:** se guarda y nadie lo comprueba (`server/abstractport.cpp:133-135`). La GUI avisa con él (`client/portgroup.cpp:730-740`).
- **Sin límite de dispositivos emulados:** `enumerateDevices()` crea `producto de las VLAN × device_count` objetos (`server/devicemanager.cpp:460-540`), con números que da el cliente y un producto en `int`.
- **Sin topes** de tasa, paquetes ni duración. El sitio es `MyService::startTransmit()`, antes de `prepare()` (`server/myservice.cpp:594-597`). Los bytes de cada trama pasan por `appendToPacketList()` (`server/abstractport.cpp:415, 706`); los motores externos no la usan.
- **Sin registro:** un drone Release sin `-d` tira `qDebug` y `qWarning` (`server/drone_main.cpp:104-107`); solo queda stderr. No hay pausa tras un token erróneo.
- **La lógica de `run`** está en el espacio anónimo de `cli/clicommands.cpp` (`:54-1512`): comprobar, montar, transmitir e informar. `DroneClient` bloquea con un bucle de eventos propio (`cli/droneclient.cpp:61`), así que en un servidor cada trabajo necesita su hilo.
- **Un protocolo toca hoy unos 12 sitios** (GRE: `.proto`, `.h`, `.cpp`, `.ui`, `config.h`, `config.cpp`, `pdml.*`, `protocolmanager.cpp:116`, `protocolwidgetfactory.cpp:129`, `pdmlreader.cpp:66`, `common/CMakeLists.txt`). No hay lectura de bytes a campos (solo por PDML), ni formulario genérico, ni comprobación de tamaño de lo que devuelve un protocolo.
- **Grafo de vecinos:** un id 0 borra la arista (`common/protocolmanager.cpp:175-191`), y Hop-by-Hop de IPv6 **es** el 0. El checksum L4 ya usa la IP más cercana hacia atrás (`common/abstractprotocol.cpp:974-1014`), que es lo que un túnel necesita.
- **Emulación:** ARP, NDP e ICMP. El filtro solo deja pasar `arp or icmp or icmp6` (`server/pcapport.cpp:606-611`), trata todo multicast como broadcast (`server/devicemanager.cpp:255-256`) y no tiene temporizadores ni tests propios.
- **GUI:** ningún test construye `StreamConfigDialog` (1499 líneas, `client/streamconfigdialog.cpp`); el diálogo se niega a abrir listas y repeticiones (`client/streamchecks.h:32-41`); `DumpView` no tiene accesibilidad; "View Capture" abre Wireshark (`client/portgroup.cpp:2188`); no hay autoguardado ni exportación de estadísticas.
- **Qt instalado:** `Qt6Sql` con `qsqlite` está en Windows y en WSL. `QPdfWriter` está en Qt Gui. Faltan HttpServer y WebSockets.
- **Tests:** 62 en ctest.

---

## Global Constraints

- Qt **6.12.1**, C++20, protobuf **36.2**. Dependencias nuevas: solo las de D3. El SDK de Python, solo con la biblioteca estándar.
- **`.proto`:** solo campos `optional` o `repeated` y valores de enum nuevos, con los números de la tabla de abajo. Cada campo o extensión nuevos van a `compatFieldsAfterFixtures()` o `compatRepeatedFieldsAfterFixtures()`. Los fixtures de `tests/compat/` no se regeneran; una RPC nueva solo **añade** los suyos.
- **Compatibilidad:** la GUI 1.3.0, un drone 1.3.0 y python-ostinato ven los marcos de hoy. Lo nuevo se envía solo a un drone que lo anuncia; si no, el cliente lo rechaza con un error que lo nombra.
- **Sin configurar nada**, drone no tiene topes de tasa ni de duración, ni lista de destinos, ni registro, y sin reservas acepta lo de hoy. **Tres límites sí valen siempre**, porque protegen al propio drone: 65 536 dispositivos y 4096 grupos por puerto (OST-500a), 64 conexiones, 32 por dirección (OST-507c), y la pausa tras un token erróneo si hay token. `SAFETY.md` los lista.
- **Cliente malicioso, desde el diseño.** En cada tarea con entrada externa, el brief responde a: qué memoria puede hacer reservar, qué respuesta se multiplica con ids repetidos, qué ruta o programa puede elegir, qué secreto puede acabar en un log o en un error, y qué cerrojo puede dejar cogido.
- **Secretos:** ningún token ni clave en logs, mensajes de error, URL, línea de órdenes, informes ni respuestas de la API. Los de los tests se generan en el test.
- **Archivos del usuario:** lo que se escribe se escribe entero en un temporal y se renombra (`QSaveFile`). Nada se borra ni se pisa sin que el usuario lo pida.
- **Ruta caliente del TX:** ninguna reserva de memoria ni cerrojo nuevo por paquete. `tst_txbench` no empeora más de un 10 % en la mediana sin explicarlo.
- **GUI:** contraste AA en los seis temas, todo manejable con teclado y con nombre accesible, `statsDock` sigue siendo un `QDockWidget` de abajo, y `kMainWindowLayoutVersion` sube si cambia un dock.
- **Pruebas en vivo:** solo en el loopback de Npcap (`PortList` limitado a él), drone en `127.0.0.1`, con tu aprobación justo antes de cada una. La GUI, por UI Automation.
- **No se anuncia lo que no hay:** crear paquetes no es emular un protocolo, y ningún informe dice "conforme con el RFC" (§27.4, §29.6).
- **Laboratorio** (OST-701 a 710): fuera. Aquí, código y simuladores.
- **Repositorio:** un commit por tarea, en inglés, sin atribución ni datos personales; `git add` con rutas explícitas; un comando git por llamada; cabecera GPL en los archivos nuevos; `docs/next/` en inglés, planes y briefs en español.
- **Antes de cada PASS:** ctest en `msvc-release`, `msvc-debug`, `linux-release`, `linux-clang-release` y `linux-asan` (esta con `--timeout 900 -j 2`).
- **Sin tu permiso cada vez, nada de** push, PR, merge, tag, release, descargas ni `sudo`.

## Números reservados por este plan

| Mensaje o enum | Nuevo | Tarea |
|---|---|---|
| `rpc_features` | bit 2 `kRpcFeatureLeases` | OST-505 |
| `OstService`, al final | `acquireLease(LeaseRequest) returns (LeaseReply)`, `releaseLease(LeaseRequest) returns (Ack)` | OST-505 |
| mensajes nuevos | `LeaseRequest { repeated PortId port_id = 1; optional string owner = 2; optional uint32 ttl_ms = 3; optional bytes lease_id = 4; optional bool take_away = 5; }`, `LeaseReply { optional bytes lease_id = 1; optional uint32 ttl_ms = 2; optional string error_code = 3; optional string notes = 4; }`; `Ack.error_code = 3` | OST-505 |
| `PortState` | `lease_owner = 4` (string), `lease_ttl_ms = 5` (uint32) | OST-505 |
| `OstService`, al final | `startEngineJob(EngineJobRequest) returns (Ack)`, `stopEngineJob(PortIdList) returns (Ack)`, `getEngineJob(PortIdList) returns (EngineJobStatus)` | OST-504b |
| mensajes nuevos | `EngineJobRequest { repeated PortId port_id = 1; optional string kind = 2; optional string profile_json = 3; }`, `EngineJobStatus { optional string status_json = 1; }` | OST-504b |
| `Port` | `exact_interleaved_rates = 13` (bool) | OST-500c |
| `StreamControl` | `rate_unit = 11`; enum `RateUnit { e_ru_native = 0; e_ru_bits_per_sec = 1; }` | OST-530a |
| `Protocol::k` | LLDP 210, PPPoE 211, PPP 212, MPLS 213; IPv6 Hop-by-Hop 310, Routing 311, Fragment 312, Destination Options 313; SCTP 410, VXLAN 411, Geneve 412, GTP-U 413; DHCPv4 420, DHCPv6 421, DNS 422, BFD 423 | OST-511 a 518c y 520 |
| `MacEmulation`; `Ip4Emulation` e `Ip6Emulation` | `unique_per_vlan = 11` (bool); `subnet_count = 11` (uint32), `subnet_step = 12` (el tipo de la dirección) | OST-519 |
| extensiones de `DeviceGroup` | `multicast_host = 3002`, `bfd = 3003`, `dhcp4 = 3004`, `routing = 3005` | OST-522, 520, 518b, 521 |
| extensiones de `Protocol` | `499`, reservado para el protocolo de ejemplo de los tests; nunca entra en el enum | OST-510b |

## Review Focus

Lo que un usuario se encontraría y ningún test cubriría sin este plan. Cada punto tiene su test en la tarea dueña:
1. **Una reserva que caduca justo mientras otro mensaje arranca el envío:** nunca queda tráfico sin dueño. Test `expiryDuringStartLeavesNoTraffic` (OST-505).
2. **El Controller muere, o se corta la red, con un trabajo en marcha:** drone para solo al caducar la reserva, y al volver el Controller el trabajo sale como `lost`, no como `running` para siempre. Tests `controllerDeathStopsTraffic` y `restartMarksRunningJobsLost` (OST-504a).
3. **Un mensaje absurdo a drone** (recuento 0, tasa de 1e-9, 4000 millones de dispositivos): se rechaza en milisegundos con un motivo, y el puerto sigue sirviendo. Tests de OST-500a.
4. **Drone se reinicia mientras el usuario edita sin haber aplicado:** sus cambios siguen ahí y se le pregunta. Test `reconnectKeepsUnappliedChanges` (OST-532).
5. **Una sesión con un protocolo nuevo contra un drone que no lo conoce:** se rechaza antes de tocar el puerto con el nombre del protocolo, sin caída ni tráfico distinto. Test `agentWithoutProtocolRefuses` (OST-510b).

## Patrones a imitar

| Categoría | Fuente | Patrón |
|---|---|---|
| Función negociada con drone | `rpc/rpcframe.h:73-80`, `client/portgroup.cpp:625-634` | un bit nuevo; el cliente llama solo si se concede |
| Manifiesto y rechazo previo | `common/enginecapabilities.h:79-85` | `features` con un `true` nuevo; `refusedStreams()` antes de tocar el puerto |
| Ajustes de drone | `server/settings.h:36-63`, `server/drone.cpp:78-150` | clave por grupo; un valor no válido hace fallar el arranque, con el motivo en stderr |
| Programa externo | `server/externaljob.h:31-65`, `server/engines/scriptbackend.h:40-104` | sin shell; la ruta solo de `drone.ini`; plantilla con valores validados; un falso para los tests |
| Drone falso | `tests/fakedrone.h:42-395` | mandos por atributo y contadores de lo recibido |
| Órdenes con JSON y códigos de salida | `cli/clicommands.h:27-41` | un documento en stdout, `error.code` estable |
| Lista de campos posteriores a los fixtures | `tests/compatfixtures.h:69-107` | el test los deja sin poner |
| ADR | `docs/next/ADR-0005-traffic-backend.md` | contexto con evidencia, decisiones numeradas, alternativas, tests |
| Diálogos en cola | `TokenPromptQueue` de `client/` | un diálogo cada vez, Cancel por defecto |

## Estructura de archivos

```
docs/next/ADR-0006-controller.md        Controller, almacén, reservas y claves (OST-501)
docs/next/ADR-0007-protocol-plugins.md  contrato de protocolos (OST-510a)
docs/next/SAFETY.md                     topes, destinos, reservas y registro, para quien administra (OST-505, 507)
server/safetypolicy.{h,cpp}             topes y destinos: puro, sin pcap (OST-507a)
server/leasetable.{h,cpp}               reservas: puro, con reloj inyectable (OST-505)
common/auditlog.{h,cpp}                 registro encadenado por hash; lo usan drone y el Controller (OST-507b)
rpc/authpause.h                         pausa creciente por dirección (OST-507c)
runner/                                 biblioteca ostrunner: droneclient.* (de cli/) y scenariorunner.* (OST-502a)
controller/                             ostinato-controller: main, settings, store, apikeys, agentregistry,
                                        jobmanager, httpapi, jobevents, openapi.json (OST-502b a 506)
sdk/python/ostinato_next/               SDK de Python, sus tests y ejemplos (OST-506)
common/protocolplugin.{h,cpp}           descriptor, clase base, lectura y validación (OST-510b)
common/pluginconfigform.{h,cpp}         formulario automático, en ostprotogui (OST-510b)
common/protocols/<nombre>.{h,cpp,proto} un protocolo nuevo cada uno (OST-511 a 518, 520)
tests/data/protocols/<nombre>.json      sus vectores (OST-511 a 518, 520)
server/emulation/                       temporizadores, IGMP/MLD, BFD, DHCP y FRR (OST-518b, 520 a 522)
client/hexview.{h,cpp}                  vista hexadecimal accesible, sustituye a dumpview.* (OST-531a)
client/captureviewer.{h,cpp}            visor de capturas (OST-531b)
client/sessionrecovery.{h,cpp}          autoguardado y comparación al reconectar (OST-532)
common/runreport.{h,cpp}                informe → CSV, HTML y PDF (OST-534a)
client/dashboardwidget.{h,cpp}          gráficas en vivo, con QPainter (OST-534b)
```

---

## Entregas, orden y dependencias

```
4A  Paso 0 ─► 500a ─► 500b ─► 500c* ─► 501 (ADR) ─► 505 ─► 507a ─► 507b ─► 507c ─► cierre 4A
4B  502a ─► 502b ─► 503 ─► 504a ─► 504b ─► 505b ─► 506 ─► cierre 4B
4C  510a (ADR) ─► 510b ─► 511 ─► 512 ─► 513 ─► 514 ─► 515 ─► 516 ─► 517a ─► 517b ─► 518a ─► 518c ─► cierre 4C
4D  529 ─► 530a ─► 531a ─► 530b ─► 531b ─► 531c ─► 532 ─► 534a ─► 533a ─► 533b ─► 534b ─► 535 ─► cierre 4D
4E  519 ─► 522 ─► 520 ─► 518b ─► 521* ─► cierre 4E
(* solo si apruebas D6 y D9)
```

| Entrega | Rama | Necesita | Tamaño | Al acabar tienes |
|---|---|---|---|---|
| **4A** drone seguro | `JeshuF/next-fase4-dd22ba` (esta) | la Fase 3 | 8 tareas, medio | un drone que no se cae ni se cuelga por un mensaje, con reservas, topes, destinos y registro |
| **4B** Controller y API | `JeshuF/next-fase4b-controller` | 505 y 507b | 7 tareas, grande | la API, su descripción OpenAPI, el SDK de Python y TRex ASTF utilizable |
| **4C** protocolos | `JeshuF/next-fase4c-protocolos` | 4A | 12 tareas, grande | 15 cabeceras nuevas en la GUI, la CLI y drone |
| **4D** GUI e informes | `JeshuF/next-fase4d-gui` | 502a (533a, 535); 510b (530b) | 12 tareas, grande | el editor completo, visor de capturas, recuperación, informes, gráficas y benchmark |
| **4E** emulación | `JeshuF/next-fase4e-emulacion` | 510b | 5 tareas, grande | dispositivos con DHCP, BFD, IGMP/MLD y OSPF/BGP |

- Cada entrega sale de la anterior ya terminada en este mismo worktree, así que se puede seguir aunque su PR aún no esté fusionado. Al fusionarse, se trae `origin/main` con un merge y se vuelve a comprobar.
- **Un implementer cada vez**, así que las entregas van en serie. Si se elige 4D antes que 4B, OST-502a se adelanta a 4D.
- La Fase 3 (PR 6) y 4A (PR 7) ya están fusionadas en `main`.

| Tarea | Riesgo | Revisión de Opus, además de diff y salidas | Tu aprobación |
|---|---|---|---|
| OST-500a | alto | `qt-cpp-review` + `ecc:security-review` | con D10 |
| OST-500b | medio | `qt-cpp-review` + `qt-ui-design` | con D10 |
| OST-500c | medio | `qt-cpp-review` | D6; prueba en vivo |
| OST-501 | alto | `ecc:architecture-decision-records` + `ecc:security-review` | **el ADR-0006** |
| OST-505 | alto | `qt-cpp-review` + `ecc:security-review` | **el brief**; prueba en vivo |
| OST-507a | alto | `qt-cpp-review` + `ecc:security-review` | **el brief** |
| OST-507b, 507c | alto | `qt-cpp-review` + `ecc:security-review` | **los briefs** |
| OST-502a | medio | `qt-cpp-review` | — |
| OST-502b | **crítico** | `qt-cpp-review` + `ecc:security-review` | **el brief y la descarga de D3** |
| OST-503 | alto | `qt-cpp-review` + `ecc:security-review` | **el brief** |
| OST-504a | **crítico** | `qt-cpp-review` + `ecc:security-review` | **el brief**; prueba en vivo |
| OST-504b | alto | `qt-cpp-review` + `ecc:security-review` | **el brief** |
| OST-504c | alto | `qt-cpp-review` + `ecc:security-review` | **el brief** |
| OST-505b | alto | `qt-cpp-review` + `ecc:security-review` | **el brief** |
| OST-506 | medio | `ecc:python-review` | — |
| OST-510a | alto | `ecc:architecture-decision-records` | **el ADR-0007** |
| OST-510b | alto | `qt-cpp-review` + `ecc:security-review` + `qt-ui-design` | **el brief** |
| OST-511 a 518a y 518c | medio | `qt-cpp-review` + `ecc:security-review` (lectura) | — |
| OST-529 | bajo | `qt-cpp-review` | — |
| OST-530a, 530b, 531a, 534b | medio | `qt-cpp-review` + `qt-ui-design` + la app real | — |
| OST-531b, 531c, 534a | medio | lo anterior + `ecc:security-review` | — |
| OST-532 | alto | lo anterior | **el brief** (toca trabajo sin guardar) |
| OST-533a, 535 | medio | `qt-cpp-review` + `ecc:security-review` | prueba en vivo |
| OST-533b | medio | `qt-cpp-review` + `qt-ui-design` | — |
| OST-519, 520, 522, 518b | alto | `qt-cpp-review` + `ecc:security-review` | **el brief**; prueba en vivo |
| OST-521 | **crítico** | `qt-cpp-review` + `ecc:security-review` | **D9: brief, descarga y `sudo`** |

**Cada tarea sigue los mismos pasos**, y por eso abajo solo se escribe lo propio de cada una:
- [ ] scout de lo que toca → brief en `docs/ai/implementation-briefs/OST-NNN-<tema>.md` → tu aprobación si la tabla la pide;
- [ ] tests de la tarea escritos y **vistos fallar** por el motivo esperado;
- [ ] implementación mínima;
- [ ] ctest en las cinco configuraciones y `git diff --check`;
- [ ] revisión de Opus, documentos al día (`ARCHITECTURE.md`, `SECURITY_MODEL.md`, `README.md`, `CLAUDE.md` si cambia algo de lo que cuentan), commit y entrada en el log.

**Paso 0 (Opus):**
- [ ] Traer lo que haya cambiado en la Fase 3 (merge local de `JeshuF/next-fase3-a8861c` o de `origin/main`).
- [ ] Línea base: build y ctest 62/62 en las cinco configuraciones.

---

# Entrega 4A: arreglos y drone seguro

### OST-500a: un mensaje no puede tumbar ni colgar a drone

**Archivos:** `common/arp.cpp`, `common/ip4.cpp`, `common/ip6.cpp`, `common/mac.cpp`, `common/iputils.h`, `server/packetlistcount.h`, `server/abstractport.cpp`, `server/devicemanager.{h,cpp}`, `server/device.cpp`, `server/myservice.cpp`, `common/nativefileformat.cpp`. Tests: `tests/tst_generation.cpp`, `tests/tst_packetlistcount.cpp`, `tests/tst_myservice.cpp`, `tests/tst_devicemanager.cpp` (nuevo).

**Produce:**
```cpp
// common/abstractprotocol.h: index modulo a count that comes from a file or a peer; 0 counts as 1
inline int cycleIndex(int index, quint32 count);
// server/devicemanager.h
static constexpr quint64 kMaxDevicesPerPort = 65536;     // the sum of all its groups
static constexpr int kMaxDeviceGroupsPerPort = 4096;
bool addDeviceGroup(uint deviceGroupId, QString *error);
bool modifyDeviceGroup(const OstProto::DeviceGroup *deviceGroup, QString *error);
// common/iputils.h: any int is safe; out of range counts as the nearest end
quint32 inline ip4PrefixMask(int prefix);
UInt128 inline ip6PrefixMask(int prefix);
```

**Decisiones:**
- Un recuento 0 vale por 1, que es lo que ya hace `lcmCount()` (`common/abstractprotocol.cpp:1147-1149`): una sesión con 0 se abre y se envía, no se rechaza.
- En Interleaved, un stream que no va a añadir nada (ráfaga de 0, o longitud fija de 4 bytes o menos) queda fuera del horario. Con longitudes variables, el bucle lleva la cuenta **total** de pasos vacíos (no la de seguidos, que un stream lento pondría a cero) y para en `kMaxEmptySteps = 10'000'000` con un error del puerto.
- El tope de dispositivos es **del puerto**: `modifyDeviceGroup()` suma lo que piden los demás grupos y el producto del nuevo, en 64 bits con saturación, **antes** de borrar el grupo viejo. Cuenta lo pedido, no los que quedan tras quitar repetidos. `addDeviceGroup()` limita además el número de grupos, porque uno vacío también ocupa. Si pasa del tope o hay más de 4 etiquetas, el grupo se queda como estaba y el error vuelve en el `Ack`.
- **Las máscaras de prefijo se calculan en un solo sitio** y bien para 0 a 32 y 0 a 128. Esto cambia las direcciones de grupo MLD que varían con prefijos como `/48` o `/120`, que hoy salen fuera de la subred: es un fallo de la 1.3.0, y se anota en `FINDINGS-1.3.0.md`.
- `NativeFileFormat::open()` rechaza antes de leer lo que pase de 1 GiB: hoy reserva lo que mida el archivo y guarda el tamaño en un `int` (`common/nativefileformat.cpp:89, 106-107`).

**Tests rojos:**
- `zeroCountIsOne_data`: MAC, ARP, IPv4, IPv6, IGMP y MLD, en incremento y decremento, con recuento 0; los bytes son los de la dirección base (hoy, excepción de división).
- `emptyBurstsDoNotStall`: streams de 1 000 000 ráfagas/s de 0 paquetes y de 1e-9 pps; el build acaba en menos de 5 s, también con ASan.
- `variableEmptyFramesStop`: el mismo horario con longitudes de lista de 4 bytes o menos: error, no cuelgue.
- `tooManyDevicesRefused_data`: `device_count` 4 294 967 295; 4 VLAN de 65 536; 5 etiquetas. Error que nombra el tope, y `deviceCount()` igual que antes.
- `deviceLimitIsPerPort`: dos grupos de 40 000 (el segundo se rechaza), bajar el primero y repetir (entra), y 4097 grupos vacíos.
- `prefixMasks_data`: IPv4 de 0 a 32 e IPv6 de 0 a 128, más -1, 33 y 129, contra la máscara hecha bit a bit; sin avisos de UBSan en `linux-asan`.
- `randomGroupStaysInPrefix_data`: MLD `/48`, `/64` y `/120` e IGMP `/24` y `/32`.
- `hugeNativeFileRefused`: un archivo disperso de 1 GiB + 1; error y sin reservar la memoria.

**Commit:** `fix: drone survives zero counts, empty interleaved streams and oversized device groups; right prefix masks`

### OST-500b: fallos conocidos de la GUI y del test

**Archivos:** `client/portgroup.{h,cpp}`, `rpc/pbrpcchannel.{h,cpp}`, `client/streamstatswindow.cpp`, `client/themes/material-*.qss` si el test lo confirma, `tests/tst_userscript.cpp`, `tests/CMakeLists.txt`. Tests: `tests/tst_pbrpcchannel.cpp`, `tests/tst_portgroup.cpp` (nuevo, o el que ya monte un `PortGroup`), `tests/tst_thememanager.cpp`.

**Decisiones:**
- `Port *PortGroup::portById(uint id) const` busca por id y devuelve `nullptr` si no está. Los tres sitios la usan, saltan lo desconocido y lo anotan una vez por respuesta.
- El canal corta la conexión TLS si `encrypted()` no llega en `kRpcTlsHandshakeTimeoutMs` (10 s, la constante que ya existe) desde `connectToHostEncrypted()`. Sigue el camino de hoy de un saludo fallido. Mientras el usuario decide sobre un certificado no hay conexión abierta, así que no le afecta.
- La fila de `tst_userscript` espera con un contador de trabajo y `QElapsedTimer` desde C++, no con `Date.now()`.
- **Los tests de Linux corren sin pantalla también en WSL.** `ost_add_test()` quita `DISPLAY` y `WAYLAND_DISPLAY` con `ENVIRONMENT_MODIFICATION` (`tests/CMakeLists.txt:10-11`). Un test que necesite pantalla falla entonces en el PC, y no por primera vez en la CI (pasó en la Fase 1 y otra vez con `tst_streamstatsmodel`, `25052c1`).
- Si el test confirma la causa de las cabeceras: el ancho de columna se calcula con la cabecera ya pintada por el tema (`QHeaderView::sectionSizeHint`) o se quitan las mayúsculas en esa tabla, lo que menos código pida.

**Tests rojos:** `unknownPortIdIgnored_data` (configuración, configuración actualizada y estadísticas, con ids 7 y 4 294 967 295 en un grupo de 2 puertos); `stalledHandshakeTimesOut` (un servidor que acepta y calla; con el plazo de test de 200 ms, `error` y nunca `connected`); `streamStatsHeadersFit_data` (seis temas; ningún título más ancho que su sección); la fila `passes` de `nestedScriptCallKeepsOneDeadline` con el reloj del sistema saltando. Y, sin el arreglo `25052c1`, `tst_streamstatsmodel` falla en WSL.

**Commit:** `fix: GUI ignores unknown port ids and bounds the TLS handshake; theme and test fixes`

### OST-500c: tasas exactas en Interleaved (solo si apruebas D6)

**Archivos:** `server/packetlistcount.h`, `server/abstractport.cpp`, `server/schedulereport.h`, `common/protocol.proto`, `common/enginecapabilities.cpp`, `common/scenario.cpp`, `cli/clicommands.cpp`, `client/portconfigdialog.*`, `docs/next/SCENARIO_FORMAT.md`.

**Produce:** `inline InterleavedPlan interleavedPlan(const QList<InterleavedRate> &rates, bool exactRates = false);`, el campo `exact_interleaved_rates` y la función `exact_interleaved_rates` del manifiesto.

**Decisiones:**
- La vuelta pasa a ser `k` veces el hueco más largo, con el menor `k` de 1 a 100 que deje todos los streams al 1 % o menos. Hasta unos 100 Mpps siempre hay uno. Por encima, el redondeo de los huecos a ns enteros ya cuesta más del 1 %: se usa el mejor `k` y el informe dice cuánto queda. Con 1000, 7 y 5 pps basta `k = 5` (1 s), y el error es 0.
- Si no cabe en memoria, el mismo error de hoy: nunca vuelve al horario viejo en silencio.
- La GUI muestra la desviación máxima en el diálogo del puerto y sugiere la opción por encima del 1 %.

**Tests rojos:** `exactRates_data` (1000/7/5 → 1000, 7 y 5; 3 tasas primas; una de 0,1 pps; todas a ≤ 1 %); `defaultScheduleUnchanged` (sin la opción, el `order_hash` de hoy); `oldDroneRefusesExactRates`.

**Commit:** `feat: optional exact rates for interleaved ports`

### OST-501: ADR-0006, Controller, almacén, reservas y claves

**Archivos:** `docs/next/ADR-0006-controller.md`, `docs/next/README.md`. Sin código.

**Lo que el ADR fija** (y puede corregir, con evidencia):
1. **Controller aparte**, sin permisos de administrador: en Linux se niega a arrancar como root (SEC-003). Solo habla con drones; nunca abre una tarjeta.
2. **Reservas en drone** (OST-505), porque es el único por donde pasan todos los clientes. Una reserva sin renovar para el envío: reserva y vigilante (SEC-006) son lo mismo. Cómo se recupera un puerto cuya reserva alguien renueva sin fin (AUT-005 pide «owner and recovery»).
3. **SQLite con Qt Sql**, un archivo en la carpeta de datos del usuario que lo arranca, con permisos solo suyos. Tablas `meta`, `api_key`, `agent`, `job`. Versión de esquema en `meta`; una versión más nueva que el programa no se abre; antes de migrar, copia. Lo grande (escenario, informe, eventos) va en archivos por trabajo.
4. **Nada se borra solo.** Con la carpeta por encima de `Storage/MaxBytes` (2 GiB), los trabajos nuevos se rechazan (`storage_full`) y un `admin` borra los que quiera.
5. **Claves** (D4): `ostk_` y 32 bytes al azar en base64url; se guarda su SHA-256 (con 256 bits de azar no hace falta una función lenta), papel, etiqueta, caducidad y anulación. Se crean y rotan con `ostinato-controller key`.
6. **Credenciales de los agentes:** el token de cada drone y la huella de su certificado van en la base de datos, legibles solo por su usuario, y la API nunca los devuelve. El almacén de claves del sistema (ADR-0003, mejora 6) sigue aplazado: en Linux pide otra dependencia.
7. **REST** (§31.3): `/api/v1`, JSON, errores `{"error":{"code","message","issues"}}`, 4xx para lo que un motor no sabe hacer, `Idempotency-Key` al crear.
8. **Registro** (SEC-005): qué garantiza una cadena de SHA-256 sin clave y qué no (OST-507b).
9. **Alternativas:** API dentro de drone; servidor propio; cpp-httplib; Rust (axum); JWT/OIDC; mTLS; PostgreSQL; SSE en vez de WebSocket; HMAC en el registro.

**Commit:** `docs: ADR-0006, controller, storage, port leases and API keys`

### OST-505: reservas de puertos con caducidad (AUT-005 en drone, SEC-006)

**Archivos:** crear `server/leasetable.{h,cpp}`, `tests/tst_leasetable.cpp`, `docs/next/SAFETY.md`; modificar `rpc/pbrpccontroller.h`, `rpc/rpcconn.cpp`, `rpc/rpcframe.h`, `common/protocol.proto`, `server/myservice.{h,cpp}`, `server/drone.cpp`, `server/versioncheck.h`, `client/portgroup.cpp` y `client/portstatsmodel.cpp` (mostrar quién reserva), `cli/clicommands.cpp` y `cli/droneclient.*` (`run` reserva si puede), `tests/fakedrone.h`, `tests/tst_myservice.cpp`, `tests/tst_rpcserver.cpp`, `tests/tst_cli.cpp`, `tests/compat*`.

**Produce:**
```cpp
// rpc/pbrpccontroller.h, server side: who makes the call; set by RpcConnection
struct RpcPeer { quint64 connectionId = 0; QString address; quint16 port = 0; };
void setPeer(const RpcPeer &peer);  const RpcPeer &peer() const;
// server/leasetable.h: no Qt event loop, no port lock; thread safe on its own
class LeaseTable {
public:
    struct Grant { QByteArray id; int ttlMs = 0; QString error; };   // error empty: granted
    Grant acquire(const QList<int> &ports, const QString &owner, int ttlMs, quint64 connection);
    Grant renew(const QByteArray &id, int ttlMs, quint64 connection);   // takes the connection over
    bool release(const QByteArray &id);
    QList<int> takeAway(const QList<int> &ports);           // breaks the whole lease of each one
    // Free: no lease on the port. Lost: this connection had it and it expired
    enum class Access { Free, Owner, Leased, Lost };
    Access access(int port, quint64 connection) const;
    void callStarted(quint64 connection);               // its leases do not expire meanwhile
    void callEnded(quint64 connection);                 // and count from here again
    void connectionClosed(quint64 connection);          // forgets what it had lost
    QList<int> takeExpired();                           // their ports; the leases are gone
    struct Holder { QString owner; int ttlMs = 0; };
    std::optional<Holder> holder(int port) const;
};
```

**Decisiones:**
- **Sin reserva, todo como hoy.** Con ella, solo la conexión dueña puede configurar el puerto o enviar por él: 13 RPC. Leer y capturar están siempre permitidos. **Parar también:** un botón de emergencia no pide permiso.
- **Una reserva ajena se puede quitar, a propósito.** Un cliente olvidado puede renovarla para siempre. `releaseLease` con `port_id` y `take_away` la rompe entera: para el tráfico como al caducar, su dueño recibe `lease_expired`, y queda en stderr y en el registro con quién la quitó. La GUI lo ofrece en el menú del puerto y pide confirmación con el nombre del dueño. No pide un permiso aparte porque drone no tiene papeles: quien pasa el token ya puede todo. **La reserva ordena a clientes que cooperan; no defiende de uno autenticado y hostil**, y `SAFETY.md` lo dice.
- **Todo o nada:** `acquireLease` de varios puertos los da todos o ninguno, y nombra al que lo tiene.
- El `lease_id` son 16 bytes al azar. Quien lo presenta desde otra conexión recupera la reserva: así una reconexión no la pierde (nuestros clientes lo hacen antes que nada, y si ya no vale, paran). No sale en logs ni en `PortState`.
- **Vida:** entre 5 s y 5 min, 30 s si no se dice. Al caducar, drone para el envío de esos puertos, y la captura si la empezó el dueño, y lo cuenta en stderr y en el registro.
- **Mientras drone atiende una llamada del dueño, su reserva no caduca**, y el plazo empieza de nuevo al acabar. Preparar una lista grande puede durar más que la reserva.
- **Quien pierde una reserva no vuelve a ser un cliente sin reserva.** Sus escrituras en esos puertos reciben `lease_expired` hasta que pida otra. Si no, un arranque que llega tarde enviaría sin vigilante.
- **Orden de cerrojos:** el del puerto primero, el de la tabla después. `access()` se consulta **con el cerrojo del puerto cogido**. Al caducar, la tabla da la reserva por perdida y **luego** se coge el cerrojo del puerto para parar. Así, el arranque que llegó antes se para y el que llega después se rechaza.
- `owner` es texto para personas: 64 caracteres, sin controles, y en la GUI como texto plano.
- La GUI no reserva en esta entrega: enseña quién tiene el puerto, deja quitarle la reserva y muestra el error de drone cuando rechaza algo.

**Tests rojos:**
- `tst_leasetable`: `allOrNothing`, `callInProgressDoesNotExpire`, `lostUntilAcquiredAgain`, `renewFromOtherConnection`, `wrongIdRefused`, `ttlClamped`, `expiredIsForgotten` (con reloj inyectado), `takeExpiredOnce`, `duplicatePortIdsCountOnce`.
- `tst_myservice`: `writesNeedTheLease_data` (una fila por RPC de escritura), `readsAndStopNeedNone`, `expiryStopsTransmit`, `takeAwayStopsAndTellsTheOwner`, `takeAwayBreaksTheWholeLease`, `expiryDuringStartLeavesNoTraffic` (un backend falso que se demora en `prepare()`, y el arranque antes, durante y después de caducar).
- `tst_rpcserver`: `leaseSurvivesReconnect`; `clientWithoutTheBitSeesTodaysFrames`.
- `tst_cli`: `runTakesAndReleasesLease`, `runOnLeasedPortExits4` (`port_leased`, con el dueño).

**Commit:** `feat: port leases in drone; a lease that expires stops the traffic`

### OST-507a: topes y destinos permitidos en drone (SEC-001, SEC-002)

**Archivos:** crear `server/safetypolicy.{h,cpp}` y `tests/tst_safetypolicy.cpp`; modificar `server/settings.h`, `server/drone.cpp`, `server/myservice.cpp`, `server/abstractport.{h,cpp}`, `server/pcapbackend.cpp`, `docs/next/SAFETY.md`.

**Produce:**
```cpp
struct SafetyPolicy {
    double maxBitsPerSec = 0, maxPacketsPerSec = 0;     // 0: no limit; bits on the line (L1), per port
    int maxTransmitSeconds = 0;
    QList<std::pair<QHostAddress, int>> targets;        // empty: any
    bool allowNonIp = false;                            // only read when targets is not empty
    static std::optional<SafetyPolicy> fromSettings(const QSettings &settings, QString *error);
};
// What the policy refuses before the port is touched (rates, top speed)
QList<ValidationIssue> policyIssues(const SafetyPolicy &, const OstProto::StreamConfigList &,
                                    OstProto::TransmitMode mode, double portSpeedMbps);
// The outermost destination of an Ethernet frame, after its VLAN tags
enum class TargetCheck { Allowed, Refused, NotIp, Truncated };
TargetCheck checkTarget(const SafetyPolicy &, const uchar *frame, int length, QString *target);
```

**Claves** (`drone.ini`): `Safety/MaxRate` (Mbit/s), `Safety/MaxPacketRate` (paquetes/s), `Safety/MaxDuration` (s), `Safety/AllowedTargets` (`10.0.0.0/8, 2001:db8::/32`), `Safety/AllowNonIp`. Un valor que no se entiende impide arrancar.

**Decisiones:**
- **La tasa se comprueba antes de preparar:** en secuencial, la del stream más rápido; en Interleaved, la suma de lo que el horario da de verdad. Un stream a velocidad máxima (tasa 0) se rechaza si hay tope. La longitud media es `averageFrameLen()`, la del escenario.
- **La duración la vigila drone** con un temporizador por puerto, y vale también para lo que no acaba nunca. No hay tope de paquetes aparte: lo da la tasa por la duración.
- **Los destinos se miran trama a trama al construir la lista** (`appendToPacketList`, dos llamadas), sobre los bytes que van a salir: ni un modificador ni un script lo esquivan. Cuenta la IP exterior. En ARP, la IP preguntada. Lo que no es IP pasa solo con `AllowNonIp`; una trama cortada, nunca. Multicast y broadcast hay que ponerlos en la lista.
- **Un motor externo con lista de destinos no arranca:** drone no ve sus tramas, y falla cerrado.
- Lo que los dispositivos emulados de hoy contestan (ARP, NDP, ping) no pasa por la lista: va a quien preguntó. `SAFETY.md` lo dice.
- El coste es solo del build, no del envío; `tst_txbench` lo mide.

**Tests rojos:** `rateOverLimitRefused_data` (secuencial, ráfagas, Interleaved, velocidad máxima, longitud variable); `target_data` (IPv4, IPv6, 1 y 4 VLAN, ARP, VXLAN con destino interior prohibido y exterior permitido, broadcast, LLC, cortada en cada byte); `modifierLeavingTheRangeRefused` (la dirección 257 se sale de un /24); `scriptFrameIsChecked`; `durationStopsContinuousStream`; `engineWithTargetsRefused`; `noPolicyChangesNothing`; `badSettingStopsTheStart_data`.

**Commit:** `feat: rate, duration and destination limits in drone`

### OST-507b: registro de lo que pasa (SEC-005; ADR-0003, mejora 10)

**Archivos:** crear `common/auditlog.{h,cpp}`, `tests/tst_auditlog.cpp`; modificar `server/settings.h`, `server/drone.cpp`, `server/myservice.cpp`, `server/versioncheck.h`, `cli/clicommands.cpp` (`audit verify <carpeta> [--contains <hash>]`), `docs/next/SAFETY.md`, `tests/tst_myservice.cpp`, `tests/tst_cli.cpp`.

**Produce:**
```cpp
// common/auditlog.h: JSON lines; each one holds the SHA-256 of the one before
class AuditLog {
public:
    bool open(const QString &folder, QString *error);
    bool append(const QString &event, const QJsonObject &fields);   // false: it was not written
    struct Check { bool ok = false; qint64 badLine = 0, entries = 0; QByteArray lastHash; };
    static Check verify(const QString &folder);
};
```

**Decisiones:**
- `Audit/Folder` enciende el registro; sin ella no hay. Eventos: `start`, `stop`, `refused`, `lease`, `lease_expired`, `lease_taken`, `auth_failed`, `limit_stop`. Campos de SEC-005: quién (dueño de la reserva y dirección), puerto, motor, SHA-256 de los streams, primer destino y cuántos distintos, inicio, fin y resultado.
- **Con registro configurado y sin poder escribir, no se envía** (falla cerrado). Parar siempre se puede.
- Un archivo nuevo cada 16 MiB; ninguno se borra. La cadena sigue de uno a otro.
- **Lo que la cadena no hace:** descubre daños y ediciones sueltas, pero quien puede escribir la carpeta puede rehacerla entera, o cortarle el final. Un HMAC no lo arregla, porque la clave tendría que poder leerla el mismo usuario que escribe. Lo que sí sirve es guardar fuera el último hash, que `audit verify` da: `--contains <hash>` dice si esa entrada sigue en la cadena, y si no está, se ha reescrito. `SAFETY.md` lo cuenta así, y ni el commit ni los documentos dicen "a prueba de manipulación".
- Los textos que vienen de la red se escriben como cadenas JSON (sin saltos de línea falsos) y acotados. Nunca un token ni un `lease_id`.

**Tests rojos:** `chainDetects_data` (byte cambiado, línea quitada, línea repetida), `chainSpansFiles`, `rewrittenChainLosesTheSavedHash`, `controlCharactersEscaped`, `unwritableFolderRefusesStart`, `stopWorksWithoutTheLog`, `tokenNeverWritten`.

**Commit:** `feat: hash-chained audit log in drone`

### OST-507c: pausa tras un token erróneo, segundo token y tope de conexiones (ADR-0003, mejoras 4 y 8)

**Archivos:** crear `rpc/authpause.h`; modificar `server/settings.h`, `server/drone.cpp`, `server/versioncheck.h`, `rpc/rpcserver.{h,cpp}`, `rpc/rpcconn.cpp`, `docs/next/SAFETY.md`, `tests/tst_rpctoken.cpp`, `tests/tst_rpcserver.cpp`.

**Produce:**
```cpp
// rpc/authpause.h: pure, with the time as a parameter
class AuthPause {
public:
    int remainingMs(const QHostAddress &peer, qint64 nowMs) const;
    void failed(const QHostAddress &peer, qint64 nowMs);     // 1, 2, 4 ... 60 s
    void succeeded(const QHostAddress &peer);
};
```

**Decisiones:**
- La pausa va por dirección (IPv6, por /64), con 1024 direcciones como mucho. Mientras dura se rechaza sin mirar el token, con el texto de hoy. Afecta también a `127.0.0.1`. Una entrada correcta la borra. Tiene un precio, que `SAFETY.md` cuenta: quien comparte tu dirección puede dejarte fuera un minuto.
- **64 conexiones a la vez, 32 por dirección.** Hoy cada una abre un hilo, sin límite y antes de mirar el token (`rpc/rpcserver.cpp:63-92`). Las que sobran se cierran al llegar. Con token configurado, una conexión que en 10 s no ha pasado `checkVersion` también se cierra, para que no ocupe un sitio.
- `RpcServer/PreviousToken` vale además de `Token`: `setRpcTokens()` ya admite varios. Mientras exista, drone lo recuerda en stderr al arrancar.

**Tests rojos:** `pauseDoubles`, `pausePerPrefix`, `tableIsBounded`, `rightTokenDuringThePauseIsRefused`; `previousTokenAccepted`; `connectionOverTheLimitIsClosed_data`, `silentConnectionIsClosed`.

**Commit:** `feat: pause after a wrong token, second token and connection limit`

### Cierre de 4A (Opus)
- [x] `tst_txbench -median 7` frente a `f963b9a`. De paso, perfilar F-13 (copias en `frameValue`), que `FINDINGS-1.3.0.md` deja para esta fase: si pesa, tarea propia; si no, se cierra con el dato. **Hecho:** sin pérdidas (de -5,2 % a +0,8 %); F-13 no pesa (0,4 µs de 200), y lo que pesaba era un registro que nadie lee (F-41), ya corregido: listas de 3 a 13 veces más rápidas.
- [x] En vivo, **con tu aprobación**: en el loopback, una reserva que caduca para el envío; un tope y un destino prohibido rechazan; el registro se verifica con la CLI. **Hecho (2026-12-25):** las tres cosas funcionan, y también el segundo token, la espera tras un token erróneo, drone lleno y un envío de 3 000 000 000 de ráfagas. Destapó F-43: lo que rechaza un tope no llegaba al registro si el cliente era la GUI o la CLI, ya corregido.
- [x] `SECURITY_MODEL.md`, `FINDINGS-1.3.0.md` y este plan al día. Pedirte permiso para push y PR. **Hecho (2026-12-25):** https://github.com/jflores31/ostinato-1.3.0/pull/7. **Fusionado en `main` el 2026-12-25** (`ff56f42`, sobre `ac19afb`), con la CI en verde en las cuatro pruebas y el permiso del usuario, dado en la sesión principal. Los dos arreglos de tests de `ac19afb` llegan a 4B al traer `main`.

---

# Entrega 4B: Controller y API

### OST-502a: sacar de la CLI el código que ejecuta escenarios

**Archivos:** crear `runner/CMakeLists.txt`, `runner/scenariorunner.{h,cpp}`; mover `cli/droneclient.*` a `runner/`; adelgazar `cli/clicommands.cpp`.

**Produce:**
```cpp
// runner/scenariorunner.h: one run, in the thread that calls it (it runs nested event loops)
enum class RunCode { Ok, Input, Connection, Refused, Timeout, Cancelled };   // OST-533a adds AssertionFailed
struct RunError { QString code, message; QJsonObject details; };
struct RunOptions {
    int timeoutMs = 300000;
    bool replaceStreams = false;
    QString leaseOwner;
    QHash<QString, QList<QByteArray>> leases;               // already held, by agent; else run() takes them
    std::function<bool()> isCancelled;                      // asked every poll
    std::function<void(const QJsonObject &)> progress;      // the counters of every port
};
struct RunResult { RunCode code = RunCode::Ok; RunError error; QJsonObject report; QJsonArray issues; };
class ScenarioRunner {
public:
    explicit ScenarioRunner(QHash<QString, DroneAuth> agents);
    RunResult check(const Scenario &scenario);
    RunResult run(const Scenario &scenario, const RunOptions &options);
};
```

**Decisiones:** es un traslado; el JSON y los códigos de salida de la CLI no cambian ni en un byte. `ostrunner` enlaza `ostproto` y `pbrpc`, no `ostprotogui` ni Widgets.

**Tests:** los de `tst_cli`, **sin tocarlos**, son la prueba. Nuevos en `tst_scenariorunner`: `cancelStopsAndReleases`, `progressReportsEveryPort`, `twoRunsInTwoThreads`.

**Hecho (2026-12-25).** Tres cosas distintas de lo escrito arriba:
- `RunOptions::leases` no está todavía: lo añade OST-504a, que es quien lo usa.
- `run --streams` tampoco se queda en la CLI: es la función `runStreams()`, con el mismo código que un escenario.
- Un agente que no está en el mapa de `ScenarioRunner` no se conecta (`unknown_agent`), y se mira antes de la primera conexión: en la API, el documento lo escribe otro.

Para OST-504a: no se pregunta por la cancelación durante las comprobaciones, la conexión ni la lectura final de contadores (unos 12 s como mucho), y cancelar antes de arrancar deja cambiados los puertos que ya se habían preparado.

**Commit:** `refactor: scenario runner library shared by the CLI and the controller`

### OST-502b: `ostinato-controller`: servidor, claves y papeles (AUT-007, SEC-003)

**Antes:** la descarga de D3, con tu permiso, y sus SHA-256 fijados en `.github/scripts/install-qt.ps1` e `install-qt-linux.sh`.

**Archivos:** crear `controller/{CMakeLists.txt,main.cpp,settings.*,store.*,apikeys.*,httpapi.*,openapi.json}`, `docs/next/CONTROLLER.md`, `tests/tst_controller.cpp`; modificar `CMakeLists.txt` (componentes, instalación y despliegue: solo el plugin `qsqlite`), los dos scripts de Qt, `docs/next/DEPENDENCIES.md`, `README.md`.

**Produce:**
```cpp
enum class Role { Viewer, Operator, Admin };
struct ApiKey { QString id, label; Role role; QDateTime expires; };
std::optional<ApiKey> ApiKeys::authenticate(QByteArrayView bearer) const;   // constant-time comparison
```
Órdenes: `ostinato-controller serve`, `key create --role operator --label ci --days 90`, `key list`, `key revoke <id>`. Rutas: `GET /api/v1/health` (sin clave, solo `{"ok":true}`) y `GET /api/v1/openapi.json`.

**Decisiones:**
- **Una sola tabla de rutas** con método, patrón, papel mínimo, tamaño máximo y función. La autorización se hace ahí y no en cada función: una ruta sin papel no compila. El test recorre la tabla y la compara con `openapi.json`, en los dos sentidos.
- `controller.ini`: `Server/Address` (`127.0.0.1`), `Server/Port` (`7880`), `Server/TlsCertificate` (PKCS#12, con las reglas de `loadRpcTlsCertificate()`). **Fuera de una dirección local sin TLS, no arranca.**
- Límites, fijados a mano porque los de Qt vienen apagados o muy altos: 64 conexiones, 16 por dirección, 50 peticiones/s por dirección, cuerpo de 4 MiB, cabeceras de 16 KiB. Qt recibe el cuerpo antes de que se pueda mirar la clave. **Medido, el peor caso no son 64 × 4 MiB sino unos 800 MB**, así que el tope del cuerpo es el mayor que admita una ruta (hoy, ninguno), y un cuerpo a trozos recibe un 411.
- **Peticiones a cuentagotas:** `QHttpServerConfiguration` solo tiene plazo para conexiones inactivas (15 s), no para una petición que llega byte a byte, y cuatro direcciones llenarían los 64 sitios. El test va primero. Si Qt no la corta, el Controller pone su plazo: 30 s para completar cada petición, contados por conexión en la subclase del servidor TCP que se le enlaza, y al pasarse la cierra. Aun así, muchas direcciones a la vez pueden llenar los sitios: `CONTROLLER.md` lo dice y recomienda un proxy delante.
- La clave va solo en `Authorization: Bearer`. Nunca en la URL. Sin CORS: el navegador no es cliente de esta API. Los fallos de clave van al registro, que aquí está siempre encendido. **Sin `AuthPause`** (cambio aprobado en el brief): una clave de 256 bits no se adivina.
- `key create` escribe la clave una vez, en la salida, y no se puede volver a ver.
- SEC-003: el Controller se niega a correr como root, y `SAFETY.md` dice qué permiso mínimo pide drone con cada motor (en Linux, `cap_net_raw` en vez de root).

**Tests rojos:** `everyRouteHasARole`, `routesMatchOpenApi`, `roleMatrix_data` (ruta × papel, más sin clave, caducada, anulada y mal formada), `remoteWithoutTlsRefusesToStart`, `rootRefused` (Linux), `bodyOverLimit413`, `floodGets429`, `dripFedRequestIsCut` (cabeceras y cuerpo), `slowButHonestUploadPasses`, `keyNeverInLogOrDatabase`, `newerSchemaNotOpened`, `databaseFileIsPrivate`. Y `cmake --install`: `make_sbom.py` acepta los DLL nuevos.

**Al implementarla cambió** (detalle en el brief): sin límites por dirección cuando solo escucha en local, también aprobado; plazo y tope para los saludos TLS; se corta a quien no lee sus respuestas.

**Commit:** `feat: ostinato-controller with API keys, roles and TLS`

### OST-503: registro de agentes (AUT-004)

**Archivos:** crear `controller/agentregistry.{h,cpp}`; modificar `store.*`, `httpapi.*`, `openapi.json`, `tests/fakedrone.h`, `tests/tst_controller.cpp`.

**Rutas:** `GET /agents`, `GET /agents/{id}/capabilities`, `GET /ports?agent_id=` (viewer); `POST /agents`, `PATCH /agents/{id}` (rotar credenciales), `DELETE /agents/{id}` (admin).

**Decisiones:**
- **Solo un `admin` da de alta agentes:** es quien decide a qué direcciones se conecta el Controller. Máximo, 64.
- Un token viaja solo a una dirección local o con TLS y huella fijada, como en la CLI. Sin `allow_agent` en la API.
- Un hilo por agente con un `DroneClient`; latido cada 10 s; tres fallos seguidos lo dejan `offline`. Los puertos y las capacidades se responden desde lo último sabido, con su hora.
- `DELETE` con un trabajo en marcha: 409.
- Lo que dice un drone es entrada externa: se acota antes de guardarlo (`kMaxManifestBytes` ya existe).

**Tests rojos:** `heartbeatMarksOffline`, `offlineAgentReleasesJobs`, `agentTokenNeverReturned`, `clearTextTokenToRemoteRefused`, `viewerCannotRegister`, `slowAgentDoesNotBlockOthers`, `rotateToken`.

**Al implementarla cambió** (detalle en el brief, aprobado): se conecta en cada latido y se va, sin conexión fija; un token rechazado no se reintenta; `GET /ports` exige `agent_id`; en Windows, una carpeta de datos a la que llegan otros impide arrancar; `offlineAgentReleasesJobs` y el 409 de `DELETE` pasan a OST-504a.

**Commit:** `feat: agent registry with heartbeat in the controller`

### OST-504a: escenarios, reservas y trabajos (AUT-001, AUT-005)

> **Manda el brief** (`docs/ai/implementation-briefs/OST-504a-trabajos.md`, aprobado el 2026-12-25), con seis cambios frente a lo que sigue: las reservas sueltas pasan a OST-504c, un trabajo exige un drone con reservas, el tope de velocidad se calcula sobre el escenario (`policyIssues()` no existe), el escenario tiene 1 MiB como mucho, el puerto de otro se sabe al arrancar y no hay orden fijo al reservar.

**Archivos:** crear `controller/jobmanager.{h,cpp}`; modificar `store.*`, `httpapi.*`, `openapi.json`, `controller/settings.*`.

**Rutas:** `POST /scenarios/validate` (viewer); `POST /ports/{id}/leases`, `DELETE /leases/{id}`, `POST /jobs`, `POST /jobs/{id}/start`, `POST /jobs/{id}/stop` (operator); `GET /jobs`, `GET /jobs/{id}`, `GET /jobs/{id}/stats`, `GET /jobs/{id}/artifacts`, `GET /reports/{id}` (viewer; en JSON, y en CSV desde OST-534a); `DELETE /jobs/{id}` (admin). El id de un puerto en la API es `<agente>:<número>`.

**Decisiones:**
- Estados: los de `JobState` más `reserving` (§31.2) y `lost`. Un trabajo es un hilo con un `ScenarioRunner`. 16 en marcha; el siguiente recibe 429.
- **Reserva todos sus puertos en orden fijo** antes de tocar nada, y la renueva cada tercio de su vida. Un puerto reservado por otro: 409 con el dueño. Renueva una vez más antes de dar un resultado por bueno, y no para nada en un drone cuya reserva ha perdido (OST-505).
- **Reservas por la API:** su id es un UUID del Controller; el `lease_id` de drone, que es secreto, no sale nunca. Repetir el `POST` con la misma clave la renueva. Solo la suelta quien la pidió o un `admin`. Un trabajo usa las que su creador ya tiene sobre esos puertos y pide las que falten.
- El escenario se guarda tal como llegó con su SHA-256. Un drone que no está dado de alta en el Controller: 422.
- **Topes de D5** en `controller.ini` (`Limits/MaxRate`, `Limits/MaxDuration`), con `policyIssues()` de OST-507a: el Controller compila también `server/safetypolicy.cpp`, que no depende de drone. `"override_limits": true` pide `admin` y queda en el registro.
- `Idempotency-Key`: la misma clave con el mismo cuerpo devuelve el mismo trabajo; con otro cuerpo, 409. `start` y `stop` se pueden repetir.
- **Al arrancar, lo que figuraba en marcha pasa a `lost`.** Drone ya lo paró al caducar la reserva.
- Los archivos de un trabajo están en `jobs/<uuid>/` con nombres fijos: ninguna ruta de la API llega al disco.
- Un trabajo no se fía solo del estado del agente: `online` con el error `auth_paused` puede durar mucho si otro programa insiste con un token malo. Mira también `checked_at`, o su propia conexión.

**Tests rojos:** `twoJobsSamePortSecondGets409`, `controllerDeathStopsTraffic` (se mata el proceso; `FakeDrone`, con la `LeaseTable` de verdad, para al caducar), `restartMarksRunningJobsLost`, `unsupportedFeatureIs422`, `limitsNeedAdmin`, `idempotentCreate_data`, `stopTwice`, `pathInIdIs404_data` (`..`, `%2e%2e`, NUL), `storageFullRefusesJobs`, `operatorSeesNoTokens`, `leaseSecretNeverReturned`, `otherOperatorCannotRelease`.

**Commit:** `feat: scenarios, leases and jobs in the REST API`

### OST-504c: reservas sueltas por la API (AUT-005)

> **Manda el brief** (`docs/ai/implementation-briefs/OST-504c-reservas-sueltas.md`, aprobado el 2026-12-30), con cuatro cambios frente a lo que sigue: las renueva quien las pidió, `GET /leases`, un crédito de comprobaciones por clave, y las ráfagas en el límite de drone. Va en tres commits.

Sale de OST-504a. Va antes de OST-506, cuyo SDK las usa (Master Plan §31.4). Necesita su brief y la aprobación del usuario.

**Rutas:** `POST /ports/{id}/leases`, `DELETE /leases/{id}` (operator).

**Decisiones:** las de OST-504a sobre reservas por la API: id propio del Controller, el `lease_id` de drone no sale nunca, repetir el `POST` con la misma clave la renueva, solo la suelta quien la pidió o un `admin`, y un trabajo usa las que su creador ya tiene. Hace falta una conexión viva por reserva, y pasarla al trabajo y de vuelta sin que caduque.

**A estudiar en el brief:** mirar la clave en la cabecera, en `watch()`, antes de recibir un cuerpo de más de 8 KiB. Quitaría los 200 MB que alguien sin clave puede hacer retener desde OST-504a. Sería un filtro previo: la comprobación que vale sigue en `answer()`.

**Tests rojos:** `leaseSecretNeverReturned`, `otherOperatorCannotRelease`, y los de su brief.

### OST-504b: trabajos de TRex ASTF

**Archivos:** `common/protocol.proto`, `server/engines/trexastf.*`, `server/engines/trexstl.*` (los puertos), `server/myservice.*`, `server/CMakeLists.txt`, `common/scenario.*` (perfil `astf`), `runner/`, `docs/next/ENGINE_ADAPTERS.md`, tests y fixtures de las RPC.

**Decisiones:** ASTF coge **todos** los puertos del servidor TRex, así que hace falta la reserva de los dos; sin ella, error. `kind` solo admite `trex_astf`. El perfil pasa por `validateAstf()` en el cliente y otra vez en drone, con 64 KiB como mucho. Topes: con `Safety/AllowedTargets`, se rechaza; `MaxDuration` limita `durationSec`; con `MaxRate`, se rechaza porque la tasa de ASTF no se conoce antes. Anunciado con la función `astf` del manifiesto.

**Tests rojos** (con el TRex falso): `astfNeedsBothLeases`, `astfRunReports`, `stlWhileAstfRefused` y al revés, `leaseExpiryStopsAstf`, `agentWithoutAstfRefuses`.

**Commit:** `feat: TRex ASTF jobs behind port leases`

### OST-505b: eventos en vivo por WebSocket (AUT-006)

**Archivos:** crear `controller/jobevents.{h,cpp}`; modificar `httpapi.*`, `jobmanager.*`, `docs/next/CONTROLLER.md`.

**Decisiones:**
- `GET /api/v1/jobs/{id}/events?since=<seq>`, con la clave en la cabecera, comprobada al pedir el cambio de protocolo. Mensajes `{"seq","time","type":"state|stats|error","data"}`; se guardan los 1000 últimos por trabajo.
- **Un cliente lento no frena nada:** por encima de 1 MiB sin enviar se le saltan las estadísticas, nunca los cambios de estado; por encima de 4 MiB se le corta. Al volver con `since` recibe lo que falta, o un aviso de hueco.
- Ping cada 15 s; dos sin respuesta cierran. Se acepta como mucho 1 KiB de entrada y se ignora. 32 oyentes en total. Una clave anulada corta sus conexiones.

**Tests rojos:** `slowReaderKeepsStates`, `reconnectSince`, `gapIsReported`, `noKeyNoUpgrade`, `revokedKeyIsCut`, `readerNeverBlocksTheJob`.

**Commit:** `feat: live job events over WebSocket`

### OST-506: SDK de Python (AUT-002)

**Archivos:** crear `sdk/python/{pyproject.toml,README.md}`, `sdk/python/ostinato_next/{__init__,client,errors,scenario}.py`, `sdk/python/examples/{run_scenario,list_ports}.py`, `sdk/python/tests/`, `tests/fakedronetool.cpp`; modificar `tests/CMakeLists.txt`, los dos flujos de CI.

**Produce:** `Client(url, key, *, ca_file=None, timeout=30)` con `agents()`, `ports()`, `validate()`, `reserve()` (gestor de contexto), `create_job()`, `start()`, `wait()`, `stop()`, `stats()`, `report()`; errores `OstinatoError` → `AuthError`, `ForbiddenError`, `NotFoundError`, `ConflictError`, `ValidationError(issues)`, `RateLimitedError`, `ConnectionFailed`.

**Decisiones:** `urllib` y `unittest`: nada que instalar. `wait()` pregunta por el estado; los eventos no están en el SDK, porque la biblioteca estándar no trae WebSocket. Reintenta solo lo que se puede repetir, con `Idempotency-Key`. No sigue redirecciones a otro servidor, que se llevarían la clave. `repr()` no la enseña. Los nombres de campo salen de `openapi.json`, y un test los compara.

**Tests** (`ctest` los lanza contra el `ostinato-controller` compilado y `fakedronetool`; sin Python 3.10 el configure avisa y no los registra, y la CI lo tiene en los dos sistemas): los ejemplos acaban bien; `retry_creates_one_job`; un test por error; `key_not_in_repr`; `redirect_does_not_leak_key`.

**Commit:** `feat: Python SDK for the REST API`

### Cierre de 4B (Opus)
- [x] `cmake --install` en una carpeta nueva; arrancar desde ahí el Controller, crear una clave y listar puertos. **Hecho (2026-12-31):** sin Qt en el `PATH`, con y sin TLS, contra `fakedronetool`: claves, puertos y un trabajo completo con los dos ejemplos del SDK, y el registro se verifica con la `ostinato-cli` instalada.
- [x] En vivo, **con tu aprobación**: un trabajo por la API en el loopback; matar el Controller a mitad y ver que drone para. **Hecho en dos rondas (2026-12-31).** La primera falló: el guion no pedía `replace_streams`, así que solo corrió el primer trabajo; y su MAC de destino (`02:00:00:00:00:01`) hizo que el adaptador de loopback rechazara las 300 tramas. El trabajo salió `completed` sin decirlo: ahora `warnings` lo dice. La segunda, todo bien: 300 paquetes enviados sin fallos; el aviso, con 100 de 100 rechazados; un destino fuera de `Safety/AllowedTargets`, `build_failed`; una reserva renovada pasado su plazo; `stop` en 2,2 s; con el Controller muerto, drone paró solo a los 30,3 s (`lease_expired`); al arrancar otra vez, el trabajo quedó `lost` y otro se completó; y los tres registros se verifican, sin tokens ni claves.
- [x] `ecc:security-review` de la entrega entera. Documentos al día. **Hecho (2026-12-31):** sin hallazgos nuevos. Contra el programa instalado, las 22 rutas de `openapi.json` rechazan a quien no trae clave o trae una falsa, y a `viewer` donde no llega; rutas, cabeceras y cuerpos hostiles reciben su error.
- [ ] Permiso para push y PR.

---

# Entrega 4C: contrato y protocolos (crear paquetes)

### OST-510a: ADR-0007, contrato de protocolos (PRO-001)

**Archivos:** `docs/next/ADR-0007-protocol-plugins.md`. Sin código.

**Lo que fija:** un protocolo es un descriptor (§30.1: id, versión, capa, campos y capacidades), un mensaje de protobuf y, si hace falta, unas pocas funciones; el descriptor no depende de widgets; `validate`, `encode`, `decode` y `modifiers` salen de él; los vectores de prueba son datos en `tests/data/protocols/`, no código en los binarios; registro explícito, sin cargar bibliotecas; los protocolos de hoy siguen como están; cada uno anuncia `proto_<nombre>` en el manifiesto. **Alternativas:** DLL, migrar todo, seguir con 12 archivos por protocolo, generar desde Wireshark.

**Commit:** `docs: ADR-0007, protocol plugin contract`

### OST-510b: el contrato, con un protocolo de ejemplo

**Archivos:** crear `common/protocolplugin.{h,cpp}`, `common/pluginconfigform.{h,cpp}`, `tests/exampleprotocol.{h,cpp,proto}`, `tests/tst_protocolplugin.cpp`; modificar `common/protocolmanager.{h,cpp}`, `common/protocolwidgetfactory.cpp`, `common/abstractprotocol.{h,cpp}` (vecino con id 0), `common/enginecapabilities.cpp`, `common/userscript.cpp` (cola de trama), `client/streamconfigdialog.cpp` (lista por capas), `tests/compatfixtures.h`, `common/CMakeLists.txt`.

**Produce:**
```cpp
// common/protocolplugin.h: QtCore and protobuf only
enum class ProtocolLayer { L2, Shim, L3, L4, Tunnel, Application, Trailer };
struct ProtocolField {
    enum class Kind { UInt, Enum, Bool, Mac, Ip4, Ip6, Bytes, Text, Reserved,
                      Length, Checksum, NextProtocol, Records };
    const char *id;             // name of the protobuf field
    const char *name;           // as shown
    Kind kind;
    int bits;                   // in the frame; 0: as long as its value
    quint64 minimum, maximum;
    const char *overrideId;     // Length, Checksum, NextProtocol: the bool that sets it by hand
    std::span<const ProtocolEnumValue> values;
    std::span<const ProtocolField> record;      // Kind::Records: TLVs, labels, options
};
struct ProtocolPluginDescriptor {
    int number; const char *version, *name, *shortName; ProtocolLayer layer;
    std::span<const ProtocolField> fields;
    AbstractProtocol::ProtocolIdType idType; quint32 idAsEth, idAsIp, idAsPort;
};
struct ProtocolDecode { bool ok = false; int consumed = 0; int nextProtocol = 0; QString error; };
class PluginProtocol : public AbstractProtocol {
public:
    virtual const ProtocolPluginDescriptor &descriptor() const = 0;
    virtual QList<ValidationIssue> validate() const;                 // ranges, sizes, order
    virtual ProtocolDecode decode(QByteArrayView bytes);             // fills the message
protected:
    virtual QVariant derivedValue(const ProtocolField &, int frameIndex) const; // Length, Checksum, Next
};
bool ProtocolManager::registerPlugin(const ProtocolPluginDescriptor &, PluginFactory);
```

**Decisiones:**
- `PluginProtocol` implementa por reflexión todo lo que hoy se escribe a mano en cada protocolo (`fieldData`, `setFieldData`, `fieldFlags`, copias, tamaño). Los campos variables de siempre (`VariableField`) funcionan sin más.
- **Tamaños acotados:** un protocolo da como mucho 9216 bytes y 256 registros por lista. `decode()` nunca lee fuera de lo que recibe, avanza siempre y no es recursivo.
- **Un error de validación avisa, no impide:** Ostinato sirve también para enviar paquetes malos. Sale en el editor y en `ostinato-cli validate` como aviso. Lo que no cabe en su campo sí es un error.
- `compatProtocolIds()`: la lista de los 30 ids de la 1.3.0, congelada; `compatStreams()` y `compatSession()` la usan en vez del enum. Los fixtures no cambian.
- El formulario se genera del descriptor: nombre accesible, rango, casilla "a mano" para longitud, checksum y siguiente, y una tabla para las listas. Funciona con los seis temas porque solo usa widgets de Qt.
- La lista del editor agrupa por capa, y los protocolos nuevos entran en ella sin tocar el `.ui`.
- **Cola de trama en los scripts** (la función de la 2.0): `protocol.position = 'trailer'`, y el protocolo va detrás de los datos y delante de la firma.
- **El test de PRO-001:** el protocolo de ejemplo vive entero en `tests/`, y con solo registrarlo se edita, se guarda, se envía y se lee.

**Tests rojos:** `exampleRoundTrip`, `exampleNeedsNoCoreChange`, `decodeNeverOverreads` (cada prefijo de cada vector, y 100 000 cadenas al azar con semilla fija, con ASan), `limits_data`, `formEditsEveryKind`, `formHasAccessibleNames`, `overrideWins`, `variableFieldOnPlugin`, `agentWithoutProtocolRefuses`, `fixturesUnchanged`, `idZeroKeepsItsEdge`, `scriptTrailer`, `newProtocolInAPort13Session` (la 1.3.0 ignora el id que no conoce: se comprueba lo que hace hoy el código, `common/streambase.cpp:146-155`).

**Commit:** `feat: protocol plugin contract with generated form and decoder`

### OST-511 a OST-518a y OST-518c: un protocolo o una familia cada una

**Archivos de cada una:** `common/protocols/<nombre>.{proto,h,cpp}`, `tests/data/protocols/<nombre>.json`, su línea en `common/protocolmanager.cpp`, `common/protocol.proto` (enum) y `common/CMakeLists.txt`, su fila en `tests/tst_protocols.cpp` y en `docs/next/PROTOCOLS.md`. Nada más: si hace falta tocar otro sitio, el contrato está mal y se corrige en él.

**Tests de cada una** (`tst_protocols`, por tabla; §27.4): `encode_data` (campos → bytes exactos del vector), `decode_data` (y vuelta: mismos campos), `malformed_data`, `truncated_data` (cada longitud menor), `limits_data`, `automaticFields_data` (longitud, checksum y siguiente), `mtu_data` (el aviso cuando la trama con túnel no cabe) y `tshark_data`: el tshark instalado lee la trama y sus campos coinciden. Ese es el juez independiente; se salta solo donde no hay tshark, y en la CI de `linux-release` lo hay.

| Tarea | Protocolo y norma | Campos | Lo que valida | Casos propios |
|---|---|---|---|---|
| **511** | **LLDP** (IEEE 802.1AB) | lista de TLV: tipo 7 bits, longitud 9 bits, subtipo, valor; plantilla con Chassis, Port, TTL, los opcionales y End | Chassis, Port y TTL los tres primeros y una vez; End al final, vacío; Chassis y Port de 2 a 256 bytes | TLV de 511 bytes; TLV de organización; EtherType `0x88CC` y destino `01:80:C2:00:00:0E` propuestos |
| **512** | **Extensiones IPv6** (RFC 8200; SRH, RFC 8754) | Hop-by-Hop y Destination (opciones con relleno automático), Routing (tipos 0, 2 y 4), Fragment | Hop-by-Hop solo justo detrás de IPv6; longitud en bloques de 8 | Hop-by-Hop es el id 0; con Routing, el checksum L4 usa el destino final; `Packet` ya se salta estas cabeceras (`common/packet.cpp:93-104`) |
| **513** | **MPLS** (RFC 3032, RFC 5462) | pila de etiquetas: label 20, TC 3, S 1, TTL 8 | S solo en la última; aviso con las etiquetas 0 a 15 | pila de 1, 3 y 16; EtherType `0x8847`; push, pop y swap son plantillas de streams, no una función |
| **514** | **VXLAN** (RFC 7348) | flags, VNI 24, reservados | bit I puesto; VNI de 24 bits | UDP 4789; MAC interior; checksum y longitud de las IP de dentro y de fuera; checksum UDP 0; el puerto de origen no debe salir igual al de destino: aviso |
| **515** | **Geneve** (RFC 8926) | versión, O, C, tipo, VNI, opciones TLV | opciones en múltiplos de 4, 252 bytes en total y 124 cada una; C si alguna es crítica | UDP 6081; `0x6558` con Ethernet dentro, EtherType con IP |
| **516** | **GTP-U** (3GPP TS 29.281) | versión, PT, E, S, PN, tipo, TEID, secuencia, N-PDU, extensiones | longitud sin los 8 primeros bytes; los 4 opcionales si hay E, S o PN; extensiones de 4 en 4 | UDP 2152; G-PDU 255 y Echo; se dice que no hay GTP-C |
| **517a** | **SCTP** (RFC 9260) | puertos, etiqueta de verificación, CRC32c y trozos con relleno | CRC32c; trozo de 4 bytes o más | la firma y la cola de trama cambian el CRC32c |
| **517b** | **PPP** (RFC 1661) y **PPPoE** (RFC 2516) | protocolo PPP; código, sesión, longitud y etiquetas | longitud; etiquetas solo en descubrimiento | `0x8863` y `0x8864`; aviso de MTU 1492 |
| **518a** | **DHCPv4** (RFC 2131, 2132) y **DHCPv6** (RFC 8415) | cabecera fija y opciones | galleta `63 82 53 63`; opción 53; longitud de cada opción | puertos 67/68 y 546/547; opción de relleno y de fin |
| **518c** | **DNS** (RFC 1035) | cabecera, preguntas y registros | recuentos; etiquetas de 63 y nombres de 255 | la lectura de nombres comprimidos corta los bucles; DNS sobre TCP con sus 2 bytes |

**Commit de cada una:** `feat: <protocol> protocol (crafting and decoding)`

### Cierre de 4C (Opus)
- [ ] Un stream de cada protocolo creado en la GUI real por UIA, guardado, reabierto y exportado con la CLI a PCAPNG; tshark lo lee sin avisos.
- [ ] En vivo, **con tu aprobación**: uno de cada por el loopback.
- [ ] `PROTOCOLS.md` dice de cada uno "se crea y se lee; no se emula". Permiso para push y PR.

---

# Entrega 4D: GUI e informes

### OST-529: test que construye el editor de streams entero (E42)

**Archivos:** crear `tests/streamdialogfixture.h` y `tests/tst_streamconfigdialog.cpp`; modificar `tests/CMakeLists.txt`. **Sin tocar `client/`**, salvo lo mínimo para poder enlazarlo.

**Tests** (retratan lo de hoy, bueno o malo, y pasan sobre el código sin cambiar): `openAndOkChangesNothing_data` (una fila por protocolo y por modo de longitud: tras OK, el stream es igual byte a byte), `prevNextKeepEdits`, `cancelKeepsOriginal`, `invalidRateBlocksOk`, `bitsPerSecRoundTrip`, `refusedStreamsDoNotOpen`.

**Commit:** `test: characterize the whole stream dialog`

### OST-530a: el editor abre y edita todo lo que el modelo sabe

**Archivos:** `client/streamconfigdialog.{cpp,ui}`, `client/variablefieldswidget.{cpp,ui}`, `client/streamchecks.h`, `client/ratecalc.h`, `common/protocol.proto`, `common/scenario.cpp`.

**Decisiones:**
- **Lista de longitudes:** una tabla de longitud y peso, con el porcentaje que resulta. **Lista de valores y repetición** en la tabla de campos variables. **Semilla** y **números de secuencia**, que hoy solo se ponen por escenario. `streamUsesEditorUnknownFeatures()` y su aviso desaparecen.
- **Bits/Sec recordado:** `rate_unit` dice en qué se escribió. La verdad sigue siendo `packets_per_sec`. Al cambiar la longitud con Bits/Sec elegido, se conservan los bits; un drone o una GUI 1.3.0 leen la tasa en paquetes, como hoy.
- Lo que el motor del puerto no sabe hacer sale desactivado y con su motivo, no escondido.

**Tests rojos:** `lengthListRoundTrip`, `valueListAndRepeatRoundTrip`, `seedAndSequenceRoundTrip`, `bitsPerSecIsRemembered`, `lengthChangeKeepsBits`, `unsupportedControlsSayWhy`, y todos los de OST-529 salvo `refusedStreamsDoNotOpen`, que se invierte.

**Commit:** `feat: length lists, value lists, repeat, seed and bit rate unit in the stream dialog`

### OST-531a: vista hexadecimal que lee un lector de pantalla (G35)

**Archivos:** crear `client/hexview.{h,cpp}`, `tests/tst_hexview.cpp`; sustituir `client/dumpview.*`.

**Decisiones:** un `QAbstractScrollArea` con `QAccessibleTextInterface` y `QAccessibleTableInterface`: cada fila se lee como desplazamiento, bytes y texto. Selección y copia con teclado, y resaltado de un tramo (`setHighlight(offset, length)`). Pinta solo lo visible; la comparten el editor y el visor.

**Tests rojos:** `accessibleRowText`, `keyboardSelection`, `highlightFollowsField`, `paintsOnlyVisibleRows` (10 MiB), `contrast_data` (seis temas), `oldDumpCasesStillPass`.

**Commit:** `feat: accessible hex view shared by the editor and the capture viewer`

### OST-530b: editor por capas (GUI-001)

**Archivos:** crear `client/layertreemodel.{h,cpp}`, `client/packettemplates.{h,cpp}`; modificar `client/streamconfigdialog.*`, `client/packetmodel.*`, `client/streamswidget.cpp`.

**Decisiones:**
- Una sola pestaña con tres partes: el árbol de capas (añadir, quitar, subir, bajar), el formulario de la capa y los bytes. Elegir un campo resalta sus bytes, y al revés. Sustituye a los botones por capa y a la lista "Advanced".
- Los errores de `validate()` y del motor salen en una lista con enlace al campo, sin bloquear lo que solo es raro.
- **Plantillas:** las de fábrica (Ethernet/IPv4/UDP, VXLAN, QinQ, LLDP…) y las del usuario, guardadas como `.ostm` en su carpeta de datos con `QSaveFile`; borrar una pregunta.
- **Intercambiar MAC e IP** de origen y destino en los streams elegidos (función de la 2.0).
- El brief lleva un boceto y `qt-ui-design` **antes** de escribir código.

**Tests rojos:** `treeEditsMatchOldDialog` (el mismo stream por los dos caminos, los mismos bytes), `fieldAndBytesSelectEachOther`, `issuesLinkToTheirField`, `templateRoundTrip`, `templateFileIsUntrusted`, `swapAddresses_data`, `wholeDialogByKeyboard`.

**Commit:** `feat: layer tree editor with linked bytes, issues and templates`

### OST-531b: visor de capturas (GUI-002, CAP-012)

**Archivos:** crear `client/captureviewer.{h,cpp,ui}`, `client/capturelistmodel.{h,cpp}`, `common/capture/captureindex.{h,cpp}`; modificar `client/portgroup.cpp` (View Capture; de paso, R-08: varios puertos).

**Decisiones:**
- Se lee con el lector Rust que ya hay. En memoria queda un índice de 24 bytes por paquete, y los bytes se leen al pintar. Tope: 50 millones de paquetes, que se dice al llegar.
- La disección es la de `decode()`: las capas nuevas y Ethernet, VLAN, IPv4, IPv6, TCP, UDP, ICMP y ARP, con lectores pequeños escritos para el visor. Lo demás, en bytes. **"Abrir en Wireshark" sigue estando.**
- Ir a una trama por su número o su hora. Filtro por puerto, dirección, protocolo, longitud y texto o bytes. Se calcula en un hilo que se puede cancelar.

**Tests rojos:** `memoryIsBounded` (captura grande de `make_corpus.py --large`), `openWhileFiltering`, `corpusDecodes_data`, `goToFrame`, `corruptCaptureShowsWhatItHas`, `twoPortsCapture`.

**Commit:** `feat: capture viewer with filter and search`

### OST-531c: editar una o varias capturas (CAP-011)

**Archivos:** crear `common/capture/captureedit.{h,cpp}`, `tests/tst_captureedit.cpp`; modificar `client/captureviewer.*`, `common/CMakeLists.txt`.

**Decisiones:** juntar por tiempo, recortar por número o por hora, quedarse con lo filtrado, quitar duplicados seguidos y cambiar el orden. Lee y escribe por lotes con el lector y el escritor Rust, sin cargar la captura entera. Siempre a un archivo nuevo: si el destino es una de las entradas, error. El escritor saca una sola interfaz y sin comentarios (`rust/crates/ost-capture/src/writer.rs:17`): capturas de tipos de enlace distintos no se juntan, y el error lo dice.

**Tests rojos:** `mergeByTime`, `differentLinkTypesRefused`, `sliceKeepsTimestamps`, `dedupe_data`, `reorder`, `outputNeverOverwritesInput`, `corruptInputLeavesNoFile`.

**Commit:** `feat: merge, slice, filter and deduplicate captures`

### OST-532: recuperar el trabajo (GUI-003)

**Archivos:** crear `client/sessionrecovery.{h,cpp}`, `client/sessiondiffdialog.{h,cpp,ui}`; modificar `client/mainwindow.cpp`, `client/portgroup.cpp`, `client/port.{h,cpp}`.

**Decisiones:**
- **Autoguardado** cada 60 s si algo cambió, con `QSaveFile`, en la carpeta de datos y con otro nombre: **nunca sobre el `.ossn` del usuario**. Uno por ventana, con el candado de `QLockFile`. Se borra al cerrar bien.
- Al arrancar tras una caída: "Recuperar", "Ver qué contiene" o "Descartar". Descartar mueve el archivo a `discarded/`, dice dónde queda y no lo borra nunca.
- **Al reconectar**, hoy lo de drone sustituye a lo local. Ahora, si el puerto tenía cambios sin aplicar o drone tiene otra cosa, se enseña la diferencia por stream y se elige lo local, lo de drone, o juntarlo (por GUID; un choque se pregunta). Sin cambios locales, como hoy.
- **Al abrir una sesión** (F-29), si drone niega los cambios de un puerto (reservado o enviando), lo del archivo no se olvida y un aviso visible dice qué puertos no se cargaron.
- Los tokens no están en el `.ossn` ni en el autoguardado.

**Tests rojos:** `reconnectKeepsUnappliedChanges`, `userFileNeverTouched`, `crashOffersRecovery`, `discardedIsKept`, `twoInstancesDoNotShare`, `diskFullKeepsTheLastGood`, `mergeConflictAsks`, `cleanReconnectAsksNothing`, `autosaveHasNoToken`, `refusedSessionPortIsNotForgotten`.

**Commit:** `feat: session autosave and merge after a reconnection`

### OST-534a: informes en PDF, CSV y JSON (ANA-010, ANA-012)

**Archivos:** crear `common/runreport.{h,cpp}`, `tests/tst_runreport.cpp`; modificar `cli/clicommands.cpp` (`report <run.json> -o <archivo.pdf|.csv>`), `runner/scenariorunner.cpp`, `client/portstatswindow.*`, `client/streamstatswindow.*` (Export), `controller/httpapi.cpp` si 4B está hecha.

**Decisiones:**
- El informe de una ejecución gana `report_version`, versiones de programa y drone, sistema, NIC, motor, escenario y su SHA-256, horas y, si se dan, los datos del equipo probado (`--dut`). Todo lo demás se deriva de ese JSON.
- **Pérdida multicast (ANA-010):** se espera una copia por puerto receptor declarado, y se dice cuántos eran.
- El PDF sale de HTML con `QTextDocument` y `QPdfWriter`, y lleva el aviso de §29.6. Todo texto pasa por `toHtmlEscaped()`, sin recursos externos. En el CSV, una celda que empieza por `=`, `+`, `-` o `@` lleva `'` delante, salvo los números.
- El Controller da JSON y CSV; el PDF lo hacen la CLI y la GUI.

**Tests rojos:** `csvColumns`, `csvFormulaNeutralized_data`, `htmlEscaped`, `pdfHasEveryTable`, `multicastExpectedCopies`, `oldRunJsonStillReads`, `rawCountersPresent`.

**Commit:** `feat: run reports in PDF, CSV and JSON`

### OST-533a: escenarios con pasos y comprobaciones (formato, versión 2)

**Archivos:** `common/scenario.{h,cpp}`, `runner/scenariorunner.cpp`, `docs/next/SCENARIO_FORMAT.md`, `tests/tst_scenario.cpp`, `tests/tst_cli.cpp`.

**Produce:** en el JSON, `"version": 2` con `"steps"`: `{"start": [puertos]}`, `{"wait_seconds": n}`, `{"wait_done": [puertos]}`, `{"stop": [puertos]}`, `{"capture_start": [puertos]}`, `{"capture_stop": [puertos], "save": "nombre.pcapng"}` (nombre sin carpeta, junto al informe, y nunca pisa uno que exista), y `"assertions"`: `{"metric": "loss_percent", "stream": 101, "op": "<=", "value": 0.1}`. En `Scenario`, `QList<ScenarioStep> steps; QList<ScenarioAssertion> assertions;`.

**Decisiones:** la versión 1 sigue valiendo y se guarda igual. 1000 pasos y 1000 comprobaciones; la espera total, dentro de `--timeout`. Sin bucles ni expresiones: es un documento, no un lenguaje. Una comprobación que no se cumple da el código de salida nuevo **6** y `assertion_failed`, y el informe sale completo. Una métrica sin muestras es un fallo, no un aprobado.

**Tests rojos:** `version1Unchanged`, `stepsRunInOrder`, `assertion_data` (cada métrica y operador), `missingMetricFails`, `failedAssertionExits6`, `errorMidwayStopsEverything`, `limits_data`.

**Commit:** `feat: scenario version 2 with steps and assertions`

### OST-533b: constructor de escenarios (GUI-004)

**Archivos:** crear `client/scenariobuilder.{h,cpp,ui}`, `client/scenariomodel.{h,cpp}`; modificar `client/mainwindow.*` (menú).

**Decisiones:** una lista ordenada de pasos con su formulario, sobre los puertos y streams abiertos; importa y exporta el mismo JSON que la CLI. Valida con `validateScenario()` mientras se edita. Ejecutar usa `ScenarioRunner` en un hilo, con progreso y cancelar. Avisa de que los puertos se sustituyen antes de tocarlos.

**Tests rojos:** `exportEqualsCliInput`, `importUnknownKeysReported`, `runShowsProgressAndCancels`, `busyPortAsksFirst`, `builderByKeyboard`.

**Commit:** `feat: scenario builder`

### OST-534b: gráficas en vivo (ANA-011)

**Archivos:** crear `client/dashboardwidget.{h,cpp}`, `client/timeseries.h`; modificar `client/mainwindow.cpp` (dock tabificado con `statsDock`; `kMainWindowLayoutVersion` a 5).

**Decisiones:** tasa TX y RX, pérdida y latencia por puerto o stream, con las estadísticas que la GUI ya pide cada segundo: ninguna llamada nueva. Enseña también el motivo del último fallo de envío (`tx_error`), que la GUI recibe y hoy no muestra. 600 puntos por serie, 16 series. Dibujo con `QPainter`: ni Qt Charts ni otra dependencia. Media de 1, 5 o 10 s. Cada serie se distingue por color, trazo y etiqueta, y una tabla da los mismos números a un lector de pantalla. El brief pasa por la skill `dataviz`.

**Tests rojos:** `ringKeepsLast600`, `smoothing_data`, `noExtraRpc`, `counterResetIsNotASpike`, `tableMatchesChart`, `contrast_data`, `hiddenDockDoesNoWork`.

**Commit:** `feat: live dashboard`

### OST-535: benchmark con el procedimiento de §29.5

**Archivos:** crear `runner/benchmark.{h,cpp}`, `tests/tst_benchmark.cpp`, `docs/next/BENCHMARK_PROCEDURE.md`; modificar `cli/clicommands.cpp`, `tests/fakedrone.h` (un equipo falso con capacidad y pérdida).

**Produce:** `ostinato-cli benchmark --scenario base.json --procedure throughput|latency|loss|back-to-back --sizes 64,128,256,512,1024,1280,1518 --duration 60 --repeat 3 --report salida.json`.

**Decisiones:** los ocho pasos de §29.5: comprobar enlaces y puertos libres, reservarlos, calentamiento, tamaños y cargas, búsqueda binaria con criterio de parada explícito, repetir lo dudoso, guardar lo bruto y limpiar. Pérdida por números de secuencia, no por contadores. **Si el TX no llega a la tasa pedida, el punto se marca como límite del generador, no del equipo.** Un aviso obligatorio: "procedimiento inspirado en RFC 2544; no acredita conformidad". Cancelar deja un informe parcial válido.

**Tests rojos:** `findsTheCapacityOfTheFakeDut_data`, `noisyDutIsRepeated`, `generatorLimitIsNotDutLimit`, `cancelLeavesPartialReport`, `cleansUpOnEveryExit_data`, `neverSaysCompliant`.

**Commit:** `feat: benchmark procedures in ostinato-cli`

### Cierre de 4D (Opus)
- [ ] La app real, por UIA, en los seis temas y a 100 % y 200 % de escala: crear, guardar, matar y recuperar, exportar.
- [ ] En vivo, **con tu aprobación**: un escenario con pasos y un benchmark corto en el loopback (sirve para ver el procedimiento, no para medir nada).
- [ ] Documentos y README al día. Permiso para push y PR.

---

# Entrega 4E: emulación

**Común a todas** (`server/emulation/`): un reloj inyectable y una sola cola de temporizadores por puerto, el filtro de captura generado según lo que haya activo, y multicast entregado solo a quien está apuntado. Lo que llega de la red se lee con los `decode()` de 4C. **Nadie contesta más de lo que recibe:** tope de respuestas por segundo y por dispositivo, y nunca a una dirección de broadcast o multicast como si fuera un equipo. Lo que la emulación envía por su cuenta (BFD, DHCP, rutas) pasa por la lista de destinos de OST-507a.

### OST-519: grupos de dispositivos ampliados (PRO-012; R-05, R-06)

**Archivos:** `common/emulproto.proto`, `server/devicemanager.*`, `server/device.*`, `client/devicegroupdialog.*`, `client/streamswidget.cpp`, `tests/tst_devicemanager.cpp`.

**Decisiones:** varias subredes por grupo; MAC distinta en cada VLAN (`unique_per_vlan`; hoy se repite, `server/devicemanager.cpp:489-505`); QinQ con su TPID en la GUI; contadores por grupo. Un grupo que chocaría con otro se rechaza entero y dice con quién, en vez de saltarse dispositivos en silencio (`:515-519`). El prefijo por defecto pasa a `2001:2::/48` (R-05) y el broadcast IPv4 no se resuelve por ARP (R-06). **Streams sin ruta en gris:** un stream cuya puerta de enlace no resuelve sale atenuado y con un icono y su motivo, no solo por color.

**Tests rojos:** `subnets_data`, `uniqueMacPerVlan`, `qinqReplies`, `collisionRefusesWholeGroup`, `deleteFreesEverything`, `ipv4BroadcastMac`, `unreachableStreamShown`, `oldSessionSameDevices`.

**Commit:** `feat: device groups with several subnets, unique MACs per VLAN and QinQ`

### OST-522: host IGMP y MLD (R-10)

**Archivos:** crear `server/emulation/{emulationtimers.h,multicasthost.*}`; modificar `common/emulproto.proto`, `server/pcapport.cpp` (filtro), `server/devicemanager.cpp`, `client/devicegroupdialog.*`.

**Decisiones:** IGMPv2 y v3 (RFC 3376) y MLDv1 y v2 (RFC 3810): unirse, dejar, responder a preguntas con espera al azar (con semilla) y fuentes incluidas o excluidas. 1024 grupos por dispositivo. Una pregunta con respuesta inmediata a miles de dispositivos se reparte en el tiempo, nunca de golpe.

**Tests rojos:** `joinSendsReport`, `queryAnswered_data` (v2, v3, general, de grupo, de fuente), `leave`, `queryStormIsBounded`, `truncatedQuery_data`, `mldChecksum`.

**Commit:** `feat: IGMP and MLD host emulation`

### OST-520: BFD (PRO-008)

**Archivos:** `common/protocols/bfd.*` (con las reglas de OST-511), `server/emulation/bfdsession.*`, `common/emulproto.proto`, GUI de grupos.

**Decisiones:** crear paquetes (RFC 5880: 24 bytes, UDP 3784, TTL 255) y, aparte, sesiones de un salto (RFC 5881) en modo asíncrono: estados Down, Init y Up, negociación de intervalos, multiplicador y paro con motivo. Intervalo mínimo de 50 ms: Windows no da para menos, y se dice. Un paquete con TTL distinto de 255 o discriminador desconocido se tira. Sin autenticación ni modo de demanda: se rechaza y se dice.

**Tests rojos:** `stateMachine_data` (cada transición del RFC), `detectTimeout`, `jitter`, `wrongTtlIgnored`, `twoEmulatedPeersComeUp` (dos dispositivos unidos en memoria), `floodDoesNotDelayTimers`.

**Commit:** `feat: BFD packets and single-hop sessions`

### OST-518b: DHCPv4, cliente y servidor (PRO-007)

**Archivos:** `server/emulation/{dhcp4client.*,dhcp4server.*}`, `common/emulproto.proto`, GUI de grupos.

**Decisiones:** cliente completo (descubrir, pedir, renovar, soltar) cuya dirección pasa a ser la del dispositivo; servidor con un rango de 65 536 como mucho y opciones 1, 3, 6, 51 y 54. **El servidor va apagado, avisa de que puede interferir con la red y contesta solo a los dispositivos de la lista o a las VLAN del grupo**: un servidor DHCP de más deja sin red a quien esté conectado. DNS se queda en crear paquetes.

**Tests rojos:** `leaseLifecycle` (cliente contra servidor en memoria), `renewAndRebind`, `poolExhausted`, `nakRestarts`, `serverIgnoresStrangers`, `serverOffByDefault`, `malformedOptions_data`.

**Commit:** `feat: DHCPv4 client and server emulation`

### OST-521: OSPF y BGP con FRR (PRO-009; solo si apruebas D9)

**Archivos:** crear `server/emulation/{frrconfig.*,frrrouter.*}`, `tests/data/frr/fake/`, `docs/next/ROUTING_EMULATION.md`; modificar `common/emulproto.proto`, `server/settings.h` (`Engines/FRR/Path`).

**Decisiones:**
- Solo Linux, y solo si `drone.ini` dice dónde está FRR: ninguna RPC elige una ruta ni manda texto de configuración. `frrconfig` escribe el archivo a partir de números y direcciones validados.
- Un espacio de red por router, con una interfaz macvlan sobre el puerto. Los programas corren con `ExternalJob` y se lanzan `zebra`, `ospfd`, `ospf6d` o `bgpd`, según lo pedido.
- Sesiones OSPFv2, OSPFv3 y BGP IPv4 e IPv6, y rutas anunciadas por rango (100 000 como mucho). El estado se lee con `vtysh -c "… json"`.
- **Limpieza:** al parar, al morir drone y al volver a arrancar, no queda ningún espacio de red ni interfaz nuestros. Llevan el prefijo `ost-` y el uuid del trabajo, y solo se borra lo que casa con los dos.
- Necesita root o `CAP_NET_ADMIN`. Sin él, el error dice qué falta.

**Tests rojos** (con el FRR falso): `configFromValuesOnly`, `hostileNameNeverInConfig`, `neighborUpIsReported`, `stopCleansEverything`, `restartCleansLeftovers`, `foreignNamespaceUntouched`, `noPrivilegeSaysWhy`.
**Con tu `sudo` en WSL:** dos routers en dos espacios de red, vecindad arriba, rutas recibidas y nada al limpiar.

**Commit:** `feat: OSPF and BGP emulation with an external FRR`

### Cierre de 4E y de la fase (Opus)
- [ ] En vivo, **con tu aprobación**: ARP, IGMP y BFD en el loopback o en espacios de red de WSL.
- [ ] Lo que queda para el laboratorio, escrito en `RELEASE_CHECKLIST.md`: interoperar con routers reales, TRex y MoonGen reales, benchmark real.
- [ ] `FINDINGS-1.3.0.md`, `SECURITY_MODEL.md`, `ARCHITECTURE.md` y este plan al día. Permiso para push y PR.

---

## Qué necesito de ti y cuándo

| Cuándo | Qué |
|---|---|
| Ahora | D1 a D10, o "apruebo" |
| En 4A | el ADR-0006 y los briefs de OST-505, 507a, 507b y 507c; una prueba en vivo |
| Antes de OST-502b | permiso para descargar los dos módulos de Qt en Windows y en WSL |
| En 4B | los briefs marcados; una prueba en vivo |
| En 4C | el ADR-0007 y el brief de OST-510b; una prueba en vivo |
| En 4D | el brief de OST-532; una prueba en vivo; teclado o ratón sintéticos, solo si UIA no llega |
| En 4E | los briefs, y para OST-521 la instalación de `frr` con `sudo` |
| Al cerrar cada entrega | push y PR; la fusión, siempre tuya |

## Verificación

```powershell
cmake --build --preset msvc-release
ctest --preset msvc-release
ctest --preset msvc-debug
```
En WSL: `ctest --preset linux-release`, `linux-clang-release` y `linux-asan --timeout 900 -j 2`. Los lentos, en segundo plano y de uno en uno.

**La fase está aceptada cuando:** cada tarea tiene su PASS y su entrada en el log; ctest está en verde en las cinco configuraciones y en la CI; los fixtures de la 1.3.0 no han cambiado; una GUI 1.3.0 sigue hablando con este drone; `SECURITY_MODEL.md` no tiene ninguna fila "Phase 4" sin resolver o sin decir por qué; y cada comprobación en vivo está anotada, incluidas las que no se hicieron.

## Riesgos

| Riesgo | Qué lo contiene |
|---|---|
| La fase es muy grande (44 tareas) | cinco entregas que sirven por sí solas; se puede parar tras cada una |
| Qt HTTP Server no está hecho para Internet | `127.0.0.1` por defecto, TLS y clave fuera de ahí, límites puestos a mano, proxy recomendado |
| Una carrera en las reservas deja tráfico sin dueño | orden de cerrojos escrito, test dedicado y revisión de seguridad |
| Rehacer el editor rompe streams que hoy se abren bien | OST-529 antes, y comparación byte a byte entre el camino viejo y el nuevo |
| El contrato de protocolos se queda corto al llegar a uno raro | LLDP (listas) y extensiones IPv6 (id 0, orden) van los primeros: si falla, falla pronto |
| Los vectores de prueba los escribe quien escribe el código | tshark lee cada trama por su lado |
| La Fase 3 se fusiona con cambios | merge local y ctest antes de seguir |
| La máquina se satura con cinco configuraciones | en serie y en segundo plano |

## Fuera de esta fase

- Todo el laboratorio (OST-701 a 710) y lo que solo él valida.
- Motores nuevos (AF_XDP, DPDK propio), R5 y R6 (más Rust), y migrar los protocolos de hoy al contrato.
- F-14 (buscar y sustituir dentro de un protocolo doble, `common/streambase.cpp:732`), F-09 (parcial), R-01, R-02 y R-11: siguen abiertos en `FINDINGS-1.3.0.md`.
- Un tope de streams por puerto: hoy no lo hay (`server/myservice.cpp:381-442`), y un cliente con token puede llenar la memoria de drone a base de streams. Ponerlo cambiaría sesiones grandes que hoy funcionan; se anota en `SECURITY_MODEL.md`.
- El almacén de claves del sistema (ADR-0003, mejora 6), OAuth, mTLS, y el paquete de Linux.
- Release, NuGet y PyPI: cuando acabe el proyecto.
