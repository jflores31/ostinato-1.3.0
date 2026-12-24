# Brief de implementación — OST-407a: motor externo supervisado y adaptador TRex STL

- **Plan:** `docs/superpowers/plans/2026-12-18-ostinato-next-fase3-motores-generacion-cli.md`, tarea OST-407a (ENG-003, ENG-010)
- **Riesgo (§34.7):** alto — drone lanza un proceso externo con datos que llegan por la red
- **Worktree:** `.claude/worktrees/next-fase3-a8861c`, rama `JeshuF/next-fase3-a8861c`, base `510d0ab` (OST-406c)

## Objetivo
Un drone configurado para ello ofrece cada puerto de un servidor TRex como un puerto más. Se le aplican streams, se arranca, se para y se leen sus contadores con la GUI y la CLI de hoy. Sin configurar, drone no cambia en nada.

**Aquí no se ejecuta TRex.** Todo se prueba con un cliente TRex falso; la prueba real queda para el laboratorio.

## Comportamiento actual
- `server/portmanager.cpp:90-153`: solo hay puertos de pcap, cada uno con su `PcapBackend`.
- `server/trafficbackend.h`: el contrato de los motores ya existe (ADR-0005), y `MyService` arranca y para a través de él.
- `rpc/rpcserver.cpp:65-71`: cada conexión tiene su hilo, que acaba con ella. Un proceso lanzado desde una hay que poder pararlo desde otra.
- `common/pcapfileformat.cpp:211-246`: `runTshark()` es el único modelo de proceso externo, sin plazo.
- `server/myservice.cpp:489-517`, `:538-552` y `:564-578`: arrancar y parar recorren los puertos uno a uno, con el candado de escritura de cada uno cogido. `stopTransmitOnAllPorts()` corre en el hilo principal de drone (`server/drone.cpp:169-176`), el que acepta las conexiones nuevas.
- `cli/clicommands.cpp:813-838`: si un envío se rompe a medias, la CLI solo ve que el puerto ya no transmite, y lo da por bueno.

## Comportamiento deseado

### 1. `ExternalJob` (`server/externaljob.{h,cpp}`)
Un proceso con su propio hilo, que usa `QProcess` en un bucle como `runTshark()`. Se puede usar desde cualquier hilo.
```cpp
struct ExternalJobSpec { QString program; QStringList arguments; QString workDir;
                         int silenceTimeoutMs = 10000, stopGraceMs = 5000; };
struct ExternalJobEnd { bool started = false, crashed = false, killed = false, silent = false;
                        int exitCode = -1; QByteArray errorTail; };
class ExternalJob {
public:
    using LineHandler = std::function<void(const QByteArray &line)>; // in the thread of the job
    void start(const ExternalJobSpec &, LineHandler);
    void requestStop();          // closes its stdin; kills it after stopGraceMs
    bool waitForEnd(int msecs);  // false: still running
    bool isRunning() const;
    ExternalJobEnd end() const;
};
```
- Sin shell: el programa y sus argumentos van por separado.
- **Parar es cerrar su entrada estándar.** Sirve igual en Windows y en Linux, y también si drone muere de golpe: el sistema cierra esa tubería y el programa se entera.
- Límites: una línea de más de 64 KiB acaba el trabajo con error; de stderr se guardan los últimos 16 KiB. Si no escribe nada en `silenceTimeoutMs`, se mata.
- Matar también a sus procesos hijos es de OST-408.

### 2. `ost_trex_run.py` (`server/engines/trex/`, nuestro, GPL)
- Se llama con `python -I -B ost_trex_run.py --client-path=… --server=… --port=N --job=<archivo.json>`.
- Conecta y toma el puerto con `acquire(force=False)`: si lo tiene otro, falla y lo dice. Después `remove_all_streams`, `clear_stats`, `add_streams` y `start`.
- Lo que escriba el cliente de TRex por la salida estándar va a stderr, para no mezclarse con las líneas JSON.
- Escribe una línea JSON por evento: `running`, `stats` cada segundo, `end` con los contadores finales y la duración, o `error` con el texto.
- Al cerrarse su entrada estándar, para el tráfico, da `end` y suelta el puerto.

### 3. El trabajo es un archivo de datos, no un programa
**Cambio respecto al plan,** que generaba un perfil en Python. drone escribe un JSON con números, nombres fijos y los bytes de cada trama en hexadecimal, y el script, que no cambia, crea los streams. Así, lo que llega por la red nunca se ejecuta como código. El archivo va en un `QTemporaryDir`, que se borra al acabar.

### 4. Correspondencia (`server/engines/trexstl.{h,cpp}`)
| Ostinato | TRex |
|---|---|
| secuencial, paquetes | `STLTXSingleBurst(total_pkts, pps)` |
| secuencial, ráfagas | `STLTXMultiBurst(pkts_per_burst, ibg, count)`, cada ráfaga a la máxima velocidad |
| siguiente stream, o volver al primero | `next`, con `self_start=False` |
| intercalado, paquetes | `STLTXCont(pps)`, todos a la vez |
| tasa 0 | `percentage=100` |
| modificador: incremento, decremento, aleatorio, lista | `STLVmFlowVar` y `STLVmWrMaskFlowVar` |
| checksum de IPv4 y TCP/UDP, si hay modificadores | `STLVmFixIpv4`, o `STLVmFixChecksumHw`, que necesita una tarjeta que lo haga |

- **Lo que no puede hacer se rechaza antes de arrancar**, con `unsupported_feature` u `out_of_range`: semilla, `repeat`, números de secuencia, T-Tag, longitud variable, IMIX y lista de longitudes, ráfagas en modo intercalado, un checksum puesto a mano junto a un modificador, una lista de más de 65535 valores, tramas de menos de 64 o más de 9216 bytes y más de 10000 streams.
- **Los campos que varían por su cuenta** (MAC, IP o ARP en modo incremento, payload aleatorio, scripts) también se rechazan; la recomendación es un modificador de campo. Para no olvidar ninguno, `prepare()` compara lo que haría TRex con las 64 primeras tramas de drone, sin los checksums que recalcula ni los bits aleatorios. Si algo difiere, no arranca. Un script de usuario que varía se rechaza siempre.

### 5. `EnginePort` (`server/engines/engineport.{h,cpp}`) y `TrexStlBackend`
- `EnginePort` es un `AbstractPort` sin pcap, `trex:N`. No captura, no emula dispositivos ni lleva estadísticas de stream: `setTrackStreamStats(true)` da `false`, y `captureData()` un búfer vacío.
- Aplicar streams no construye la lista de paquetes: `updatePacketList()` pasa a ser virtual, y aquí solo marca el puerto como aplicado.
- **Arrancar, en dos pasos.** `start()` lanza el script y vuelve enseguida. `TrafficBackend` gana `virtual bool isStarting() const`, `false` por defecto, que es cierto hasta que llega la línea `running` o un fallo. Cuando ha lanzado todos los puertos de la llamada, `MyService::startTransmit()` espera a que ninguno esté arrancando, con **un plazo común de 10 s** para todos. Así, un error de conexión sale en la respuesta de Start.
- **Espera sin candados:** mira cada 50 ms, cogiendo el de lectura solo para preguntar. Otro cliente puede leer contadores o parar mientras tanto. Un puerto que no ha arrancado al acabar el plazo se para y da error.
- Un segundo Start sobre un puerto que está arrancando se rechaza.
- **Parar, también en dos pasos.** `TrafficBackend` gana `virtual void requestStop()`, que por defecto no hace nada y aquí cierra la entrada del script. `stopTransmit()` y `stopTransmitOnAllPorts()` la llaman en todos los puertos, y después `stop()` en cada uno. Los 5 s de gracia corren a la vez.
- Con eso, una llamada tarda como mucho unos 10 s al arrancar y unos 6 s al parar, sea cual sea el número de puertos. La GUI espera 30 s y la CLI, 20 s. Con `StopTransmitOnLastDisconnect`, drone puede tardar esos 6 s en aceptar una conexión nueva; `ENGINE_ADAPTERS.md` lo dirá.
- `stop()` espera los contadores finales. Si hay que matar el script, el trabajo acaba en `Failed` y el texto avisa de que **el servidor TRex puede seguir enviando**.
- `txPkts`, `txBytes`, `rxPkts`, `rxBytes`: `opackets`, `obytes`, `ipackets`, `ibytes`, con origen `engine`. `txFailures`: `oerrors`. `AbstractPort::stats()` pasa a ser virtual, y los contadores se acumulan entre envíos.
- **Un fallo a medias llega al usuario:** `TrafficBackend` gana `virtual QString failure() const`, vacío por defecto, y `PortStats` el campo `tx_error = 33`. La CLI acaba con `engine_failed`. La GUI no lo muestra todavía; queda en el log de drone.

### 6. Configuración (`drone.ini`)
`Engines/TRex/Python`, `Engines/TRex/ClientPath` (la carpeta `interactive` del cliente de TRex), `Engines/TRex/Server` (`127.0.0.1` por defecto) y `Engines/TRex/Ports` (por ejemplo, `0,1`). Sin `Python` o sin `Ports` no hay puertos de TRex. Un valor inválido deja un aviso en el log y ningún puerto. Solo se cambian en el archivo, nunca por RPC.
- **`Python` y `ClientPath` tienen que ser rutas absolutas** que existan: drone no busca el programa en `PATH` ni en la carpeta actual.
- **`drone.ini` pasa a elegir qué programa ejecuta drone.** Hasta ahora solo cambiaba red, interfaces y filtros. Si drone corre como administrador o root, quien pueda escribir ese archivo, el script instalado o la carpeta de `ClientPath` ejecuta código con esos permisos. drone no comprueba los permisos: `SECURITY_MODEL.md`, `ENGINE_ADAPTERS.md` y `README.md` dirán que solo quien administra drone debe poder escribir ahí.
- `SECURITY_MODEL.md` dice también que drone no abre conexiones hacia fuera: habrá que añadir la del script con el servidor TRex.

## Alcance permitido
- **Nuevos:** `server/externaljob.{h,cpp}`, `server/engines/engineport.{h,cpp}`, `server/engines/trexstl.{h,cpp}`, `server/engines/trex/ost_trex_run.py`, `tests/fakeengine.cpp`, `tests/tst_externaljob.cpp`, `tests/tst_trexstl.cpp`, `tests/data/trex/`, `docs/next/ENGINE_ADAPTERS.md`.
- **Modificados:** `server/CMakeLists.txt`, `server/settings.h`, `server/portmanager.cpp`, `server/abstractport.{h,cpp}`, `server/trafficbackend.h`, `server/myservice.cpp`, `common/protocol.proto`, `cli/clicommands.cpp`, `CMakeLists.txt` (instalar el script en `bin/engines/trex/`), `tests/CMakeLists.txt`, `tests/fakedrone.h`, `tests/tst_cli.cpp`, `tests/tst_myservice.cpp`, `tests/compatfixtures.h`, y `ADR-0005`, `ARCHITECTURE.md`, `SECURITY_MODEL.md`, `docs/next/README.md` y `README.md`.

## Fuera de alcance
- Longitud variable, IMIX y los modos incremento de MAC e IP: se rechazan con un mensaje claro. El plan incluía los dos primeros; los quito porque TRex no corrige las longitudes de IP y UDP al recortar una trama, y sin un TRex real no se puede comprobar el arreglo.
- TRex con estado (OST-407b), MoonGen (407c), procesos hijos e inventario de tarjetas (408).
- Medir pérdida o latencia con las funciones propias de TRex.
- Instalar o descargar TRex.

## Interfaces y compatibilidad
- **Protobuf:** un campo opcional. Un cliente 1.3.0 lo ignora.
- **Puertos de pcap:** ningún cambio en el envío. Los de TRex van detrás, así que los números de hoy no cambian.
- **Cliente 1.3.0 con un puerto TRex:** funciona igual, porque es drone quien rechaza.

## Dependencias y licencia
Ninguna nueva. Python y el cliente de TRex (Apache 2.0) los pone el laboratorio; no se copia nada suyo. En los tests, el Python del sistema: 3.14 en este PC y 3.12 en WSL.

## Tests (primero en rojo)
| Test | Qué comprueba |
|---|---|
| `tst_externaljob` | con `fakeengine`: acaba bien; error con su stderr; no existe; se cae; calla y se mata; para al cerrar la entrada; no hace caso y se mata a los 5 s; línea enorme; un argumento con `;` y `$(…)` llega literal; parar desde otro hilo |
| `tst_trexstl`: `jobMatchesReference_data` | el JSON de cada caso contra su referencia |
| `tst_trexstl`: `jobHasNoUserText` | un nombre de stream con comillas y saltos de línea no aparece |
| `tst_trexstl`: `refused_data` | una fila por cada cosa que se rechaza, con su código |
| `tst_trexstl`: `framesMatchDrone_data` | tramas simuladas iguales a las de drone, con máscara, vuelta y decremento |
| `tst_trexstl`: `scriptWithFakeClient_data` | `ost_trex_run.py` real con un `trex.stl.api` falso, que apunta sus llamadas: orden, puerto ocupado, sin conexión, parada, fallo a medias |
| `tst_trexstl`: `enginePortRuns` | por `MyService`: aplicar, arrancar, contadores, parar, segundo envío, capturar y `resetStats` |
| `tst_trexstl`: `fourPortsShareTheDeadline_data` | por `MyService`, 4 puertos con un motor que tarda en arrancar, que no contesta o que no hace caso al parar: el tiempo total es el de un puerto, no el de cuatro, y `getStats` responde mientras tanto |
| `tst_trexstl`: `relativePathRefused_data` | `Python` o `ClientPath` con ruta relativa, vacía o que no existe: aviso y ningún puerto |
| `tst_trexstl`: `badStatsLine_data` | JSON cortado, tipos erróneos, números negativos o enormes |
| `tst_myservice`, `tst_cli` | `tx_error` y `engine_failed` |

Sin Python, los del script dan `QSKIP`, que no cuenta como pasado.

## Criterios de aceptación
- [x] Los tests anteriores, en rojo antes y en verde después (con las excepciones del informe), sin `QSKIP` en WSL y con uno, solo de Unix, en este PC
- [x] Sin `Engines/TRex/…` en `drone.ini`, los puertos y sus manifiestos son los de antes
- [x] Con solo puertos de pcap, `startTransmit()` no espera nada y para en el mismo orden que antes
- [x] ctest entero en las cinco configuraciones, con ASan y UBSan sin avisos
- [x] Ningún proceso queda vivo al acabar los tests
- [x] No se modificó ningún archivo fuera del alcance, salvo `server/myservice.h` y `common/abstractprotocol.cpp` (ver el informe)
- [x] Comandos de test exactos y resultados reales en el informe

## Informe
- **Rojo:** `powershell.exe -NoProfile -ExecutionPolicy Bypass -File out/ost407a/dev.ps1 <tests>` en msvc-release y `out/ost407a/dev.sh <tests>` en linux-release. 11 fallos en `tst_externaljob`, 8 en `tst_trexstl` para el script, 72 para el adaptador y 7 por `MyService`, 1 en `tst_cli` y 2 en `tst_compatfixtures`. Los de los arreglos de la revisión: 1 en `tst_externaljob` (Linux) y 1 en `tst_trexstl` (`linux-asan`).
- **Verde:** ctest 59/59 en msvc-release, msvc-debug, linux-release, linux-clang-release y linux-asan, con 0 informes de ASan y UBSan. Ningún `QSKIP` por falta de Python; `filesOfDroneAreNotInherited` se salta en Windows, donde no aplica.
- **Sin ver fallar:** `unresolvedMac`, `startWhileStartingIsRefused` y `pcapStartDoesNotWaitAndStopsInOrder`, que ya valían con el código anterior o se añadieron después.
- **Sin test automático:** el bloque de `server/portmanager.cpp` que añade los puertos, porque drone no se arrancó; `createTrexPorts()` sí tiene los suyos. Tampoco la carrera entre `modifyPort` y un Start de otro cliente.

### Desviaciones aceptadas
- `server/myservice.h` no estaba en el alcance: los métodos `isTransmitOn()` y `waitForEngines()`, y el plazo que los tests acortan.
- Un modificador se rechaza si `cuenta × paso` no cabe en su campo, aunque sus valores quepan: así vuelve al primer valor sin depender de cómo reparte TRex el resto de un paso.
- La tasa por segundo de estos puertos es 0; la CLI calcula la conseguida con los paquetes y la duración.
- Un Start que agota los 10 s puede tardar 5 más en parar los motores: 15 s, por debajo de los 20 de la CLI.
- Parar un puerto mientras arranca da error en las dos llamadas: el envío no llegó a empezar.
- El script solo se instala en Windows, el único sistema con reglas de instalación. En Linux está en el árbol de compilación.
- **Añadido en la revisión:**
  - ocho llamadas de `MyService` miraban si el puerto envía sin su candado, y con un puerto TRex podían leer memoria liberada;
  - en Linux, el script heredaba los archivos y sockets abiertos de drone (test `filesOfDroneAreNotInherited`);
  - un TCP o UDP detrás de dos cabeceras IP se rechaza: TRex calcularía su checksum con las direcciones de fuera;
  - `common/abstractprotocol.cpp`, fuera del alcance: un modificador de 16 o 32 bits leía su campo sin alinear, un fallo de 1.3.0 que `linux-asan` detectó con las tramas de este adaptador.

### Después del commit (`117e632`)
La revisión automática de seguridad del commit encontró dos fallos, corregidos en el commit siguiente:
- **Escritura fuera del buffer en drone.** Un script de usuario podía declarar un tamaño negativo, y el modificador de detrás se calculaba en una posición anterior a la trama. Mi revisión no lo vio. Ahora un tamaño fuera de 0 a 65535 cuenta como 0 (`common/userscript.cpp`), y el adaptador comprueba además la posición.
- **Respuesta desproporcionada.** `getStats` respondía tantas veces como se repitiera un puerto, ahora también con `tx_error`. Responde una vez por puerto.

## Riesgos y rollback
- **Sin probar con un TRex real.** El cliente falso sigue su documentación y su código públicos, consultados el 2026-12-23. `ENGINE_ADAPTERS.md` lleva la lista de lo que hay que comprobar en el laboratorio:
  - si `ibg` se mide desde el principio o desde el final de la ráfaga;
  - si `obytes` incluye el FCS;
  - si el tráfico sigue cuando el cliente muere de golpe;
  - el orden de los valores con varios núcleos;
  - los checksums por hardware.
- **Un puerto TRex envía por una tarjeta física del servidor TRex.** Solo existe si alguien lo configura en `drone.ini`.
- **Rollback:** `git revert` del commit, o quitar las claves de `drone.ini`.

## Aprobaciones
- Revisión de Opus: hecha (`qt-cpp-review` con su linter, y `ecc:security-review`, en línea); tres defectos, y otro que encontró `linux-asan`, corregidos
- Revisión técnica de la sesión principal, 2026-12-23: dos ajustes, incorporados (plazo común para varios puertos; `drone.ini` elige un programa). No es una aprobación.
- Aprobación del usuario: sí, 2026-12-23 («Sí, apruébala»), para implementarlo, probarlo con un cliente falso y hacer el commit en local. No incluye push, dependencias nuevas, descargas, ejecutar TRex, pruebas en vivo, PR ni merge.
