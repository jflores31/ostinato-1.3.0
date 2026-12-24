# Brief de implementación — OST-408: descubrimiento del agente, inventario de NIC y supervisión de trabajos

- **Plan:** `docs/superpowers/plans/2026-12-18-ostinato-next-fase3-motores-generacion-cli.md`, tarea OST-408 (ENG-009, AGT-001, AGT-002)
- **Riesgo (§34.7):** alto — cambia cómo drone lanza y mata los procesos de los motores, y publica por el RPC datos nuevos del equipo
- **Worktree:** `.claude/worktrees/next-fase3-a8861c`, rama `JeshuF/next-fase3-a8861c`, base `09e1a9b`

## Objetivo
1. Ningún proceso de un motor sobrevive a su parada, hijos incluidos. Si drone muere de golpe, **el tráfico para** y el motor acaba en segundos (con los límites de Linux que se dicen abajo).
2. Si drone muere mientras un motor envía, el siguiente arranque lo dice.
3. `ostinato-cli agents --drone …` dice qué es ese drone: versión, sistema, motores, tarjetas y qué interfaces no ofrece y por qué.

## Comportamiento actual
- `server/externaljob.cpp`: `kill()` es `QProcess::kill()`, solo el hijo directo. Un nieto sobrevive. Si drone muere de golpe, el hijo solo acaba si mira su stdin.
- **En TRex envía el servidor, no el script:** es el script quien le ordena parar cuando se cierra su stdin (`ost_trex_run.py`: `client.stop()` y `disconnect(stop_traffic=True)`). Matarlo a la vez que drone dejaría a TRex enviando. No es raro: en Windows la GUI mata su drone al cerrarse (`client/mainwindow.cpp:227`). En MoonGen es al revés: el proceso es quien envía.
- `common/protocol.proto:390-393`: el campo 2 de `PortCapabilitiesList` es solo un comentario (`agent_json (OST-408)`). `MyService::getCapabilities()` con la lista vacía responde vacío.
- `server/portmanager.cpp:99-127`: las interfaces que excluye el filtro y las que no se pueden abrir se saltan con un `qDebug`, que un drone Release sin `-d` no muestra. Si `pcap_findalldevs` falla, drone se queda sin puertos y no lo dice.
- De una tarjeta drone sabe velocidad y MTU. Driver, versión, firmware, colas, NUMA e identificadores, no.
- Los trabajos solo existen en memoria.

**Comprobado aquí:** en Windows, `QProcess` de Qt 6.12.1 no usa la forma extendida de `CreateProcess`, así que el modificador puede poner la suya; con `PROC_THREAD_ATTRIBUTE_JOB_LIST`, un nieto lanzado con `startDetached()` muere con `TerminateJobObject()` y también al cerrarse el último handle del trabajo (`out/ost408/probe`, local).

## Comportamiento deseado

### 1. El árbol de procesos (`server/externaljob.*`)
- **Qué pasa si drone muere de golpe lo decide cada motor** (`bool killWithDrone` en `ExternalJobSpec` y `EngineScriptSpec`):
  - **MoonGen, sí:** el sistema mata el proceso, que es quien envía.
  - **TRex, no:** el script ve cerrarse su stdin, para el tráfico y suelta el puerto, como hoy. Para que no quede colgado si TRex no contesta, se acaba solo (`os._exit(1)`) a los 8 s de cerrarse stdin, más que los 5 s que drone le da en una parada normal.
- **Windows:** un Job Object por trabajo, con `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE` solo con `killWithDrone`. El proceso **nace dentro**: `setCreateProcessArgumentsModifier()` cambia `startupInfo` por un `STARTUPINFOEXW` que copia el de Qt y lleva `PROC_THREAD_ATTRIBUTE_JOB_LIST`, y añade `EXTENDED_STARTUPINFO_PRESENT`. Matar es `TerminateJobObject()`. El handle no se hereda.
- **Linux:** `UnixProcessFlag::CreateNewSession`, y con `killWithDrone`, en `setChildProcessModifier()`, `prctl(PR_SET_PDEATHSIG, SIGKILL)` seguido de `if (getppid() != drone) _exit(127)`. Solo llamadas seguras tras `fork()`. Matar es `kill(-pid, SIGKILL)`. La señal llega cuando muere el **hilo** que lanzó el proceso: es el de `ExternalJob`, que espera al proceso hasta el final.
- **Al acabar bien también se limpia el árbol:** lo que el motor dejara vivo se mata, en Windows también sin `killWithDrone` (`TerminateJobObject()`). En Linux, `kill(-pid)` justo al acabar el proceso y nunca más tarde, porque ese número puede acabar siendo de otro.
- Si el Job Object no se puede crear, el trabajo no arranca: `end().started` es false.
- El orden de parada no cambia: cerrar stdin, esperar `stopGraceMs`, matar. El plan pedía `SIGTERM` y `SIGKILL` a los 3 s: ya hay un aviso (stdin) y un plazo, y otro más solo alarga la parada.
- **Límites de Linux, documentados:** `PR_SET_PDEATHSIG` no se hereda (un nieto de MoonGen no muere con drone) y el kernel lo borra en un programa con `setuid` o con capacidades de archivo (`setcap`); en los dos casos queda el cierre de stdin. Un nieto que abra su propia sesión (`setsid()`) escapa de `kill(-pid)`.
- Si drone muere de golpe, la carpeta temporal del trabajo queda en el disco, como hoy.

### 2. El registro de trabajos (`server/jobstore.{h,cpp}`)
- Un archivo JSON por proceso de motor vivo, en `jobs/`, junto al `drone.ini` que se usa: `{"port", "program", "pid", "started_at"}`. Se escribe con `QSaveFile` al arrancar el proceso y se borra cuando acaba, desde el hilo de `ExternalJob`.
- **Al arrancar drone,** los que dejó un drone muerto se leen, se borran y pasan a ser «trabajos interrumpidos»: una línea en stderr por cada uno (`trex:0: drone ended while /usr/bin/python3 was transmitting (2026-12-23T22:40:00Z)`) y la lista en `agents`. drone no mata nada por un pid guardado: puede ser ya de otro programa.
- **Dos drones a la vez** con el mismo `drone.ini`: cada uno tiene un `QLockFile` propio (`setStaleLockTime(0)`), y solo se recogen los archivos de un drone que ya no vive.
- No poder escribir (carpeta de solo lectura, disco lleno) da un aviso y **nunca impide enviar**. Un archivo dañado se borra y se cuenta como interrumpido sin datos. Se leen como mucho 1000 archivos de 4 KiB.
- Sin motores configurados no se crea ninguna carpeta.

### 3. El inventario de tarjetas (`server/nicinventory.{h,cpp}`)
```cpp
struct NicInfo {
    QString vendorId, deviceId, driver, driverVersion, firmware, busInfo;
    int txQueues = -1, rxQueues = -1, numaNode = -1;    // -1: not known
    QStringList offloads;                               // those that are on
    QJsonObject toJson() const;                         // without what is not known
};
NicInfo linuxNicInfo(const QString &sysfsNetRoot, const QString &ifName);   // files only
NicInfo windowsNicInfo(QSettings &netClass, const QString &adapterGuid);    // values only
NicInfo nicInfo(const QString &portName);               // of this computer
```
- **Linux:** `/sys/class/net/<if>/`: `device/vendor`, `device/device`, el nombre del enlace `device/driver`, `queues/`, `device/numa_node`; y con `SIOCETHTOOL`, versión y firmware (`ETHTOOL_GDRVINFO`) y los offloads activos (`ETHTOOL_GTXCSUM`, `GRXCSUM`, `GTSO`, `GGSO`, `GGRO`). Son lecturas, sin root.
- **Windows:** la clave de clase de las tarjetas del registro (`{4D36E972-E325-11CE-BFC1-08002bE10318}`), buscada por `NetCfgInstanceId`: `MatchingDeviceId` da los identificadores PCI, `DriverVersion`, y `Ndi/Service` el driver. Se abre para leer. `GetIfEntry2`, que pedía el plan, no da ninguno de estos datos.
- Velocidad y MTU no se repiten: ya están en el puerto.
- Lo que no se sabe no sale: ni 0 ni vacío. BSD: vacío.
- Un nombre de interfaz con `/`, o `..`, no se busca. Cada archivo se lee hasta 4 KiB.

### 4. `agent_json`
- `optional string agent_json = 2` en `PortCapabilitiesList`. drone lo rellena **solo si la petición viene sin puertos**.
```json
{"drone_version": "1.3.0", "drone_revision": "custom@", "os": "Ubuntu 24.04", "kernel": "6.8.0", "arch": "x86_64",
 "engines": [{"engine_id": "pcap", "engine_version": "…", "ports": [0, 1]}],
 "nics": [{"port_id": 0, "vendor_id": "0x8086", "driver": "ixgbe", "tx_queues": 8, "numa_node": 0}],
 "excluded_ports": [{"name": "docker0", "description": "", "reason": "filtered"}],
 "problems": ["No TRex ports: Engines/TRex/Python …"],
 "interrupted_jobs": [{"port": "trex:0", "program": "python3", "started_at": "…"}]}
```
- De `program` sale **solo el nombre del archivo** (`python3`): la ruta suele llevar el nombre del usuario. La ruta entera, solo en stderr. Como mucho 20 trabajos interrumpidos, y `interrupted_jobs_omitted` dice cuántos faltan.
- `reason`: `filtered` (`PortList/Include` o `Exclude`) o `cannot_be_opened`. `PortManager` los guarda al arrancar, y también los problemas de los motores y el fallo de `pcap_findalldevs` (que además pasa a stderr).
- El nombre del equipo y el del usuario no salen.

### 5. `ostinato-cli agents --drone …`
- Mismas opciones, conexión, errores y códigos de salida que `ports`. Escribe `agent` con lo que dijo drone.
- El texto viene de la red: más de 256 KiB, o algo que no es un objeto JSON, es un aviso y `agent: null`.
- Un drone sin el bit de capacidades (1.3.0), o que no da `agent_json`: `agent: null`, con un aviso que lo dice, y código 0.

### 6. Documentos
`docs/next/ARCHITECTURE.md`, `ENGINE_ADAPTERS.md` (qué pasa cuando drone muere), `SECURITY_MODEL.md` (la carpeta `jobs/`; qué dice `agent_json` del equipo y a quién), `ADR-0005-traffic-backend.md` (campo 2), `README.md` (el mandato). Los escribe Opus.

## Alcance permitido
- **Nuevos:** `server/nicinventory.{h,cpp}`, `server/jobstore.{h,cpp}`, `tests/tst_nicinventory.cpp`, `tests/data/sysfs/`, `tests/jobsupervisor.cpp` (el proceso que se mata en un test).
- **Modificados:** `server/externaljob.{h,cpp}`, `server/engines/enginescript.{h,cpp}`, `server/engines/scriptbackend.cpp`, `server/engines/trexsettings.h`, `server/engines/moongen.cpp`, `server/engines/trex/ost_trex_run.py`, `server/portmanager.{h,cpp}`, `server/myservice.cpp`, `server/drone_main.cpp`, `server/CMakeLists.txt`, `common/protocol.proto`, `cli/clicommands.cpp`, `tests/CMakeLists.txt`, `tests/fakeengine.cpp`, `tests/fakedrone.h`, `tests/tst_externaljob.cpp`, `tests/tst_trexstl.cpp`, `tests/data/trex/fake/`, `tests/tst_myservice.cpp`, `tests/tst_cli.cpp`, y los documentos del apartado 6.

## Fuera de alcance
- La GUI, la API de trabajos (AUT-005) y su historial, y descubrir drones en la red.
- Hugepages, IOMMU, modo de DPDK, espacios de red y salud de la tarjeta (ANA-009): laboratorio o Fase 4.
- Procesos de la GUI y de la CLI (tshark).

## Interfaces y compatibilidad
- Protobuf: un campo opcional nuevo. Un cliente viejo lo ignora, y un drone viejo no lo da. `tst_compatfixtures` no cambia.
- Sesiones, escenarios y PCAP: sin cambios.
- Windows: `iphlpapi` no hace falta para esto; `advapi32` lo enlaza Qt.
- Linux: `linux/ethtool.h` y `linux/sockios.h`, de las cabeceras del kernel que ya trae `build-essential`.

## Dependencias y licencia
- Ninguna.

## Tests
Primero en rojo.

| Test | Qué fija |
|---|---|
| `tst_externaljob`: `stopKillsProcessTree`, `silenceKillsProcessTree`, `destructorKillsProcessTree` | el motor falso lanza un nieto, los dos escriben su pid, y al acabar no vive ninguno |
| `endKillsWhatItLeft` | el motor acaba bien y deja un nieto: muere |
| `droneDeathKillsTheEngine` | `jobsupervisor` lanza un `ExternalJob` con `killWithDrone` y el test lo mata de golpe: en Windows mueren el motor y el nieto; en Linux el motor (el nieto lo mata el test) |
| `droneDeathClosesStdin` | lo mismo sin `killWithDrone`: el motor sigue vivo, ve cerrarse su stdin y acaba por sí mismo |
| `tst_trexstl`: `droneDeathStopsTheTraffic` | `jobsupervisor`, con el script de verdad y el cliente TRex falso, muerto de golpe a mitad del envío: el falso ha recibido `stop` y ha soltado el puerto, y el script ha acabado |
| `tst_trexstl`: `hungStopEndsByItself` | el falso se cuelga al parar y nadie mata el script: acaba solo dentro de su plazo |
| `recordLivesAsLongAsTheProcess` | el archivo existe mientras el proceso vive, con sus datos, y desaparece al acabar, al fallar y al matar |
| `recordsOfADeadDroneAreReported` | con `jobsupervisor` muerto de golpe, el siguiente arranque lo da una sola vez |
| `recordsOfALiveDroneAreKept`, `damagedRecords_data`, `unwritableFolderDoesNotStopTheJob` | dos drones; JSON roto, vacío, enorme, miembros de otro tipo; carpeta que no se puede escribir |
| `tst_nicinventory`: `sysfsFull`, `sysfsVirtualNoDevice`, `sysfsGarbageValues_data`, `namesWithAPath_data`, `symlinkLoop` | lo que se lee, y que lo que falta o no vale no sale (`symlinkLoop`: solo Linux; en Windows el árbol se prueba sin enlaces) |
| `registryFull`, `registryVirtual`, `registryNotFound` | `windowsNicInfo()` sobre un INI con la forma del registro, en las dos plataformas |
| `ofThisComputer` | `nicInfo()` de cada interfaz del equipo no falla, y su JSON no lleva nada vacío |
| `tst_myservice`: `agentOnlyWithoutPorts`, `agentHasNoPaths` | con puertos no hay `agent_json`; sin puertos, el documento, con los motores, los excluidos y los problemas; con programas en `C:/Users/ana/…` y `/home/ana/…`, ni rastro de la ruta; con 30 trabajos interrumpidos, 20 y `interrupted_jobs_omitted` 10 |
| `tst_cli`: `agentsListsEnginesAndExcludedPorts`, `agentsOfAnOldDrone`, `agentsDistrustsTheDrone_data` | la salida; el drone 1.3.0; texto que no es JSON, otro tipo y más de 256 KiB |

- **Regresión:** `tst_trexstl`, `tst_trexastf`, `tst_moongen`, `tst_compatfixtures`.
- **A mano, solo lectura, sin tráfico:** `nicInfo()` de la tarjeta y del loopback de este PC, y de `eth0` en WSL, por el test `ofThisComputer`. `agents` contra un drone de verdad necesita arrancarlo: va en la comprobación en vivo del cierre, con tu aprobación.

## Criterios de aceptación
- [x] Los tests anteriores, en rojo antes y en verde después; `QSKIP` solo donde se dice
- [x] Ningún proceso de los tests queda vivo, tampoco los nietos
- [x] Los puertos TRex y MoonGen dan los mismos resultados y textos que antes
- [x] Sin motores configurados, drone no crea archivos ni carpetas
- [x] `agent_json` no lleva el nombre del equipo ni el del usuario
- [x] ctest entero en las cinco configuraciones, con ASan y UBSan sin avisos
- [x] No se modificó ningún archivo fuera del alcance, salvo los tres que dice el informe
- [x] Comandos de test exactos y resultados reales en el informe

## Informe
- **Rojo:** 5 fallos en `tst_externaljob` y los de `diesWithDrone` y `hungStopEndsByItself` (procesos); 14 en `tst_externaljob`, 11 en `tst_nicinventory`, 1 en `tst_trexstl` y 1 en `tst_moongen` (registro, tarjetas y script); 2 en `tst_myservice`, 8 en `tst_cli` y 1 en `tst_externaljob` (`agent_json` y `agents`); 1 en `filesOfOthersAreKept` (revisión). `powershell.exe -NoProfile -ExecutionPolicy Bypass -File out/ost407a/dev.ps1 <tests>` en msvc-release y `out/ost407a/dev.sh <tests>` en linux-release.
- **Verde:** ctest 62/62 en msvc-release, msvc-debug, linux-release, linux-clang-release y linux-asan, con 0 informes de ASan y UBSan.
- **`QSKIP`:** `filesOfDroneAreNotInherited` y `symlinkLoop` en Windows: son de Unix.
- **Roturas a propósito:** en cada parte (cuatro en la segunda y tres en la tercera), y todas hacen fallar algún test. Una (matar el script de TRex con drone) no lo hacía en Linux al principio: de ahí `fake-slow-stop`.
- **Sin test automático:** lo que hace `PortManager` al arrancar (dónde queda `jobs/`, las líneas de stderr, las listas de excluidas y problemas), porque drone no se arrancó. Va en la comprobación en vivo del cierre.

### Diferencias con el brief
- Tres archivos más: `server/engines/scriptbackend.h` (`setJobStore()`), `tests/tst_moongen.cpp` (`diesWithDrone`, `recordsItsProcess`) y `tests/compatfixtures.h` (el campo nuevo en la lista de los posteriores a los fixtures, como dice `tests/compat/README.md`; los fixtures no cambian).
- No hay `tests/data/sysfs/`: el test crea el árbol en una carpeta temporal, y así no hay enlaces en git. `server/drone_main.cpp` no hizo falta.
- drone solo lee y borra en `jobs/` lo que él crea: carpetas con nombre de UUID y, dentro, `<número>.json` y `lock`.
- Lo que escribe el cliente de TRex ya no puede cortar la parada si drone ha muerto y nadie lee su salida.

## Riesgos y rollback
- **Matar de más.** Solo se mata el Job Object propio, o el grupo de procesos que creó el propio `ExternalJob`; nunca un pid leído de un archivo.
- **Dejar a TRex enviando.** Lo fijan `droneDeathStopsTheTraffic` y `hungStopEndsByItself`; que el TRex real obedezca está en la lista del laboratorio.
- **Matar de menos.** Los límites de Linux, documentados; lo que quede se ve en `interrupted_jobs`.
- **Dar datos del equipo.** `agents` nombra las interfaces que el administrador excluyó, el sistema y las versiones de los drivers a quien pueda conectarse a drone. Quien puede conectarse ya puede enviar tráfico y ver direcciones; con token, solo quien lo tiene.
- **Rollback:** revertir el commit. La carpeta `jobs/` que quede se puede borrar.

## Aprobaciones
- Revisión de Opus: hecha (`qt-cpp-review` con su linter, y `ecc:security-review`, en línea); tres arreglos, uno de ellos grave: al arrancar, drone borraba los `*.json` ajenos de cualquier subcarpeta de `jobs/`. Lo vio la sesión principal
- Aprobación del usuario: aprobada («Sí, apruébalo», 2026-12-23), con el brief corregido: tests y un commit local. Sin dependencias, descargas, `sudo`, tráfico ni push.
