# Brief de implementación — OST-504a: trabajos en la API

- **Plan:** `docs/superpowers/plans/2026-12-24-ostinato-next-fase4-api-seguridad-protocolos-gui.md`, tarea OST-504a; [ADR-0006](../../next/ADR-0006-controller.md), decisiones 2, 3, 4, 7 y 8; AUT-001, AUT-004, SEC-001, SEC-006; Master Plan §31.2 y §31.3
- **Riesgo (§34.7):** crítico — es la primera vez que una petición a la API envía tráfico de verdad
- **Worktree:** `.claude/worktrees/next-fase4-dd22ba`, rama `JeshuF/next-fase4b-controller`, base `99ef34e`

## Objetivo
Un `operator` manda un escenario a la API, lo arranca, ve cómo va, lo para y lee el resultado. Si el Controller muere, el tráfico para solo.

## Lo que hay hoy (evidencia)
- `ScenarioRunner::run()` (`runner/scenariorunner.cpp:1003`) ya hace el trabajo entero: comprueba, reserva, prepara, transmite, para y suelta. Bloquea su hilo con bucles de eventos anidados y no usa nada global.
- **No dice en qué fase está.** Devuelve un `RunCode` al final (`runner/scenariorunner.h:34`); durante la transmisión llama a `progress` una vez por segundo.
- La cancelación se mira antes de preparar cada puerto, antes de arrancar y cada 100 ms al transmitir. **No se mira dentro de una llamada:** `modifyStream` y `build` pueden durar 300 s cada una (`runner/droneclient.h`, `kBuildTimeoutMs`). En ese momento aún no se ha enviado nada, y no se envía después.
- **Un drone que enmudece retrasa la parada de los demás.** `transmit()` pregunta puerto a puerto con 20 s de plazo (`kCallTimeoutMs`) y mira la cancelación entre vueltas; `stopStarted()` (`:824`) espera después 5 s por **cada** puerto del mudo. Mientras, la reserva de los otros se renueva sola y siguen enviando: 40 s con un mudo de cuatro puertos. Los `startTransmit` también van seguidos sin mirar la cancelación.
- **Parar un puerto de TRex o MoonGen tarda de verdad:** `ScriptBackend::stop()` (`server/engines/scriptbackend.cpp`) espera al proceso, con 5 s de cortesía antes de cortarlo.
- Un puerto que solo recibe no se reserva, y el runner borra las cuentas de todos sus streams antes de arrancar.
- **Los streams se quedan en drone al acabar:** el siguiente trabajo en ese puerto falla con `port_has_streams` si no pide `replace_streams`, que borra todos los del puerto, también los que alguien puso con la GUI.
- **Con un drone sin reservas (1.3.0) el runner sigue adelante sin ella** (`acquireLeases()`, `runner/scenariorunner.cpp:602`): nada pararía ese tráfico si el Controller muere.
- `policyIssues()`, que cita el plan, **no existe**. `SafetyPolicy` (`server/safetypolicy.h`) trabaja sobre las tramas ya construidas dentro de drone, y lee las claves `Safety/`.
- La comprobación de lo que un motor no sabe hacer está en `checkFit()` (`runner/scenariorunner.cpp:878`), mezclada con la pregunta a drone.
- La función de una ruta contesta en el hilo principal y no puede esperar a un drone.
- El registro de agentes guarda una copia de los puertos (`speed_mbps` incluido) y de los manifiestos; no ofrece a nadie la dirección, el token ni la huella (`controller/agentregistry.h`).
- El cuerpo más grande que admite una ruta es lo que cualquiera **sin clave** puede hacer retener: unas 3 veces su tamaño en cada una de 64 conexiones (`docs/next/CONTROLLER.md`). Hoy, 8 KiB. Ninguna respuesta pasa de 768 KiB.
- El texto de `port_has_streams` nombra una opción de la línea de comandos (`runner/scenariorunner.cpp:303`).

## Cambios frente al plan (los apruebas con el brief)
1. **Las reservas sueltas por la API (`POST /ports/{id}/leases`, `DELETE /leases/{id}`) pasan a una tarea propia, OST-504c**, después de esta y antes del SDK (OST-506), que las usa. Un trabajo ya reserva sus puertos él solo. Las sueltas piden otra cosa: una conexión viva por reserva y pasarla del Controller al trabajo y de vuelta sin que caduque. No se pierde nada, y lo crítico queda más pequeño.
2. **Un trabajo solo corre en un drone con reservas.** En uno 1.3.0 falla con `leases_unsupported` antes de cambiar nada, porque nada pararía su tráfico si el Controller muere. La GUI y la CLI siguen funcionando con ellos.
3. **El tope de velocidad se aplica a lo que el escenario pide**, con la velocidad del puerto que dice drone en ese momento. Un stream sin velocidad fijada («lo más rápido posible») cuenta como que lo supera. Lo que sale de verdad por el cable lo limita `Safety/` en drone, que cuenta tramas: `CONTROLLER.md` dirá que quien necesite una garantía ponga los dos.
4. **El escenario puede tener 1 MiB**, no los 16 de la línea de comandos. Con 1 MiB, alguien sin clave podría hacer retener unos 200 MB; con 4 serían 800, y con 16, 3 GB. Cuántos streams caben se mide y se escribe en la guía. Mirar la clave en la cabecera, antes de recibir el cuerpo, quitaría ese riesgo: es viable (`watch()` ya ve la cabecera entera) y se propondrá en OST-504c.
5. **Que otro tenga el puerto se sabe al arrancar, no con un 409.** Preguntarlo haría esperar a la API, y la copia del registro puede tener más de 10 s. El trabajo acaba `failed` con `port_leased` y el dueño. Entre dos trabajos del mismo Controller sí hay 409, al momento.
6. **Sin orden fijo al reservar:** drone contesta sí o no en el acto y nadie espera a nadie, así que no puede haber bloqueo mutuo.

## Comportamiento deseado

### Rutas
| Ruta | Papel | |
|---|---|---|
| `POST /api/v1/scenarios/validate` | viewer | comprueba un escenario: 200 con `warnings`, o 422 con `issues` |
| `POST /api/v1/jobs` | operator | crea un trabajo en `draft`: 201 |
| `GET /api/v1/jobs?limit=&before=` | viewer | del más nuevo al más viejo, 100 como mucho por respuesta |
| `GET /api/v1/jobs/{id}` | viewer | uno, con su error y sus `issues` |
| `POST /api/v1/jobs/{id}/start` | operator | 202 |
| `POST /api/v1/jobs/{id}/stop` | operator | 202; cualquier `operator` para cualquier trabajo |
| `GET /api/v1/jobs/{id}/stats` | viewer | los últimos contadores mientras transmite |
| `GET /api/v1/jobs/{id}/artifacts` | viewer | qué archivos tiene: nombre, bytes y SHA-256 |
| `GET /api/v1/reports/{id}` | viewer | el informe; el id es el del trabajo |
| `DELETE /api/v1/jobs/{id}` | admin | lo borra con sus archivos; 409 si está en marcha |

- **El cuerpo de `validate` y de `POST /jobs` es el escenario tal cual** (`docs/next/SCENARIO_FORMAT.md`), y las opciones van en la dirección: `timeout_sec`, `replace_streams`, `override_limits`. Así el SHA-256 guardado es el del archivo del usuario, y ningún número grande (la semilla) pasa dos veces por JSON. Una opción desconocida o mal escrita: 400.
- **Lo que se comprueba al crear, sin preguntar a drone:** el documento; que cada drone esté dado de alta (422 `unknown_agent`); los topes; y, con la copia del registro, si el puerto existe y si su motor sabe hacer lo que se pide. Lo que no se puede comprobar (drone sin contestar, manifiesto recortado) es un aviso en `warnings`, no un error. **La comprobación que vale es la de `start`**, que hace el runner con drone delante y antes de cambiar nada.
- **`Idempotency-Key`** (cabecera, de 1 a 128 caracteres de `A-Z a-z 0-9 . _ -`): la misma clave de API con el mismo valor, cuerpo y opciones devuelve el mismo trabajo, con 200; con otro cuerpo u otras opciones, 409. Dura lo que el trabajo.
- **`start` y `stop` se pueden repetir:** `start` de uno en marcha y `stop` de uno acabado contestan 202 sin hacer nada. `start` de uno ya acabado: 409. `stop` de un `draft` lo deja `cancelled`.
- **`start`, 409:** `port_in_use` si otro trabajo en marcha de este Controller usa uno de sus puertos, con el id de ese trabajo. **Cuentan también los que solo reciben**, porque el segundo borraría las cuentas del primero, y se compara el puerto ya resuelto: `eth0` y `0` pueden ser el mismo. Se resuelve con la copia del registro y con la misma regla que `findPort()`; si la copia no sabe qué puerto es (drone sin contestar aún), 409 `agent_not_ready`. `agent_refused_token` si el drone ya rechazó el token, porque repetirlo haría que castigase a toda la dirección. **429** `too_many_jobs` con 16 en marcha.

### Estados
`draft → validating → reserving → preparing → running → stopping → completed | failed | cancelled`, y `lost`.

- El runner gana un aviso de fase, `RunOptions::phase`, que solo informa.
- `RunCode::Ok` es `completed`; `Cancelled`, `cancelled`; todo lo demás, `failed` con el código del runner. Llegar a `timeout_sec` para el tráfico y es `failed` con `timeout`, con el informe de lo que se envió, como en la CLI.
- `stop_requested` dice que se pidió parar aunque la fase no haya cambiado.
- **`lost`:** al arrancar, lo que figuraba en marcha. Drone ya lo paró al caducar la reserva (30 s como mucho).

### Parar a tiempo (en el runner)
**Con un drone mudo, los demás paran en 10 s como mucho desde que se pide**, aunque se esté transmitiendo o arrancando.

- `RunOptions::callTimeoutMs`: 20 s por defecto, como hoy, y 5 s en los trabajos. Vale para `getStats`, `startTransmit`, `renewLease` y `stopTransmit`.
- **Un puerto de motor externo se para el último y con 20 s:** tardar no es estar mudo.
- Al parar, una llamada por drone con todos sus puertos, y no una por puerto: drone ya los para a la vez.
- **A un drone que no contestó una vez no se le espera otra:** `keepLease()`, y su reserva caduca. Sin reserva (la CLI con uno 1.3.0) nada más pararía su tráfico: se le pide una vez más, el último.
- La cancelación se mira también entre un arranque y el siguiente, y entre la lectura de un puerto y la del siguiente: con un drone lento de muchos puertos, una vuelta entera puede ser larga. Entonces hay puertos en marcha con el resultado `Cancelled`, y hoy `run()` no para nada en ese caso porque supone que `transmit()` ya lo hizo: tiene que pararlos.
- La CLI gana lo de no repetir la espera y parar por drone; sus plazos no cambian.

### El trabajo
- `JobManager` (`controller/jobmanager.{h,cpp}`): un hilo por trabajo en marcha, con un `ScenarioRunner`. El hilo deja su estado y sus contadores tras un mutex, como los agentes, y **no toca la base de datos ni el registro de auditoría**: eso lo hace el hilo principal.
- La dirección, el token y la huella salen de `AgentRegistry` por una función que ninguna ruta usa, para los drones de ese escenario y nada más. El trabajo se queda con su copia: un `PATCH` posterior no lo toca.
- El runner acepta 1 MiB como mucho por respuesta, igual que el registro de agentes. La GUI y la CLI siguen con 64.
- **Las cuentas por stream se piden por partes, para que un trabajo correcto no pierda su informe al final.** Hoy `readStreamStats()` pide todas las del puerto: con 1 MiB caben entre 5400 y 6800 (calculado, con todos los campos), y ahí entran también las tramas firmadas que mande cualquier otro mientras dura el envío. Los trabajos piden solo los GUID del escenario, los de todos sus puertos, de 1000 en 1000 (unos 200 KB). **Si ningún stream lleva firma no se pregunta:** una lista vacía significa «todos». La CLI sigue como hoy.
- El dueño de la reserva es `controller job <8 primeros caracteres del id>`: lo ven los demás clientes de drone.
- **Borrar un agente con un trabajo en marcha: 409 `agent_in_use`.** Todo ocurre en el hilo principal, así que no hay carrera.
- Todo texto que venga de drone se corta a 256 caracteres antes de guardarlo o contestarlo, como en el registro de agentes (`kMaxText`).

### Topes (`controller.ini`)
| Clave | Por defecto | |
|---|---|---|
| `Limits/MaxRate` | 1000 | Mbit/s en el cable, por puerto; 0, sin tope |
| `Limits/MaxDuration` | 3600 | segundos por trabajo; 0, sin tope |
| `Storage/MaxBytes` | 2147483648 | de los archivos de los trabajos |

- En modo secuencial se mira cada stream; en intercalado, la suma. Con FCS, preámbulo y separación entre tramas, y ninguna trama cuenta menos de 64 bytes, como en drone. **Con ráfagas limita la media, no el pico.** Error: 422 `rate_over_limit` con el campo.
- `timeout_sec`: 300 por defecto, como la CLI. Por encima de `MaxDuration`: 422 `duration_over_limit`.
- `override_limits=true` pide `admin` (403 si no) y queda en el registro. Vale para ese trabajo, y solo un `admin` puede hacer `start` de él.
- La velocidad se comprueba **otra vez al arrancar**, con la que drone dice en ese momento (`RunOptions::maxBitsPerSec`): `line_percent` depende de ella.

### Archivos
- `jobs/<uuid>/scenario.json` (los bytes que llegaron) y `jobs/<uuid>/report.json`. El UUID lo pone el Controller; un id de la dirección solo se busca en la tabla, nunca acaba en una ruta.
- Tabla `jobs`: id, creación, quién, estado, SHA-256, opciones, inicio, fin, error, `Idempotency-Key` y bytes.
- Más de `Storage/MaxBytes`, **o 10 000 trabajos guardados**: 507 `storage_full`, y nada se borra solo. Los bytes se miran también en `start` (lo añadió Opus al revisar): si no, miles de borradores pequeños llenarían el disco con sus informes. Sin el segundo tope, un cliente en bucle con escenarios de 300 bytes crearía millones de carpetas antes de llegar a los 2 GiB. Borrar un trabajo quita esos dos archivos y la carpeta si queda vacía, nada más.
- Un informe que no cabe en una respuesta se da sin las estadísticas por stream y con un aviso; el archivo está entero.

### Registro de auditoría
`job_created`, `job_started`, `job_stop_requested`, `job_ended` y `job_deleted`: clave, trabajo, SHA-256 del escenario, drones y puertos, si se saltan los topes, y el resultado. **`job_started` se escribe antes de arrancar: si no se puede, 503 y no se arranca.** Ningún token ni `lease_id`.

- **Cada `job_started` tiene su `job_ended`**, también tras morir el Controller: al marcar `lost` en el arranque se escribe con ese resultado.
- `job_created` y `job_deleted` cambian la base de datos: van con `logAndRun()`, como las altas de agentes, y si no se pueden apuntar, 503. No llevan `appendLimited()`: un `operator` no pasa de 10 000 altas, y para seguir haría falta un `admin` que borre.
- Un `stop` repetido no se apunta otra vez.

### Al cerrar el Controller
Pide parar a todos los trabajos a la vez y espera 10 s en total. A los que queden les corta la conexión: su reserva caduca y drone los para. Esos quedan `lost`.

### Precisiones para el encargo B (Opus, tras revisar el A)
- **Orden al arrancar:** releer `scenario.json` y comprobar su SHA-256 (si no es el guardado, 409 `scenario_changed`); las comprobaciones de `start`; `job_started` en el registro; el estado en la base de datos (si falla, `job_ended` con ese resultado y 500); y solo entonces el hilo.
- **En la base de datos solo hay `draft`, `running` y los finales.** La fase viva está en el hilo: tras morir el Controller basta con buscar `running`.
- **Parar nunca se niega.** Si `job_stop_requested` o `job_ended` no se pueden escribir, se dice por stderr y se para igual.
- **Al acabar:** `job_ended`, los archivos y el estado, en el hilo principal, que se entera por una señal encolada. El hilo del trabajo ya deja el informe serializado y con su SHA-256: la API no espera a eso.
- **`report.json` está entero. Si no cabe en una respuesta (768 KiB), también se guarda `summary.json`**, el mismo sin las cuentas por stream y con un aviso, y ese es el que da la ruta. Borrar un trabajo quita esos tres nombres, y la carpeta si queda vacía.
- **El puerto se resuelve igual al crear y al arrancar**, con la copia del registro: al crear, uno que no existe es 422 `port_not_found`, y uno que no se sabe, un aviso; al arrancar, cualquiera de los dos es 409 `agent_not_ready`.
- `timeout_sec`: entero de 1 a 1 000 000 (no cabe más en los milisegundos del runner). Sin él, 300 o `MaxDuration` si es menor.
- `validate` usa las mismas opciones y la misma función que `POST /jobs`, sin guardar nada. La lista de trabajos no lleva `issues` ni `warnings`.
- `Idempotency-Key` se mira antes que los topes y que el sitio que queda: repetir una petición ya aceptada no puede fallar.
- `closed` se escribe en el registro después del último `job_ended`: `main()` cierra los trabajos antes de destruir la API.

## Alcance permitido
- Crear: `controller/jobmanager.{h,cpp}`, `tests/tst_jobmanager.cpp`
- Modificar: `controller/{agentregistry,httpapi,settings,store}.{h,cpp}`, `controller/main.cpp`, `controller/openapi.json`, `controller/CMakeLists.txt`; `runner/scenariorunner.{h,cpp}` y, si hace falta para los plazos, `runner/droneclient.{h,cpp}`; `cli/clicommands.cpp` (solo el texto de `port_has_streams`); `tests/{tst_controller,tst_scenariorunner,tst_cli}.cpp`, `tests/fakedrone.h`, `tests/CMakeLists.txt`

Dos encargos, en este orden: **A**, el runner (fases, reserva obligatoria, parar a tiempo, tope de velocidad, tope de respuesta, comprobación sin drone, texto neutro); **B**, el Controller. Un solo commit.

**Documentos (los hace Opus, no el implementer):** `CONTROLLER.md`, `SECURITY_MODEL.md`, `ARCHITECTURE.md`, `CLAUDE.md`, `README.md`; OST-504c en el plan de la fase; y `ADR-0006`, cuya decisión 7 («409 for a port that somebody else holds») y consecuencia «A job that finds its port taken fails with 409» dejan de ser ciertas para quien no es del Controller (cambio 5).

## Fuera de alcance
- `server/`, `rpc/`, `common/`, `client/`; los fixtures de `tests/compat/`
- Las reservas sueltas (OST-504c), TRex ASTF (OST-504b), los eventos en vivo (OST-505b), el CSV (OST-534a)
- Descargar el escenario guardado, repetir un trabajo acabado, programar trabajos

## Interfaces y compatibilidad
- C++: `RunOptions` gana `phase`, `requireLease`, `maxBitsPerSec`, `callTimeoutMs` y `ownStreamsOnly`, por defecto como hoy; `ScenarioRunner` gana el tope de respuesta, 64 MiB por defecto. La CLI no cambia de códigos, textos ni plazos; solo para antes cuando un drone enmudece.
- `checkFit()` se parte: la función sin drone recibe la velocidad y el manifiesto, y la usan el runner y el Controller. Una sola regla.
- Protobuf, sesiones y PCAP: nada.
- Base de datos: una tabla más, sin cambio de versión (aún no hay release).
- Dependencias: ninguna.

## Tests (rojos primero)
- **Runner:** `phasesInOrder`, `noLeasesNoRun` (y nada escrito en drone), `rateOverLimitIsRefused_data` (secuencial, intercalado, `line_percent`, sin velocidad), `answerOverLimitFailsTheRun`, `stopReachesTheOthersWhenOneIsMute_data` (mudo al transmitir, al arrancar y al parar, con cuatro puertos; los demás reciben la parada en 10 s como mucho), `cancelBetweenStarts` (los que arrancaron se paran), `slowStopOfAnEngineIsNotMute`, `manyStreamsKeepTheirReport_data` (más GUID de los que caben en 1 MiB; miles de otro en el puerto; ningún stream con firma), `offlineCheckSaysTheSame_data` (la función sin drone y el runner dan los mismos `issues`).
- **Trabajos:** `jobRunsToItsReport`, `twoJobsSamePortSecondGets409_data` (los dos envían, los dos solo reciben, uno por nombre y otro por número), `leasedByOthersFailsWithTheOwner`, `stopTwice`, `stopBeforeTheStartSendsNothing`, `startTwice`, `droneGoneFailsTheJob`, `restartMarksRunningJobsLost` (con su `job_ended`), `closingStopsTheTraffic`, `closingDoesNotHang` (drone que no contesta), `seventeenthJobGets429`, `refusedTokenIsNotSentAgain`.
- **API:** `unsupportedFeatureIs422`, `unknownAgentIs422`, `limitsNeedAdmin`, `overrideNeedsAdminAlsoToStart`, `idempotentCreate_data`, `pathInIdIs404_data` (`..`, `%2e%2e`, NUL), `storageFullRefusesJobs_data` (bytes y número de trabajos), `agentInUseIsNotDeleted`, `reportTooLargeIsCut`, `auditFailureStartsNothing`, `noSecretsAnywhere` (ni token, ni huella, ni `lease_id` en respuestas, archivos y registro), `viewerCannotRun`.
- **`controllerDeathStopsTraffic`:** se mata el proceso de verdad con un trabajo en marcha y se comprueba que deja de renovar y que la reserva vence en el drone falso. Que drone pare entonces lo prueban ya `expiryStopsTransmitAndTheOwnersCapture` y los demás de `tst_myservice` con la `LeaseTable` real; las dos mitades juntas, en la prueba en vivo.
- `routesMatchOpenApi` sigue en verde con las rutas nuevas.
- Las cinco configuraciones y `git diff --check`.

## Lo que mido yo después
- Memoria y tiempo de `validate` con 1 MiB hostil (listas de objetos vacíos, anidados): corre en el hilo principal, y un `viewer` puede pedirlo.
- 16 trabajos a la vez contra drones falsos: que la API siga contestando.
- Cuántos streams caben en 1 MiB de escenario, y el trabajo entero con ese escenario hasta su informe.
- Cuánto tarda drone en contestar 1000 GUID: reúne las cuentas de sus hilos una vez por cada uno.

## Criterios de aceptación
- [x] Matar el Controller con un trabajo en marcha deja el tráfico parado en 30 s como mucho: `controllerDeathStopsTraffic` prueba que deja de renovar y que la reserva vence en el drone falso; que drone pare entonces, los de `tst_myservice`. **Las dos mitades juntas, con un drone real, siguen sin probar**
- [x] Con un drone mudo, `stop` para a los demás en 10 s como mucho
- [x] Cada `job_started` tiene su `job_ended`, también tras matar el Controller. Lo que queda: si el registro no se puede escribir al acabar, se dice por stderr
- [x] Ningún trabajo empieza a enviar sin reserva, sin `job_started` escrito o por encima de los topes sin `admin`
- [x] Ninguna ruta espera a un drone
- [x] No se modificó ningún archivo fuera del alcance
- [x] Comandos de test exactos y resultados reales en el informe

## Lo medido (2026-12-30)
Con el programa real y sin drone, un cuerpo de 1 MiB en `validate`:

| Cuerpo | Tiempo | Pico de memoria |
|---|---|---|
| Un escenario de 2757 streams de cinco capas, con firma | 0,29 s | 22 MiB |
| 349 000 listas u objetos vacíos | 0,03 s | 19 MiB |
| 75 000 streams vacíos | 0,27 s | 39 MiB |
| 349 000 protocolos vacíos en un stream, el peor | 0,33 s | 89 MiB |

- 64 conexiones sin clave con 1 MiB menos un byte cada una: 194 MiB, y 6 al soltarlas.
- 16 trabajos a la vez de 2600 streams con firma, en cuatro drones falsos: los 16 acaban en 10 s con su informe (376 KB cada uno), y el hilo principal no para más de 45 ms seguidos.
- Lo que tarda drone en contestar 1000 GUID no se midió: hace falta uno real. Leído en el código, tras el primero cada GUID solo añade una consulta corta a la tarjeta.

## Tres huecos hallados tras el commit (2026-12-30)
Los señaló una revisión de seguridad automática de `f556f24`. Los tres eran reales. Los corrigió Opus, con el test primero, en un commit aparte:

- **Una ráfaga larguísima pasaba el tope de velocidad.** Un millón de tramas cada 1000 s tiene una media de 1000 por segundo, y salía a toda velocidad hasta el final del trabajo. Ahora una ráfaga lleva como mucho lo que cabe en un segundo al tope; en un puerto intercalado, todas las suyas juntas. Mismo error, 422 `rate_over_limit`.
- **La media de varias longitudes se quedaba corta.** Los 64 bytes de mínimo se aplicaban a la media y no a cada trama; y las longitudes vuelven a empezar con cada vuelta del stream, así que uno de un solo paquete con una lista envía siempre la primera. Ahora cuenta la media de lo que de verdad se envía antes de volver a empezar, si es mayor en más de un 2 %.
- **Un drone hostil decidía cuánto ocupa el informe**, con contadores que nadie le pidió. Ahora solo se guarda lo pedido, una vez cada uno. Un informe de más de 16 MiB no se guarda entero: queda su resumen.

La sesión principal halló lo mismo del informe por su cuenta, y dos detalles:

- **Un trabajo podía tener dos `job_ended`** si la base de datos fallaba justo al acabar. El que se escribe al volver a arrancar lleva ahora el código `found_at_start`, y la guía dice que vale el primero.
- **Un `stop` espera a las comprobaciones que llegaron antes.** Muchas conexiones pidiendo `validate` pueden retrasarlo más de 10 s. Lo dice la guía, y se corrige en OST-504c.

Comprobar el peor cuerpo de 1 MiB (listas de 256 longitudes) pasa a unos 0,6 s. **El tope `Safety/MaxRate` de drone tiene el mismo hueco con las ráfagas**, y sigue abierto: F-44.

## Tres huecos más en el límite de velocidad (2026-12-30)
Los señaló la misma revisión automática en el arreglo anterior (`dbdf20a`). Eran reales, comprobados con las listas que hace drone:

- **La vuelta de un puerto intercalado puede llevar casi el doble de lo pedido por un stream lento.** Se cuenta con `interleavedPlan()`, la función de drone, en vez de imitarla.
- **Con longitudes al azar y semilla, drone repite un juego de tramas,** y se puede buscar una semilla que lo haga más largo. Se cuenta el más largo de los que puede repetir, hasta 4096 tramas; con más, una semilla rebuscada aún puede pasarse un 3 o 4 % (calculado).
- **Se medía la ráfaga media, no la mayor.** Ahora cuenta como si todas sus tramas fueran la más larga, y dos seguidas al juntarse dos vueltas cuentan juntas. A cambio, una ráfaga mixta de más de medio segundo al tope puede rechazarse aunque cupiera.

Peor escenario de 1 MiB con longitudes al azar: 175 ms.

## Dos huecos más en el límite de velocidad (2026-12-30)
Los halló la sesión principal en `9e389ca`, con una simulación de lo que envía drone:

- **En intercalado, todos los streams empiezan a la vez, también los de paquetes.** Solo se sumaban las ráfagas: 1000 streams de 1518 bytes a 0,1 por segundo cuentan 1,23 Mbit/s y salen 12,3 Mbit seguidos. Ahora un paquete cuenta como una ráfaga de una trama.
- **Un rango de longitudes en orden puede ir minutos por encima de su media.** De 16384 a 64 bytes a 15 por segundo, casi el doble durante el primer minuto. Si el rango dura más de un segundo, se cuenta la trama más larga. Las listas y el IMIX no lo necesitan, porque drone reparte sus longitudes.

## Riesgos y rollback
- **Parar durante la preparación puede tardar hasta 5 minutos** con listas muy largas. No se está enviando nada, y tras pedir parar no se envía. La guía lo dice.
- **Varios drones mudos suman:** 5 s por cada uno, una sola vez.
- El mismo drone dado de alta con dos direcciones (`127.0.0.1` y `localhost`) son dos agentes: el 409 no lo ve. Para enviar, decide la reserva en drone; en un puerto que solo recibe, un trabajo puede borrar las cuentas del otro. Va en la guía.
- **`replace_streams` borra también los streams que alguien puso con la GUI**, y casi todo trabajo repetido lo necesitará. No se cambia: va en la guía y en el resumen al usuario.
- **El tope de velocidad se fía del escenario**, no del cable (cambio 3).
- Un `operator` puede enviar tráfico a donde quiera dentro de los topes: los destinos los limita `Safety/AllowedTargets` en drone.
- Sin drone real hasta la prueba en vivo del cierre de 4B, que se aprueba aparte.
- Rollback: `git revert`. La tabla nueva no molesta a la versión anterior.

## Aprobaciones
- Revisión de Opus: aprobada (2026-12-25), con seis precisiones de la sesión principal comprobadas en el código
- Aprobación del usuario: aprobada el 2026-12-25 («Si está bien»), con los seis cambios frente al plan. No incluye la prueba con un drone real, ni push ni PR

## Las listas de longitudes en el límite de velocidad (2026-12-30)

Lo halló una revisión automática de `ba37e95`. Con pesos iguales una lista sale en el orden en que está escrita (`StreamBase::lengthSequence()`), así que una de muchas entradas, las largas juntas, y pocos paquetes por segundo pasaba segundos por encima de la media, que es lo que contaba `meanWireBytes()`. Es el caso de los rangos en orden.

Ahora, si la lista tarda más de un segundo en volver a empezar, cuenta el segundo con más bytes, también el que cae entre el final de una vuelta y el principio de la siguiente. No cuenta la más larga, como en los rangos: una lista reparte las entradas según su peso, y una trama larga entre mil cortas no llena un segundo. Tests: cuatro filas de `rateCountsWhatIsSent`.
