# Brief de implementación — OST-020: drone en el adaptador de loopback de Npcap

- **Plan:** Ostinato Next Plan Maestro, Fase 1, Tarea 20 (puntos A4, B5, B6 y B7 de "Mejoras pendientes").
- **Riesgo (§34.7):** medio. Toca la elección del camino de envío en Windows, el filtro de las estadísticas de RX, el filtro de las capturas y el filtro de interfaces. Sin cambios de protocolo ni dependencias nuevas.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `4506700`.
- **Decisiones del usuario (2026-12-06):**
  - "Paquete a paquete en loopback (Recomendado)";
  - "Excluir en todos los puertos (Recomendado)";
  - "Nombre o descripción (Recomendado)";
  - "Sí, en loopback (Recomendado)" para la prueba en vivo, que hace Opus.

## Objetivo
drone funciona bien en el adaptador de loopback de Npcap (`\Device\NPF_Loopback`, descripción "Adapter for loopback traffic capture", enlace DLT_NULL):
- las estadísticas de RX llevan su filtro BPF;
- los streams sin Signature se envían de verdad;
- `PortList` acepta el nombre del adaptador;
- ninguna captura de drone recoge su propio tráfico RPC.

## Comportamiento actual (evidencia del scout, comprobada por Opus)
- **B5, filtro de las estadísticas de RX:** `server/pcaprxstats.cpp:56-82` construye el filtro antes de abrir el dispositivo y sin consultar el tipo de enlace:
  - `(ether[len - 4:4] == 0x1d10c0da)`, más la exclusión de `icmp` y de cuatro `(vlan and icmp)` idénticos (`:68-71`, `:77-80`);
  - Linux antepone la exclusión (`:64-72`) y Windows la añade al final (`:73-81`);
  - `Internal/RxStatsFilter` sustituye la cadena entera (`:84-87`, clave en `server/settings.h:51`);
  - si `pcap_compile` falla, se registra y el hilo sigue sin filtro (`:121-134`).
  En el loopback (DLT_NULL), el log de OST-012b dice `\Device\NPF_Loopback: error compiling filter: no VLAN support for BSD loopback`, y drone recibe todo el tráfico local. En ese mismo dispositivo, el filtro de `PcapTxTtagStats` (`pcap-filter: (ether[len - 4:4] == 0x1d10c0da) and (ether[len - 5:1] == 0x23)`) sí compiló: `ether[...]` y `len` valen en DLT_NULL. En `server/` no hay ninguna llamada a `pcap_datalink`.
- **B6, envío por cola en Windows:**
  - `server/pcaptxthread.cpp:330` usa `pcap_sendqueue_transmit` si `seq->usecDuration_ <= long(1e6) && firstTtagPkt_ < 0`, es decir, sin ningún stream con Signature en el puerto;
  - el loopback rechaza la cola: `send queue partly sent (0 of 149688 bytes) ... Error queueing packets: Solicitud no compatible.  (50)` (logs de OST-012), y Sent Frames se queda en 0 (OST-017);
  - el camino paquete a paquete (`sendQueueTransmit`, `:494-621`) sí funciona en el loopback (OST-012b, con la T-Tag);
  - el hilo recibe su handle en `PcapTxThread::PcapTxThread` (`:49`, propio) y en `PcapTxThread::setHandle` (`:229-235`, el de `monitorRx_`, que pasa `server/pcapport.cpp:72`).
- **B7, `PortList`:**
  - en Windows se compara solo con `device->description` (`server/portmanager.cpp:83-87`), que `GetPortList` sustituye por el alias de la conexión cuando puede (`:178-206`);
  - en Linux y BSD, con `device->name`;
  - es un comodín de shell sobre el nombre entero, que distingue mayúsculas (`:247-288`);
  - en OST-012, `Include=*NPF_Loopback` no funcionó y `Include=Adapter for loopback traffic capture` sí;
  - el `README.md` no menciona `PortList`.
- **A4, capturas:**
  - `PcapPort::PortCapturer::run()` (`server/pcapport.cpp:407-491`) abre el dispositivo y vuelca todo con `pcap_dump`, sin ningún filtro;
  - en el loopback recoge el RPC entre la GUI y drone (OST-012b), con el token en claro si lo hay (ADR-0003 `:83-84`, opción "por evaluar" en `:109`);
  - el puerto RPC es `appParams.servicePortNumber()` (`server/params.h:31`, `:44`; por defecto 7878, `-p` lo cambia).
- **Tests:** ninguno cubre `PcapRxStats`, la elección de la cola, `PortCapturer` ni `filterAcceptsPort`. `tst_droneparams` ya enlaza `ostpcap` (`tests/CMakeLists.txt:106-113`).

## Comportamiento deseado e interfaces
Funciones puras nuevas, en dos headers nuevos con la cabecera GPL del repo.

**1. `server/pcapfilters.h`**, que incluye `<pcap.h>` (o el header pcap que ya use `server/`) y `<QString>`:
- `QString rxStatsFilterExpression(int linkType, quint32 signMagic)`. Es el filtro por defecto de las estadísticas de RX:
  - para `DLT_EN10MB` devuelve exactamente la cadena de hoy, con la misma variante por plataforma. Así nada cambia en Ethernet, y un test compara la cadena;
  - para cualquier otro tipo de enlace, la misma expresión sin las alternativas `vlan`. En Windows es `(ether[len - 4:4] == 0x1d10c0da)and not (icmp)`; en Linux, `not (icmp) and (ether[len - 4:4] == 0x1d10c0da)`.
- `bool sendQueueSupported(int linkType)`: devuelve `false` para `DLT_NULL` y `true` para el resto.
- `QString rpcCaptureExcludeFilter(int rpcPort)`: devuelve `not (tcp port <rpcPort>)`.

**2. `server/portlistfilter.h`**, que usa solo Qt Core:
- `bool portListAccepts(const QStringList &include, const QStringList &exclude, const QStringList &names)`. Hace lo mismo que `PortManager::filterAcceptsPort` (`server/portmanager.cpp:247-288`), con el mismo comodín (`wildcardToRegularExpression` con `NonPathWildcardConversion`), pero sobre varios nombres:
  - un include vacío, o con una sola cadena vacía, lo acepta todo;
  - si no, un patrón de include tiene que coincidir con alguno de los nombres;
  - después, un patrón de exclude que coincida con alguno de los nombres lo rechaza.
  Un nombre nulo o vacío no coincide con ningún patrón no vacío.

**Integración**
- `server/pcaprxstats.cpp`:
  - el filtro se construye después de `pcap_open_live`, con `rxStatsFilterExpression(pcap_datalink(handle_), SignProtocol::magic())`;
  - `Internal/RxStatsFilter` sigue ganando;
  - el `qDebug("RxStats Filter: %s")` muestra el filtro que se usa;
  - la `bpf_program` se libera con `pcap_freecode` cuando se compiló.
- `server/pcaptxthread.cpp` y `.h`:
  - miembro `bool sendQueueUsable_`, que se fija con `sendQueueSupported(pcap_datalink(handle_))` cada vez que cambia `handle_` (`:49` y `setHandle`). Con un handle nulo es `false`;
  - la condición de `:330` pasa a `sendQueueUsable_ && seq->usecDuration_ <= long(1e6) && firstTtagPkt_ < 0`;
  - un `qDebug` cuando el enlace no admite la cola. Lo demás del bucle no cambia.
- `server/pcapport.cpp`:
  - en `PortCapturer::run()`, después de abrir el dispositivo y antes de `pcap_dump_open`, se compila y se aplica `rpcCaptureExcludeFilter(appParams.servicePortNumber())`, y luego `pcap_freecode`;
  - si compilar o aplicar el filtro falla, `qWarning` con el dispositivo y el error de pcap, y la captura sigue sin filtro, como hoy.
- `server/portmanager.cpp`:
  - `filterAcceptsPort` recibe el nombre y la descripción y llama a `portListAccepts` con los patrones de `drone.ini`;
  - en Windows, `names = {name, description}`; en Linux y BSD, `{name}`, como hoy;
  - el `qDebug` de rechazo no cambia.

**Documentación**
- `README.md`, junto a las demás claves de `drone.ini` (líneas 34-37): un punto nuevo sobre `PortList`:
  - `Include=` y `Exclude=` bajo `[PortList]`, comodines de shell que distinguen mayúsculas, contra el nombre `\Device\NPF_{...}` o la descripción (el alias de la conexión) en Windows, y contra el nombre en Linux;
  - el ejemplo del loopback: `Include=Adapter for loopback traffic capture` o `Include=*NPF_Loopback`;
  - en el loopback, drone envía paquete a paquete;
  - ninguna captura de drone recoge su propio puerto RPC (`not (tcp port <puerto>)`), así que tampoco el tráfico de prueba que use ese puerto TCP.
- `docs/next/SECURITY_MODEL.md`:
  - una fila nueva en la tabla de superficie de ataque: las capturas excluyen el puerto RPC de drone (A4), con citas `ruta:línea`;
  - en la tabla "Other keys of `drone.ini`", la fila de `PortList` y la fila de la allowlist de interfaces de los controles (nombre o descripción en Windows, con las citas nuevas), y la fila de `Internal/RxStatsFilter` (el filtro por defecto depende del tipo de enlace);
  - las citas que el cambio desplace en ese documento.

## Alcance permitido
- `server/pcapfilters.h` y `server/portlistfilter.h` (nuevos).
- `server/pcaprxstats.cpp`, `server/pcaptxthread.cpp`, `server/pcaptxthread.h`, `server/pcapport.cpp`, `server/portmanager.cpp` y `server/portmanager.h` (si cambia la firma de `filterAcceptsPort`).
- `server/CMakeLists.txt`, solo para listar los headers nuevos si hace falta.
- `tests/tst_pcapfilters.cpp` y `tests/tst_portlistfilter.cpp` (nuevos) y `tests/CMakeLists.txt`.
- `README.md` y `docs/next/SECURITY_MODEL.md`: lo descrito.

## Fuera de alcance
- Otros adaptadores que rechacen la cola: no se cambia a paquete a paquete tras un fallo.
- Las cuatro alternativas `vlan` redundantes del filtro Ethernet: se quedan tal cual.
- Qué hace Windows con las tramas Ethernet que drone envía a un adaptador DLT_NULL: no se verifica ni se cambia.
- El filtro de `PcapTxTtagStats` y el de `EmulationTransceiver`.
- Dar al usuario un filtro de captura propio por RPC (cambiaría el `.proto`).
- ADR-0003, `ARCHITECTURE.md`, `FINDINGS-1.3.0.md` y los demás briefs.

## Interfaces y compatibilidad
- **Protobuf, sesiones y RPC:** sin cambios.
- **Ethernet:** el filtro de RX, la elección de la cola y `PortList` (en Linux, y en Windows con patrones que ya coincidían con la descripción) no cambian.
- **Cambia a propósito:**
  - en el loopback (DLT_NULL), RX lleva filtro y la TX va paquete a paquete;
  - las capturas ya no contienen el TCP del puerto RPC de drone, en ningún puerto;
  - en Windows, un patrón de `PortList` que coincida con el nombre `\Device\NPF_...` ahora cuenta.
- **Linux:** `pcap_datalink` existe en libpcap. `sendQueueSupported` solo se usa en Windows (`#ifdef Q_OS_WIN32`); si no se usa en Linux, no debe dar un aviso de función sin usar (es `inline` en el header).

## Dependencias y licencia
- Ninguna nueva.

## Tests (TDD: escribirlos primero y verlos fallar)
**`tests/tst_pcapfilters.cpp`** (`LIBS ostpcap Qt6::Core`, `INCLUDES server`)
- `ethernetFilterUnchanged`: `rxStatsFilterExpression(DLT_EN10MB, 0x1d10c0da)` es exactamente la cadena de hoy en la plataforma del build. Se copia literal de `server/pcaprxstats.cpp:56-82`.
- `nullLinkFilterHasNoVlan`: para `DLT_NULL` no contiene `vlan`, empieza o acaba igual que la de Ethernet en la firma, y contiene `not (icmp)`.
- `sendQueueByLinkType`: `DLT_NULL` da `false`; `DLT_EN10MB` da `true`.
- `rpcExcludeFilter`: con 7878 da `not (tcp port 7878)`, y con 7879, `not (tcp port 7879)`.
- **Compilación con libpcap real:** con `pcap_open_dead(linkType, 65535)` y `pcap_compile`, sin red:
  - `filtersCompile`, datos `null` y `ethernet`: el filtro de RX de cada tipo de enlace y el de exclusión del RPC compilan en `DLT_NULL` y en `DLT_EN10MB`;
  - `vlanFilterNeedsEthernet`: el filtro de Ethernet no compila en `DLT_NULL`, y el error de `pcap_geterr` contiene `VLAN`. Es el rojo que explica el cambio.
  En Windows, `wpcap.dll` se carga de forma diferida desde `System32\Npcap`. `initTestCase` apunta allí la búsqueda de DLL, como `useNpcapDllDirectory()` en `server/drone_main.cpp:45-53`, y comprueba con `LoadLibraryW(L"wpcap.dll")` que está. Si no está (la CI de Windows no tiene el runtime de Npcap), los tests de compilación hacen `QSKIP` con el motivo. Los demás tests no llaman a pcap.
**`tests/tst_portlistfilter.cpp`** (`LIBS Qt6::Core`, `INCLUDES server`): `accepts`, dirigido por datos, con estos casos:
- include vacío y exclude vacío, con `{"\\Device\\NPF_Loopback", "Adapter for loopback traffic capture"}`: acepta;
- include `{""}`: acepta;
- include `{"*NPF_Loopback"}` con los dos nombres: acepta. Con solo la descripción (la regla de hoy en Windows), rechaza;
- include `{"Adapter for loopback traffic capture"}`: acepta;
- include `{"adapter for loopback*"}`: rechaza, porque distingue mayúsculas;
- include `{"*"}` y exclude `{"*Loopback*"}`: rechaza;
- include `{"Ethernet"}` con `{"\\Device\\NPF_{GUID}", "Ethernet"}`: acepta. Con `{"\\Device\\NPF_{GUID}", "Ethernet 2"}`: rechaza;
- nombres con una descripción vacía: no fallan, y un patrón no vacío no coincide con la cadena vacía.

**Regresión**
- `cmake --build --preset msvc-release` y `ctest --preset msvc-release` en verde, con 25 tests (23 más los dos nuevos);
- en WSL, `cmake --build --preset linux-release` y `ctest --preset linux-release` en verde. En Linux, los tests de compilación con libpcap se ejecutan, no se saltan;
- sin avisos nuevos.

## Prueba en vivo (la hace Opus, aprobada: "Sí, en loopback (Recomendado)")
Instalación en `out/live-test/ost020`, `PortList/Include` de solo loopback y drone con `-a 127.0.0.1 -d`:
1. **Arranque y RX:**
   - el log de drone no tiene `error compiling filter` en `\Device\NPF_Loopback`;
   - `RxStats Filter:` muestra el filtro sin `vlan` al activar las estadísticas por stream.
2. **TX sin Signature:** un stream de 50 paquetes a 10 paquetes/s.
   - Sent Frames sube 50 (antes se quedaba en 0);
   - el log no tiene `send queue partly sent`.
3. **Captura:** captura en el puerto durante la TX, con la GUI conectada por RPC. Se para la captura y se analiza el archivo que vuelca drone (`cap file = ...` en el log).
   - hay paquetes;
   - ninguno es TCP con puerto 7878 (análisis del pcap con un script, sin herramientas nuevas).
4. **TX con Signature y estadísticas por stream:** un stream con Signature y Fetch Stream Stats. El Tx del stream sube como en OST-012b, y la GUI no cae.
5. **`PortList` por nombre:** con `Include=*NPF_Loopback`, el puerto de loopback aparece.

## Criterios de aceptación
- [ ] Los tests nuevos fallan antes de implementar (rojo) y pasan después.
- [ ] El filtro Ethernet, la cola en Ethernet y `PortList` en Linux no cambian (tests).
- [ ] Build y `ctest` en verde en Windows y WSL, con el número de tests; sin avisos nuevos.
- [ ] `README.md` y `SECURITY_MODEL.md` con citas comprobadas.
- [ ] Ningún archivo fuera del alcance. Archivos nuevos en LF y ASCII, con la cabecera GPL.
- [ ] Comandos exactos y resultados reales en el informe.

## Riesgos y rollback
- **Un DLT distinto de Ethernet y de DLT_NULL** (si algún día drone abre uno) recibiría el filtro sin `vlan`. Sin `vlan`, la expresión compila en cualquier enlace con IP; si no compila, se registra y se sigue sin filtro, como hoy.
- **Excluir el puerto RPC** oculta el tráfico de prueba que use ese puerto TCP. Queda documentado.
- **Aceptar también el nombre en `PortList`** puede incluir o excluir un puerto que antes no coincidía. Solo pasa si un patrón coincide con `\Device\NPF_...`.
- **Rollback:** `git revert` del commit.

## Resultados
**Implementer (Sonnet), una ronda** (se cortó por el límite de uso y siguió el mismo agente)
- **Rojo:** `cmake --build --preset msvc-release --target tst_pcapfilters tst_portlistfilter` falló con `fatal error C1083`, porque no existían `pcapfilters.h` ni `portlistfilter.h`. `vlanFilterNeedsEthernet` deja escrito el fallo real: el filtro de Ethernet no compila en DLT_NULL (`no VLAN support for BSD loopback`).
- **Verde:**
  - `tst_pcapfilters`, 9 casos, y `tst_portlistfilter`, 21, sin `SKIP`, en Windows y en WSL;
  - `ctest` 25/25 en los dos.
- **Cambios:** los del alcance. `server/CMakeLists.txt` no hizo falta, porque los headers son inline.
- **Fuera del worktree:** el implementer dejó tres archivos de trabajo (un log de build y dos salidas de tests), y el control de seguridad le impidió borrarlos. No están en git; se avisa al usuario.

**Revisión de Opus: PASS**
- **Diff leído entero:**
  - nada fuera del alcance;
  - `git diff --check` limpio;
  - sin datos personales;
  - archivos nuevos en LF y ASCII, con la cabecera GPL.
- **Filtro Ethernet:** la cadena del test es la de `HEAD:server/pcaprxstats.cpp`, carácter a carácter, en las dos variantes de plataforma.
- **Ejecutado por Opus:**
  - `cmake --build --preset msvc-release`, tras actualizar la fecha de los 6 `.cpp` tocados (13 pasos de ninja): exit 0. Los únicos avisos son los C4273 de la línea base en `server/portmanager.cpp:41` y `:43`, que bajan una línea (antes `:40` y `:42`) por el `#include` nuevo;
  - `ctest --preset msvc-release`: 25/25;
  - `tst_pcapfilters` ejecutado directamente: 9 passed, 0 skipped, y `pcap_geterr` da `no VLAN support for BSD loopback`;
  - WSL: `cmake --build --preset linux-release` y `ctest --preset linux-release`: 25/25.
- **qt-cpp-review:**
  - **Linter** sobre los 10 archivos tocados. En líneas nuevas solo da VAR-3 en `server/pcaptxthread.h:91` (`bool sendQueueUsable_{false};`), el mismo estilo que los miembros vecinos (`:99-117`). Lo demás ya existía: VAR-3 en esos miembros y DEP-4 (`foreach`) en `server/portmanager.cpp:117-139`.
  - **Limpieza:** el cambio quita dos `foreach` y dos `goto`.
  - **Hilos:** `PortCapturer::run()` lee `appParams.servicePortNumber()`, un entero que se fija al arrancar, antes de crear los hilos.
  - **Memoria:** `pcap_freecode` libera ahora el programa BPF de RX, que antes se perdía, y el de las capturas.
- **security-review:**
  - los filtros BPF se construyen con un entero (el puerto) y la constante de la firma, sin entrada del usuario. `Internal/RxStatsFilter` sigue como antes (R-11);
  - los patrones de `PortList` vienen de `drone.ini` y pasan por `wildcardToRegularExpression`, que escapa los demás caracteres;
  - las capturas ya no guardan el RPC, ni el token en claro si lo hay. Si el filtro falla, drone avisa y captura todo, como antes;
  - **riesgo nuevo, documentado en el README:** el tráfico de prueba que use el puerto TCP del RPC tampoco sale en las capturas.

**Prueba en vivo en loopback (2026-12-06)**
- **Montaje:**
  - instalación en `out/live-test/ost020`, portable, con `bin/drone.ini` en `Include=Adapter for loopback traffic capture`;
  - drone con `-a 127.0.0.1 -d`;
  - la GUI con `-c -d` y sesiones generadas con el `make_session.py` de OST-012b;
  - Opus manejó la GUI por UI Automation (Select, Invoke y `WindowPattern.Close`), sin teclas ni clics.
- **Logs**, fuera de git: `out/live-test/drone-ost020-{a,a2,b,c}.log` y `gui-ost020-{a,a2,b,c}.log`.

1. **Arranque y RX:**
   - drone solo aceptó `\Device\NPF_Loopback`, rechazó las otras 9 interfaces y escuchaba solo en `127.0.0.1:7878`;
   - con `is_tracking_stream_stats`, `RxStats Filter: (ether[len - 4:4] == 0x1d10c0da)and not (icmp)` (línea 186), sin `error compiling filter`;
   - drone registra además `link type 0 does not support send queues, sending packet by packet`.
2. **TX sin Signature:**
   - **Desviación del guion.** A 10 paquetes/s, la secuencia de 50 paquetes dura 4,9 s (`usecDuration = 4900000`), y la cola solo se usa con 1 s o menos (`server/pcaptxthread.cpp:344`). El código anterior tampoco la habría usado, como ya anotó OST-013. Esa pasada dio igualmente Sent Frames 50 y `Tx duration = 5.000088s`.
   - **Repetición** con 50 paquetes a 100 paquetes/s (sesión A2): `usecDuration = 490000` y `First Ttag: -1`, el caso en que el código anterior usaba la cola.
     - Sent Frames 0 → 50 y Sent Bytes 0 → 4,800;
     - `Tx duration = 0.500093s` y `txPkts = 50`;
     - ninguna línea `send queue partly sent`, `send failed` ni `could not be sent`.
3. **Captura:**
   - **Secuencia:** Start Capture, Start Transmit (50 paquetes a 10 paquetes/s), 8 s y Stop Capture, con la GUI pidiendo estadísticas cada segundo.
   - **Log:** ningún `error compiling capture filter` ni `error setting capture filter`.
   - **Archivo:** el que volcó drone (`%TEMP%\Drone.XXXXXX`) se copió al scratchpad, porque drone lo tiene abierto. Tiene 54 paquetes, con link type 0:
     - 50 son las tramas que envió drone, sin cabecera de familia IP;
     - 4 son TCP de otros programas;
     - ninguno lleva el puerto 7878 ni el puerto efímero de la GUI (`pcapcheck.ps1`: `tcp_port_7878=0`).
4. **TX con Signature y estadísticas por stream** (sesión B, la de OST-012b: 100 paquetes a 10 paquetes/s):
   - Sent Frames 100 y Sent Bytes 9,600;
   - `streamStats`: Tx 100, Rx 0, Pkt Loss 100, 10.0001 s, como en OST-012b;
   - `First Ttag: 0 Ttag Markers: QList(50, 50)`, sin fallos de envío;
   - la GUI no cayó con Fetch Stream Stats;
   - con el filtro, `rxStatsPoller: recv: 100`: solo los 100 paquetes firmados. En OST-012b, sin filtro, recibía todo el tráfico local (6930).
5. **`PortList` por nombre:**
   - con `Include=*NPF_Loopback`, drone aceptó `\Device\NPF_Loopback` (líneas 53-54 de su log) y rechazó las otras 9;
   - la GUI solo mostró "Port 0-0";
   - después `drone.ini` volvió a la forma por descripción.
- **Cierre:**
  - las GUI salieron sin fallo con `WindowPattern.Close`, y drone se paró con `Stop-Process`;
  - no quedó ningún proceso y el puerto 7878 quedó libre;
  - el registro Application no tiene ningún evento de Application Error ni de Windows Error Reporting de ostinato ni de drone.
- **Error de Opus durante la prueba, sin efecto:** la primera secuencia de Start Capture y Start Transmit no pulsó nada, porque `Select-Object -First 1` cortó el script de UIA antes del `Invoke()`. Ni la GUI ni drone registraron ninguna llamada, y no salió ningún paquete. Se repitió sin cortar la salida.

## Aprobaciones
- Revisión de Opus: **PASS** (2026-12-06).
- Aprobación del usuario: las cuatro decisiones, con la prueba en vivo en loopback, el 2026-12-06. Sin dependencias, descargas, `sudo`, push ni release.
