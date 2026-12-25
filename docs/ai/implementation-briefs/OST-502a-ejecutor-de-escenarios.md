# Brief de implementación — OST-502a: sacar de la CLI el código que ejecuta escenarios

- **Plan:** `docs/superpowers/plans/2026-12-24-ostinato-next-fase4-api-seguridad-protocolos-gui.md`, tarea OST-502a
- **Riesgo (§34.7):** medio — mueve el código que arranca y para los envíos de `ostinato-cli run`; un descuido deja un puerto enviando
- **Worktree:** `.claude/worktrees/next-fase4-dd22ba`, rama `JeshuF/next-fase4b-controller`, base `5e525b2`

## Objetivo
1. Una biblioteca, `ostrunner` (`runner/`), ejecuta y valida escenarios sin saber nada de la línea de órdenes. La usan la CLI ahora y el Controller después (OST-504a).
2. El JSON y los códigos de salida de `ostinato-cli` no cambian ni en un byte.
3. Una ejecución se puede cancelar, dice cómo va, y dos pueden correr a la vez en dos hilos.

## Comportamiento actual (evidencia)
- Todo está en `cli/clicommands.cpp` (1717 líneas), en un espacio de nombres anónimo: funciones que devuelven `CliExit` y escriben en un `QJsonObject &doc`. `scenarioCommand()` (1441) y `runStreams()` (1503, para `--streams`) comparten `findPort`, `checkIdle`, `setUp`, `acquireLeases`, `transmit`, `stopStarted` y `releaseLeases`.
- `cli/droneclient.{h,cpp}` es la conexión con un drone. Fuera de `cli/` nadie incluye ninguno de los dos.
- Nada de lo que hay que mover usa `PcapFileFormat` ni `OstmFileFormat`, los que traen Widgets. `ostproto` y `pbrpc` no enlazan Widgets ni Gui.
- **Hilos:** ni `scenarioFromJson()`, ni `scenarioStreams()`, ni `validateStreams()` crean protocolos (trabajan sobre los mensajes), así que no tocan los dos estáticos sin cerrojo que hay en `common/` (`AbstractProtocol::protocolFrameCksum()`, `GmpProtocol::frameFieldCountMap`). `DroneClient` y `PbRpcChannel` tienen `QTimer`: hay que crearlos y usarlos en el hilo de la ejecución, que ha de ser el principal o un `QThread`.

## Comportamiento deseado

### 1. `runner/scenariorunner.h`
```cpp
// Checks and runs scenarios, without the command line. A call runs nested
// event loops in the thread that makes it: the main one or a QThread
enum class RunCode { Ok, Input, Connection, Refused, Timeout, Cancelled };

struct RunError {
    QString code, message;
    QJsonObject details;    // more members of "error": agent, port...
};

struct RunResult {
    RunCode code = RunCode::Ok;
    RunError error;         // unless Ok
    QJsonArray issues;      // of an invalid document
    QJsonObject report;     // "warnings", and the results if there are any
};

struct RunOptions {
    int timeoutMs = 300000;
    bool replaceStreams = false;
    QString leaseOwner;     // the other users of drone see it
    // Asked before a port is changed, before the start and while it sends. The
    // ports are stopped, and what they sent is reported. A call in flight ends
    // first: up to kBuildTimeoutMs for a long build
    std::function<bool()> isCancelled;
    // {"ports": [{"agent", "port": {"id", "name"}, "transmitting", "tx_pkts",
    // "tx_bytes", "rx_pkts", "rx_bytes"}]} since the start, once a second
    std::function<void(const QJsonObject &)> progress;
};

class ScenarioRunner {
public:
    // By agent as a scenario writes it (normalizedAgent()); one that is not
    // there is not connected to
    explicit ScenarioRunner(QHash<QString, DroneAuth> agents);
    RunResult check(const Scenario &scenario);
    RunResult run(const Scenario &scenario, const RunOptions &options);
private:
    QHash<QString, DroneAuth> agents_;
};

// The streams of a file on one port of one drone (run --streams)
RunResult runStreams(const DroneAddress &address, const DroneAuth &auth,
                     const QString &port,
                     const OstProto::StreamConfigList &streams,
                     const RunOptions &options);
```
Diferencias con el plan, a propósito:
- `runStreams()` es nueva: `--streams` usa las mismas piezas y no se duplican.
- `RunOptions::leases` (reservas que ya se tienen) no entra: aquí nadie la usaría ni la probaría. Llega con OST-504a y su test.

### 2. El traslado
- Las funciones pasan a `runner/scenariorunner.cpp` tal como están, con dos cambios mecánicos: `CliExit` → `RunCode`, y `QJsonObject &doc` → `RunResult &result` (`fail()` llena `result.error` desde cero y devuelve el código; `named()` y el pin añaden a `error.details`; `addWarning()` escribe en `result.report`). No se reordena ninguna llamada a drone ni se cambia ningún texto.
- **Se quedan en la CLI:** opciones, tokens, `checkTokenAgents()`, informes en archivo, `import`, `export`, `ports`, `agents`, `schedule`, `audit` y los mensajes de uso.
- Lo que usan los dos lados (`connectDrone`, `droneFailure`, `readPorts`, `transmitMode`, `addWarning`, `invalidScenario`, `kExactRatesFeature`) se declara en `scenariorunner.h` y existe una sola vez.
- **La CLI traduce en un solo sitio:** una función pasa un `RunResult` a `doc` y a `CliExit`. Los avisos se añaden a los que `doc` ya tenga con `addWarning()`; no los pisan. `issues` solo aparece si hay. `Cancelled` no puede llegar a la CLI, que no cancela; se traduce como `Refused`.
- El propietario de la reserva sigue siendo `ostinato-cli: <archivo sin su ruta>`; lo pone la CLI en `leaseOwner`.
- `checkTokenAgents()` va antes de llamar al ejecutor, como hoy: nada se conecta si falla.
- El texto `the transmission did not end in %1 s` sigue en segundos.
- Se mantiene la diferencia de hoy: tras un fallo, `run --scenario` para siempre lo que arrancó; `run --streams`, solo si tiene la reserva.

### 3. Un agente sin credenciales
`check()` y `run()` con un agente que no está en `agents_`: `Input`, `unknown_agent`, `the agent is not known`, con `agent` en los detalles, y sin conectar. Un valor por defecto conectaría a cualquier dirección del documento. La CLI pone todos los agentes del escenario, así que no lo verá nunca.

### 4. Cancelar
- Se pregunta antes de preparar cada puerto, justo antes de arrancar (tras esperar a los contadores) y en cada vuelta mientras alguno envía.
- **Antes de arrancar:** no arranca nada, se devuelve la reserva y no hay resultados.
- **Enviando:** el mismo camino que el plazo agotado: parar los puertos, esperar, leer los contadores y dar los resultados. Código `Cancelled`, error `cancelled`, `the run was cancelled`, y la coletilla de hoy (` and drone has not stopped it`) si no paró, sin soltar esa reserva.
- `releaseLeases()` trata `Cancelled` como `Timeout`: si la reserva se había perdido, los resultados no valen.
- Si el envío acaba solo antes de verlo, es `Ok`.

### 5. Decir cómo va
- `progress` se llama en la primera vuelta y después cada segundo (drone no actualiza sus contadores más a menudo).
- Con todos los puertos del escenario, también los que solo reciben. Los números son la diferencia con `before`.
- **Los que solo reciben se leen aparte, y solo si hay `progress`:** su lectura no va a `t.stats`. Si allí llegara un `is_transmit_on` de otro, `transmit()` esperaría a ese puerto y lo pararía, y no es suyo.
- Sin `progress` ni `isCancelled`, las llamadas a drone son exactamente las de hoy.

## Reparto y detalle
1. `git mv cli/droneclient.{h,cpp} runner/`; la guarda pasa a `_RUNNER_DRONE_CLIENT_H` y el comentario de `errorCode()` deja de decir «of the CLI» si ya no es exacto. Nada más cambia en ellos.
2. `runner/CMakeLists.txt`: `add_library(ostrunner STATIC ...)`, `PUBLIC` su carpeta y `pbrpc ostproto`; `PRIVATE` `ostversion` y la carpeta `client/`, por `framecutwarning.h`, como hace hoy `cli/CMakeLists.txt`. Ni `ostprotogui` ni Widgets.
3. `CMakeLists.txt`: `add_subdirectory(runner)` antes de `cli`. `cli/CMakeLists.txt`: enlaza `ostrunner`, sin `droneclient.*`.
4. `tests/CMakeLists.txt`: `tst_scenariorunner` con `fakedrone.h` y `linkstubs.cpp`, **sin** `ostprotogui` ni `Qt6::Widgets`: que enlace es la prueba del punto 2.

## Alcance permitido
- Crear: `runner/{CMakeLists.txt,scenariorunner.h,scenariorunner.cpp}`, `tests/tst_scenariorunner.cpp`
- Mover: `cli/droneclient.{h,cpp}` → `runner/`
- Modificar: `CMakeLists.txt` (la línea del subdirectorio), `cli/{CMakeLists.txt,clicommands.cpp}`, `tests/CMakeLists.txt`
- `tests/fakedrone.h`, solo si un test nuevo no se puede escribir sin ello, y solo para añadir
- **Opus, no el implementer:** `docs/`, `CLAUDE.md`, el registro

## Fuera de alcance
- `tests/tst_cli.cpp`: **no se toca**. Si uno de sus tests falla, el fallo está en el traslado.
- El nombre de cliente que ve drone (`ostinato-cli`): lo cambia el Controller en OST-503.
- Cancelar la CLI con Ctrl+C.
- Mejorar o simplificar lo que se mueve. Lo que llame la atención, al informe.

## Interfaces y compatibilidad
- Protobuf, sesiones, PCAP: sin cambios. RPC: las mismas llamadas en el mismo orden.
- CLI: mismo JSON, mismos códigos.
- Windows y Linux: igual en los dos.

## Dependencias y licencia
- Ninguna nueva. Los archivos nuevos llevan la cabecera GPL.

## Tests (primero, y en rojo)
`tst_scenariorunner`, contra `FakeDrone`:
- `cancelStopsAndReleases`: con `txPolls = -1`, se cancela tras el primer `progress`. `Cancelled` y `cancelled`; un `stopTransmit`; reserva devuelta; el informe trae `tx_pkts` del puerto; acaba mucho antes que el plazo.
- `cancelBeforeTheStartSendsNothing`: `isCancelled` siempre `true`. `changes` vacío, reserva devuelta, sin `ports` en el informe.
- `progressReportsEveryPort`: el puerto 1 envía y el 2 solo recibe, **en el mismo drone**. `FakeDrone` dice que los dos envían, así que es la trampa del punto 5: `progress` trae los dos con su `agent`, y `stopTransmit` llega una sola vez y al puerto 1 (o ninguna, si acaba solo).
- `twoRunsInTwoThreads`: dos `FakeDrone` y dos `QThread`; cada `isCancelled` devuelve `true` solo cuando las dos ejecuciones han dado su primer `progress`. Las dos acaban en `Cancelled`: solo es posible si estaban enviando a la vez. El hilo principal espera con su bucle de eventos en marcha, porque `RpcServer` acepta en él.
- `unknownAgentIsRefused`: `check()` y `run()`; ningún `checkVersion` llega a drone.
- `tst_cli` entero, sin tocarlo.

Un traslado no tiene rojo propio: los nuevos se ven en rojo porque la biblioteca no existe y, después, cada uno por su motivo, con `isCancelled`, `progress` y el agente desconocido sin implementar.

## Criterios de aceptación
- [ ] Los tests nuevos, vistos en rojo con su mensaje
- [ ] `tst_cli` en verde sin cambios en `tests/tst_cli.cpp`
- [ ] `tst_scenariorunner` enlaza sin `ostprotogui` ni Widgets
- [ ] En `cli/clicommands.cpp` no queda copia de nada de lo movido
- [ ] Ningún archivo fuera del alcance
- [ ] Órdenes exactas y resultados reales en el informe

**Comprobación de Opus, aparte:** la CLI de antes y la de después pasan `tst_cli` con un programa intermedio que guarda cada orden, su salida y su código; se comparan las dos grabaciones.

## Riesgos y rollback
- **Un error que se pierde al traducir:** la CLI diría `ok` de algo que falló. Lo cubren `tst_cli` y la comparación.
- **Un puerto que se queda enviando:** el orden de `stopStarted()` y `releaseLeases()` no cambia; `cancelStopsAndReleases` lo mira en el camino nuevo.
- **Rollback:** revertir el commit; no hay datos ni formatos nuevos.

## Aprobaciones
- Revisión de Opus: aprobada
- Aprobación del usuario: no hace falta (riesgo medio, sin dependencias, descargas ni red real; la tabla de riesgos del plan aprobado no la pide)
