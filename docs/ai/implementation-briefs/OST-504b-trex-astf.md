# Brief de implementación — OST-504b: conexiones TCP con TRex (ASTF)

- **Plan:** `docs/superpowers/plans/2026-12-24-ostinato-next-fase4-api-seguridad-protocolos-gui.md`, tarea OST-504b; [ADR-0005](../../next/ADR-0005-traffic-backend.md), [ADR-0006](../../next/ADR-0006-controller.md); AUT-005; [ENGINE_ADAPTERS.md](../../next/ENGINE_ADAPTERS.md), apartado «TRex, stateful (ASTF)»
- **Riesgo (§34.7):** alto — un cliente de la red arranca un proceso con un perfil suyo, y ese tráfico no pasa por el contador de tramas de drone
- **Worktree:** `.claude/worktrees/next-fase4-dd22ba`, rama `JeshuF/next-fase4b-controller`, encima del último commit de OST-504c

## Objetivo
Un escenario puede pedir a un puerto de TRex conexiones TCP entre una red de clientes y una de servidores, en vez de streams. Se lanza con `ostinato-cli run` o como trabajo del Controller, se para como cualquier otro, y el informe dice cuántas conexiones se intentaron, se establecieron y fallaron.

Dos partes, dos commits: **A**, drone; **B**, los clientes. B necesita A.

## Lo que hay hoy (evidencia)
- El motor existe desde OST-407b y nadie puede usarlo: `validateAstf()`, `trexAstfJob()` y `TrexAstfRun` (`server/engines/trexastf.*`), y `run_astf()` en `server/engines/trex/ost_trex_run.py:229`. drone ni siquiera lo compila; solo lo ejecuta `tst_trexastf`, con el TRex falso.
- **ASTF coge el servidor TRex entero**, que tiene que tener 2 puertos justos (`ost_trex_run.py:237-242`). En drone cada puerto del servidor es un `EnginePort` con su `TrexStlBackend`, y ninguno sabe de los demás (`createTrexPorts()`, `server/engines/trexstl.cpp:448`).
- `ScriptBackend` ya guarda cada ejecución en un `std::shared_ptr<EngineScript>` que otros hilos pueden leer (`sharedRun()`), y todo lo que rodea a una transmisión de un puerto funciona con eso: `getStats`, `stopTransmit`, `waitForEngines()`, `Safety/MaxDuration`, el registro, el fin de la reserva, el último cliente que se va y `JobStore`.
- Con un puerto que transmite, `acquireLease` contesta `port_busy` (`server/myservice.cpp:508`) y `prepare()` se niega.
- Parar no pide reserva, a propósito (ADR-0006, decisión 2).
- drone toma siempre la llave de un solo puerto a la vez (`portLock`, visto en todo `server/myservice.cpp`).
- El manifiesto ya tiene la función `stateful_tcp` desde ADR-0005, y ningún motor la pone a `true`.
- Un documento de escenario rechaza las claves que no conoce (`checkKeys()`, `common/scenario.cpp:53`): un cliente anterior no ejecuta a medias uno con ASTF.

## Cambios frente al plan (los apruebas con el brief)
1. **Una llamada nueva en drone en vez de tres.** El plan pedía `startEngineJob`, `stopEngineJob` y `getEngineJob`. ASTF pasa a ser lo que transmite un puerto, así que solo hace falta la de arrancar: parar es `stopTransmit`, y el estado sale en `getStats`. Todo lo que hoy vigila una transmisión vale sin escribirlo otra vez, y la GUI de hoy ve el puerto transmitiendo y lo puede parar.
2. **Se reserva el puerto que se nombra, no los dos.** Mientras ASTF corre, drone ocupa él mismo los demás puertos del servidor: nadie los puede reservar ni arrancar. Si al empezar alguno está reservado o transmite, no se arranca. La garantía es la misma y el cliente no tiene que saber qué puertos comparten servidor. A cambio, **quien haya reservado los dos por su cuenta tiene que soltar el otro**: el error lo dice.
3. **El perfil viaja como un mensaje con sus siete campos, no como un texto JSON.** No hace falta el límite de 64 KiB ni el campo `kind`.
4. **Se anuncia con `stateful_tcp`, que ya existía para esto,** en vez de con una función `astf` nueva.
5. **En el Controller, un `operator` no puede lanzar ASTF con los límites de fábrica.** La velocidad de ASTF no se sabe antes de enviar, y `Limits/MaxRate` vale 1 Gbit/s: se rechaza, como en drone. Lo lanza un `admin` con `override_limits`, que queda en el registro, o cualquiera si la instalación pone `Limits/MaxRate=0`. La alternativa sería contar la media que se pide (conexiones por segundo por bytes de cada una), que TCP puede superar de largo en un momento dado: un límite que no limita.

## Comportamiento deseado

### A. drone

**Protocolo** (`common/protocol.proto`), todo al final de lo suyo:

```proto
// TCP connections between two networks, on a port whose manifest has stateful_tcp
message AstfProfile {
    optional string client_net = 1;             // "16.0.0.0/24"
    optional string server_net = 2;
    optional double connections_per_sec = 3;
    optional double duration_sec = 4;
    optional uint32 request_bytes = 5;
    optional uint32 response_bytes = 6;
    optional uint32 server_port = 7;
}

message AstfRequest {
    required PortId port_id = 1;
    optional AstfProfile profile = 2;
}

// Of the last transmit of the port, if it was a startAstf
message AstfStats {
    optional uint64 attempted = 1;
    optional uint64 established = 2;
    optional uint64 closed = 3;
    optional uint64 errors = 4;
    optional string notes = 5;      // what went wrong with the connections
}

// PortStats
optional AstfStats astf = 34;

// OstService, al final
rpc startAstf(AstfRequest) returns (Ack);
```

`AstfProfile` y `AstfStats` de C++ desaparecen: se usan los mensajes. Un campo que falta vale 0 o vacío y `validateAstf()` lo rechaza.

**`validateAstf(const OstProto::AstfProfile &)`** pasa a `common/astfprofile.{h,cpp}`, con sus reglas de hoy y dos cambios: los nombres de los campos son los del mensaje (`client_net`…), y `server_port` se mira también por arriba (65 535). `trexAstfJob()` se queda en el servidor.

**`startAstf`**, por este orden, y nada se toca hasta pasar todas las comprobaciones:
1. El puerto existe y su motor tiene ASTF; si no, error.
2. Se toman las llaves de escritura de **todos** los puertos del servidor, de menor a mayor id, y se tienen hasta que el proceso arranca. Se sueltan antes de `waitForEngines()`.
3. Quien llama tiene la reserva del puerto nombrado: `Access::Owner`. Si está libre, `error_code` `lease_required`; si no, lo que diga `leaseRefusal()`.
4. Los demás puertos del servidor están **sin reserva, tampoco de quien llama**: `leases_.access(id, 0)` da `Access::Free`. Con la conexión 0 y no con la de quien llama: a quien perdió antes una reserva de ese puerto le daría `Lost`, y no tendría nada que soltar. Así, mientras ASTF corre, ninguno tiene una reserva que pueda vencer, y drone no dirá que ha parado un puerto que sigue ocupado. Con reserva, `port_leased` y un texto que dice que ASTF coge el servidor entero y qué puerto hay que soltar. Y ninguno transmite **ni está arrancando**, tampoco el nombrado: se mira con `isTransmitOn()`, no con `state()`, que en un STL que aún conecta es `Preparing`. A diferencia de `startTransmit`, un puerto que ya transmite es un error.
5. Los límites: con `Safety/AllowedTargets`, `Safety/MaxRate` o `Safety/MaxPacketRate` se rechaza, y con `duration_sec` por encima de `Safety/MaxDuration`, también. Cada texto dice qué clave de `drone.ini` lo impide. El corte de `MaxDuration` sigue valiendo, y cuenta también los 10 s que se dan a las conexiones para cerrarse.
6. `validateAstf()`: todos los problemas en un solo texto.
7. Lo de `startTransmit` desde ahí: `start` en el registro antes de arrancar, y si no se puede escribir no se envía; `starting_`, `stopAsked_`, `txDeadline_`, `startNo_`, `waitForEngines()`. **El cuerpo de la segunda pasada de `startTransmit()` se saca a una función que usan las dos llamadas**, sin cambiar lo que hace `startTransmit`.

**Mientras corre:**
- Los demás puertos del servidor se ven transmitiendo (`is_transmit_on`), así que `acquireLease` da `port_busy`. Arrancar streams en cualquiera de ellos, **incluido el nombrado**, es un error que dice qué puerto tiene el trabajo.
- **`stopTransmit` sobre cualquiera de ellos para el trabajo.** `MyService` cambia el puerto pedido por el que tiene el trabajo, y el registro lo cuenta en ese.
- El registro lleva **un** `start` y **un** `stop`, del puerto nombrado. En el `start`, `engine` es `"trex-astf"`, `ports` son los ids del servidor y `astf` los siete campos; los campos de los streams y de los destinos van a `null`.

**`getStats`** añade `astf` si lo último que arrancó en ese puerto fue un ASTF. `notes` es lo que hoy devuelve `connectionErrors()`: que fallen conexiones no es un fallo del motor. Los contadores de paquetes del puerto no se mueven con ASTF.

**Cómo se monta:**
- `TrafficBackend` gana cuatro métodos con un valor por defecto que dice «no tengo»: preparar un ASTF, los ids de los puertos que cogería, el puerto que tiene ahora el trabajo y los contadores. Los demás motores no cambian.
- `TrexStlBackend` los implementa. Los de un mismo servidor comparten un objeto pequeño con los ids y la ejecución de ASTF en curso, con su propio mutex, que no se tiene cogido mientras se espera a nada.
- `ScriptBackend` admite que el trabajo preparado no sea de streams: otros nombres de contadores, que **no** se suman a los paquetes del puerto (`counters()`, `rates()`, `retire()`).
- `TrexAstfRun` se borra, porque su trabajo lo hace `ScriptBackend`. Los casos de `tst_trexastf` se quedan con las mismas comprobaciones, sobre el motor de verdad.
- El manifiesto de los puertos de TRex pone `stateful_tcp` a `true`. Que el servidor esté en modo ASTF solo se sabe al conectar: si está en el otro, sale el error de TRex.

**Precisiones** (31-dic, al encargarla; no cambian el comportamiento de arriba):
- **El servidor está ocupado mientras vive el proceso** (`EngineScript::isAlive()`), también mientras se para o si TRex falló y aún no ha acabado: hasta entonces hay un «puerto que tiene el trabajo» y los demás se ven transmitiendo. Esa consulta no necesita la llave de ningún puerto.
- **Un envío que acabó en otro puerto puede tener su proceso aún vivo.** Pasadas las comprobaciones, y antes de preparar, `startAstf` cierra lo de los demás con `logStop()` y `stop()`, que espera a ese proceso, como hace `prepare()` con el suyo.
- **Parar a través de otro puerto no puede cortar otra cosa.** `stopTransmit` busca sin llaves qué puerto tiene el trabajo, y ya con la llave de ese puerto comprueba que lo sigue teniendo y apunta su `startNo_`; en la segunda vuelta solo lo para si no ha vuelto a arrancar.
- **Nada se retira hasta aceptar el perfil:** límites y `validateAstf()` van antes de `retire()`; un ASTF rechazado deja los contadores del anterior.
- **Un ASTF no mira ni limpia los cambios pendientes de los streams** (`isDirty()`): el siguiente envío de streams los aplica como siempre.
- **El objeto que comparten los puertos de un servidor no es dueño de la ejecución** (`std::weak_ptr`): lo es `run_`. El puntero se copia con su mutex y se pregunta ya sin él.

**Alcance A:** `common/protocol.proto`, `common/astfprofile.{h,cpp}` (nuevos), `common/CMakeLists.txt`, `server/engines/{trexastf,trexstl,scriptbackend}.{h,cpp}`, `server/trafficbackend.h`, `server/myservice.{h,cpp}`, `server/CMakeLists.txt`, `tests/{tst_trexastf,tst_trexstl,tst_myservice,tst_compatfixtures}.cpp`, `tests/{compatfixtures,fakedrone}.h`, `tests/CMakeLists.txt`, `tests/compat/README.md` y dos archivos nuevos, `tests/compat/rpc/startAstf.{req,resp}`. Los demás de `tests/compat/` no se tocan.

### B. Los clientes

**Escenario:** un puerto lleva `astf` en vez de `streams`:

```json
{"agent": "127.0.0.1:7878", "port": "trex:0",
 "astf": {"client_net": "16.0.0.0/24", "server_net": "48.0.0.0/24",
          "connections_per_sec": 100, "duration_sec": 10,
          "request_bytes": 100, "response_bytes": 1000, "server_port": 80}}
```

- Se lee y se escribe con el JSON de protobuf, como `stream`: un campo desconocido o de otro tipo es un error. `validateScenario()` pasa `validateAstf()` y antepone `ports[i].astf.` a cada campo.
- Con `astf`, las claves `streams`, `transmit_mode`, `exact_rates` y `stream_stats` son `unknown_key`. El puerto cuenta como uno que envía.
- `version` sigue en 1.

**`checkFit()`:** sin `stateful_tcp` en el manifiesto, `unsupported_feature` en `ports[i].astf`; con un límite de velocidad, `rate_unknown`. Nada más se mira de ese puerto.

**`ScenarioRunner`:** un puerto con ASTF se reserva como los demás, pero **no se tocan sus streams ni su modo**, y que tenga streams no es un error (`port_has_streams` y `--replace-streams` no van con él). Se arranca con `startAstf`; esperar, el plazo, cancelar y parar son los de siempre. Su resultado lleva `agent`, `port`, `role`, `tx_seconds` y `astf` con los cuatro contadores y `notes`, y no los campos de paquetes ni `rate`. El avance (`progress`) lleva también `astf`. El código sigue siendo 0 aunque fallen conexiones, pero **el informe lleva un aviso en `warnings` si no se estableció ninguna o hay errores**, para que un script no lo dé por bueno.

**CLI y Controller:** sin opciones ni rutas nuevas. `validate`, `run`, `schedule` y las rutas de trabajos aceptan esos documentos. El `rate_unknown` del Controller dice cómo se lanza: `override_limits`, de un `admin`.

**Precisiones** (31-dic, al encargarla; no cambian el comportamiento de arriba):
- **Lo que contó el envío anterior no es de este:** drone guarda `astf` hasta el siguiente arranque del puerto. Si la ejecución se cancela antes de arrancar ese puerto, su resultado no puede llevar los contadores de otra.
- **Un puerto con ASTF conserva su modo, sus streams y sus estadísticas por stream:** ni `modifyPort`, ni `getStreamIdList`, ni `deleteStream`, `addStream`, `modifyStream`, `build`, `clearStreamStats` o `getStreamStats` van con él.
- **`astf` es `null`** en el resultado y en el avance si drone no lo da.
- **Los avisos** dicen el agente y el puerto, y solo salen de un puerto que arrancó: uno si no se estableció ninguna conexión y, si no, otro con `notes` si hubo errores o `notes` no está vacío. drone cuenta en `notes` las conexiones que faltan, o las cortadas al final, aunque TRex no cuente ningún error (lo vio la sesión principal al revisar).
- **Un `astf` que no se puede leer** es `invalid_value` en `ports[i].astf`; lo que rechaza `validateAstf()`, `out_of_range` en `ports[i].astf.<campo>`.
- **Que el escenario use otro puerto del mismo servidor no se mira antes:** lo rechaza drone al arrancar (`port_leased`) y la ejecución para lo que ya envíe.

**Alcance B:** `common/scenario.{h,cpp}`, `runner/scenariorunner.{h,cpp}`, `tests/{tst_scenario,tst_scenariorunner,tst_cli,tst_jobmanager}.cpp` y `tests/fakedrone.h`. `cli/` y `controller/*.cpp` solo si un test demuestra que hace falta.

## Fuera de alcance
- La GUI: ve el puerto transmitiendo y lo puede parar, pero no crea un ASTF ni enseña sus conexiones.
- UDP, IPv6, TLS, HTTP, varios perfiles, latencia y más de un par de puertos.
- Los paquetes y bytes por puerto durante ASTF: TRex los tiene, pero no se puede comprobar aquí cómo los da.
- El SDK (OST-506) y los eventos en vivo (OST-505b).
- Comprobar que las dos redes caben en `Safety/AllowedTargets`: con destinos permitidos se rechaza cualquier motor externo, como hoy.

## Interfaces y compatibilidad
- **Protobuf:** un método al final de `OstService` (índice 31), tres mensajes y un campo opcional. Un cliente 1.3.0 no los ve. Los fixtures de la 1.3.0 no cambian; `OstProto.PortStats.astf` entra en `compatFieldsAfterFixtures()`.
- **Un drone anterior no anuncia `stateful_tcp`:** el cliente se para antes de cambiar nada.
- **Sesiones y PCAP:** nada. El perfil no se guarda en el puerto.
- **Windows y Linux:** igual. TRex solo existe en Linux, pero su cliente en Python puede estar en cualquiera.

## Dependencias y licencia
- Ninguna nueva.

## Tests
Primero en rojo, con su mensaje.

**A.** En `tst_myservice`, con dos puertos de un motor de mentira que comparten servidor:
- `astfNeedsALease`: sin reserva, `lease_required`; no arranca nada y queda un `refused`.
- `astfNeedsTheWholeServer`: el otro puerto está reservado por otro, por quien llama, transmite o está a medio arrancar; y el nombrado ya transmite.
- `astfAfterALostLease`: quien perdió la reserva de los dos y solo recupera la del nombrado puede arrancar.
- `astfWaitsForNobodyToSlipIn`: mientras se prepara, otro cliente pide la reserva del otro puerto; espera y recibe `port_busy`.
- `stlWhileAstfRefused`: en el otro puerto y en el nombrado, con ASTF en marcha y a medio arrancar.
- `stopOnAnyPortStopsAstf`: un `start` y un `stop` en el registro, con `stopped` y quién fue.
- `leaseExpiryStopsAstf` y `lastClientStopsAstf`.
- `astfNotSentWithoutALog`: si el registro no se puede escribir, no arranca.
- `astfOnAnotherEngineIsRefused`: un puerto pcap.

En `tst_trexstl`, con el TRex falso y Python:
- `astfTakesTheOtherPort`: los dos se ven transmitiendo; al acabar, los dos libres, y un STL arranca después.
- `astfRunReports`: los contadores y `notes`; los paquetes del puerto no se mueven, y los contadores se van con el siguiente STL.
- `astfIsLimited`: una fila por clave de `Safety/`, y una que cabe.
- `astfInvalidProfileRunsNothing`.

`tst_trexastf` conserva sus casos. `tst_compatfixtures`: 32 métodos.

**B.**
- `tst_scenario`: ida y vuelta de un documento con `astf`; una fila por campo malo, clave desconocida y clave de más.
- `tst_scenariorunner`: `astfRuns` (una sola `startAstf`; ni streams, ni modo, ni `startTransmit`), `portWithStreamsKeepsThem`, `agentWithoutAstfRefuses` (nada cambiado), `cancelStopsAstf`, `failedConnectionsAreReported` (código 0 y aviso: con errores, y sin ninguna conexión; sin aviso si todo va bien).
- `tst_jobmanager`: con el límite de fábrica se rechaza con `rate_unknown`; con `override_limits` de un `admin`, corre.
- `tst_cli`: `validate` y `schedule` de un documento con ASTF.

**Rendimiento:** no aplica: nada de esto pasa por cada trama.

## Condiciones para parar
- Hay que cambiar lo que hace `startTransmit` para compartir su código.
- Hace falta la llave de un puerto teniendo cogida `stopLock_`, la de la tabla de reservas o la del servidor compartido.
- Un fixture de la 1.3.0 cambia.
- El script de Python necesita cambios.

## Criterios de aceptación
- [ ] Tests rojos vistos, y verdes en las cinco configuraciones; ni un aviso ni un informe de ASan o UBSan.
- [ ] Sin reserva no se envía nada, y perderla para ASTF.
- [ ] Ningún puerto del servidor se puede reservar ni arrancar mientras corre, y parar en cualquiera lo para.
- [ ] Un drone o un motor sin ASTF se rechaza antes de cambiar nada.
- [ ] `ENGINE_ADAPTERS.md`, `SCENARIO_FORMAT.md`, `SAFETY.md`, `CONTROLLER.md`, `ARCHITECTURE.md`, `SECURITY_MODEL.md` y `CLAUDE.md` al día (los escribe Opus).
- [ ] `git diff --check` limpio.

## Riesgo que queda
**Nadie ha probado esto con un TRex de verdad**, ni aquí ni en OST-407b: los tests usan uno falso, escrito a partir de su documentación. Hasta probarlo en un laboratorio con un servidor TRex en modo ASTF, `ENGINE_ADAPTERS.md` lo dirá.
