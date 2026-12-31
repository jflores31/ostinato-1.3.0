# Brief de implementación — OST-504c: reservas sueltas por la API

- **Plan:** `docs/superpowers/plans/2026-12-24-ostinato-next-fase4-api-seguridad-protocolos-gui.md`, tarea OST-504c; [ADR-0006](../../next/ADR-0006-controller.md), decisiones 2 y 7; AUT-005, SEC-006; Master Plan §31.4
- **Riesgo (§34.7):** alto — una reserva mal pasada deja un puerto sin vigilante o a otro sin su puerto, y la parte A cambia quién llega a la API
- **Worktree:** `.claude/worktrees/next-fase4-dd22ba`, rama `JeshuF/next-fase4b-controller`, base `dbdf20a`

## Objetivo
Un `operator` reserva un puerto por la API, encadena trabajos en él sin que nadie se lo quite entre uno y otro, y lo suelta. De paso se cierran tres huecos: la memoria que puede ocupar alguien sin clave, lo que se puede retrasar un `stop`, y las ráfagas que el límite de velocidad de drone deja pasar.

Tres partes, tres commits, en este orden: **A**, la puerta de entrada (la clave antes del cuerpo, y un límite a las comprobaciones de cada clave); **B**, las reservas; **C**, el límite de velocidad de drone cuenta las ráfagas (F-44). A y C no dependen de nada: se pueden quitar sin tocar las otras.

## Lo que hay hoy (evidencia)

**A**
- Qt HTTP Server recibe el cuerpo entero antes de que `answer()` mire la clave (`controller/httpapi.cpp:463`). El búfer de cada conexión admite desde el principio el cuerpo más grande de la tabla, 1 MiB (`watch()`, `:540`). Medido: 64 conexiones sin clave retienen 194 MiB.
- `watch()` ya ve la cabecera entera antes que Qt (`:564`), para rechazar `Transfer-Encoding`.
- `checkKey()` es una consulta por una columna `UNIQUE`; no escribe nada.
- Comprobar un escenario de 1 MiB ocupa el hilo principal hasta 0,6 s, y puede pedirlo un `viewer`. **Un `stop` espera a todas las que llegaron antes:** con 16 conexiones de una dirección, unos 10 s; con 64 de varias, cerca de 40 (calculado). Lo halló la sesión principal.

**B**
- Un trabajo reserva sus puertos y los suelta al acabar (`acquireLeases()`, `runner/scenariorunner.cpp:674`; `releaseLeases()`). Entre dos trabajos el puerto es de cualquiera.
- **Quien tiene el `lease_id` puede seguir con la reserva desde otra conexión** (`LeaseTable::renew()`, `server/leasetable.cpp:118`), y cerrar una conexión no la acaba: dura hasta su plazo, de 5 s a 5 min (`server/leasetable.h`). **Así que guardar una reserva no pide una conexión abierta:** basta con renovarla de vez en cuando.
- `DroneClient` lleva una sola reserva, siempre nueva y de 30 s (`lease_`, `kLeaseTtlMs`, `runner/droneclient.cpp:28`). `keepLease()` ya deja una sin soltar.
- `LeaseTable::acquire()` niega un puerto que ya está reservado, **también a la conexión que lo tiene**: un trabajo con un puerto reservado antes y otro no necesita dos reservas a la vez.
- drone niega a quien no es el dueño también poner a cero los contadores (`clearStats`, `clearStreamStats`, `server/myservice.cpp:1657` y `:1725`): un trabajo que solo recibe en un puerto reservado también necesita la reserva.
- Ninguna ruta espera a un drone, y un hilo del Controller no toca ni la base de datos ni el registro de auditoría.

**C**
- `SafetyPolicy::rateProblem()` (`server/safetypolicy.cpp:164`) compara la media. Una ráfaga de un millón de tramas cada 1000 s pide 1000 por segundo, pasa, y sale a toda velocidad. Leído en el código, no ejecutado.

## Cambios frente al plan (los apruebas con el brief)
1. **El Controller no renueva una reserva por su cuenta: la renueva quien la pidió, repitiendo el `POST`.** El plan pedía una conexión viva por reserva. No hace falta, y así una reserva olvidada se suelta sola en 5 minutos como mucho, aunque el Controller muera. A cambio, quien reserve a mano con `curl` tiene que repetirlo. El SDK (OST-506) lo hará solo.
2. **Se añade `GET /leases`** (viewer). Reservar no puede contestar en el acto, porque ninguna ruta espera a un drone: hace falta un sitio donde ver si se consiguió.
3. **El límite de comprobaciones por clave no estaba en el plan.** Sin él, el «para en 10 s» de OST-504a deja de ser cierto cuando alguien con clave abusa de `validate`.
4. **La parte C no estaba en el plan.** Es el mismo hueco que se corrigió en el Controller, en el límite que sí es una garantía.

## Comportamiento deseado

### A. La puerta de entrada
- **El búfer de una conexión empieza pequeño:** la cabecera más 8 KiB. Solo sube a 1 MiB cuando la cabecera está entera, anuncia un cuerpo de más de 8 KiB y trae una clave válida, y vuelve al pequeño al empezar otra petición. Las demás peticiones no miran la clave dos veces. La memoria que retiene alguien sin clave queda acotada aunque se lea mal `Content-Length`.
- **Sin clave válida y con un cuerpo de más de 8 KiB (o un `Content-Length` que no es un número): 401 en el acto**, con el mismo JSON, `WWW-Authenticate` y apunte `auth_failed` que hoy, y `Connection: close`. Lo que siga llegando se lee y se tira hasta que el cliente cierre o venza el plazo, para que no pierda la respuesta. La respuesta y el apunte salen de una sola función, que usa también `answer()`.
- **Es un filtro previo:** quien decide sigue siendo `answer()`, también con la clave revocada entre medias. Solo se mira la clave, no el papel ni la ruta.
- Un cuerpo de 8 KiB o menos sin clave sigue el camino de hoy.
- Este 401 sale antes del límite de peticiones por segundo de Qt, pero cierra la conexión: es uno por conexión, y su apunte va con el mismo tope que los demás.
- **Cada clave tiene 1 s de crédito para comprobar escenarios** (`validate`, `POST /jobs` y `start`, que también lee y analiza el escenario). Cada comprobación gasta lo que tarda, y el crédito vuelve a razón de un quinto del tiempo que pasa. Sin crédito: 429 `check_later` con `Retry-After`, antes de leer el escenario. Quien valida y crea uno grande no lo nota; quien pide 64 a la vez hace dos o tres. Con el peor escenario de 1 MiB, el `start` de justo después puede tener que esperar un segundo. **`stop` no gasta ni se niega nunca.**
- **`start` mira antes lo barato:** `closing` y `too_many_jobs`, sin leer el archivo.

#### Precisiones para el encargo A (Opus)
- **La clave se busca solo si `Content-Length` pasa de 8 KiB o no es un número.** Sin `Content-Length`, el cuerpo es 0. Si la base de datos no se puede leer, 500 por el mismo camino que el 401: con el búfer pequeño, esa petición no llegaría nunca entera a Qt.
- **Tirar lo que sigue llegando:** Qt lee dentro de una transacción del socket, y en ella `readAll()` guarda lo leído. Hay que cerrarla con `commitTransaction()` en cada lectura, o el búfer se llena y el cliente se queda escribiendo.
- **Al subir el búfer con TLS**, los bytes ya cifrados que esperan en el socket de dentro pueden quedarse sin descifrar hasta que llegue otro. `QAbstractSocket::flush()`, pedido con una llamada encolada tras subirlo, los descifra: es API pública y se puede usar. Si aun así se queda parado, se para la parte A.
- **El crédito va en `answer()`**, alrededor de la función de la ruta, con un campo nuevo en `Route` que marca las tres rutas; después de mirar la clave, el papel y el tamaño del cuerpo. Se niega con crédito por debajo de cero, y la comprobación en curso puede dejarlo así. `Limits` (`controller/settings.h`, dentro del alcance solo para esto) gana el crédito, para que un test pueda ponerlo a 0. No es una clave de `controller.ini`.
- Repetir un `POST /jobs` con su `Idempotency-Key` también puede recibir ese 429: es pasajero y dice cuándo volver.

### B. Reservas

| Ruta | Papel | |
|---|---|---|
| `POST /api/v1/ports/{id}/leases?ttl_sec=` | operator | reserva el puerto `<agente>:<número>`, o renueva la reserva si ya es de esta clave: 202 |
| `GET /api/v1/leases` | viewer | las que hay |
| `DELETE /api/v1/leases/{id}` | operator | la suelta: 202 |

- `ttl_sec`: de 5 a 300, 60 por defecto. Fuera de eso o mal escrito, 400. Sin cuerpo.
- **Una reserva:** `id` (UUID del Controller), `port`, `by` (id de la clave), `state`, `ttl_sec`, `expires`, `job` si un trabajo la usa, y `error` si no se consiguió. **El `lease_id` de drone no sale en ninguna respuesta, ni en el registro, ni en la base de datos.**
- **Estados:** `pending` → `active` → `releasing`, y desaparece cuando drone confirma que la soltó. **Si drone no contesta sigue en `releasing`, con su `error`, hasta `expires`:** allí sigue viva, y quien vea el puerto cogido tiene que saber por qué. `failed` si drone la niega (`port_leased` con el dueño, `port_busy`, `leases_unsupported`, `unreachable`…). `lost` si estaba activa y se perdió o venció. `failed` y `lost` se ven durante 5 minutos o hasta que esa clave la pida otra vez.
- **Una renovación que falla por la red no acaba la reserva:** sigue `active`, con su `error`, hasta `expires`, que se cuenta desde antes de preguntar a drone. Así el Controller nunca la da por viva más tiempo que drone.
- **De quién es:** solo la suelta quien la pidió o un `admin` (403 si no). Pedir un puerto que tiene otra clave: 409 `port_reserved`.
- 409 `agent_not_ready` y `agent_refused_token` como en `start` de un trabajo; 404 si el puerto no existe. **429** `too_many_leases` con 256 reservas, o con 16 peticiones a drones en marcha.
- El dueño que ven los demás clientes de drone es `controller lease <8 primeros caracteres del id>`.
- **Borrar un agente con una reserva `pending` o `active`: 409 `agent_in_use`.** `PATCH` no la toca: la siguiente renovación usa el token nuevo.

**Quién habla con drone:** un `LeaseManager` en el hilo principal (`controller/leasemanager.{h,cpp}`) con un hilo corto por petición, como `JobManager`: conecta, pide, renueva o suelta, y acaba. Una sola petición a la vez por reserva; si llega otra, la última que se pidió se hace al acabar. **Todo solo en memoria:** si el Controller muere, las reservas vencen solas. **Al cerrarlo bien las suelta**, después de los trabajos y dentro de los 10 s que ya espera; las que no dé tiempo, vencen.

**Un trabajo usa las de quien lo arranca:**
- Al hacer `start`, para cada puerto del trabajo, también los que solo reciben: si la reserva es de otra clave, 409 `port_reserved`; si está `pending` o `releasing`, o tiene una renovación en marcha, 409 `lease_not_ready` (una renovación que llegara a drone después le quitaría la reserva al trabajo); si es suya y está `active`, pasa al trabajo. Los puertos sin reserva, como hoy. La clave que cuenta es la que arranca, aunque otra creara el trabajo.
- El trabajo la renueva desde su conexión con 30 s, **lo primero de todo**: conecta con los drones de sus reservas y las renueva todas, empezando por la que vence antes, y solo después comprueba los puertos. Comprobar va drone por drone, y uno lento dejaría vencer la del siguiente. Desde ahí es el vigilante de siempre, y si el Controller muere el tráfico para en 30 s. Si drone dice que ya no existe, el trabajo falla con `lease_expired` sin haber enviado nada.
- **Un puerto adoptado no cuenta como de otro** (`checkIdle()` falla hoy con `port_leased` si hay dueño). Vale haber renovado con su `lease_id` en esa conexión, no el texto del dueño, que cualquiera puede copiar.
- Al acabar no la suelta: la renueva con su `ttl_sec` y la devuelve, y el plazo empieza de nuevo. Si no se pudo (drone mudo, reserva perdida) queda `lost`. **Un puerto que sigue enviando no se devuelve: vence y drone lo para**, como hoy con `keepLease()`.
- Mientras un trabajo la usa, repetir el `POST` contesta 202 sin preguntar a drone, y `DELETE` es 409 `lease_in_use` con el id del trabajo: primero se para.

**En el runner:** `DroneClient` lleva una lista de reservas en vez de una. Gana «seguir con esta» (`adoptLease(id)`) y «devolver con este plazo». `holdsLease()`, `leaseLost()`, `renewLease()` y `releaseLease()` valen para todas: una perdida cuenta como perdida, como hoy. Un drone mudo no se espera una vez por reserva, sino una sola. `RunOptions` gana las reservas por drone y puerto, y `RunResult` dice cuáles se devolvieron. **La CLI no cambia.**

**Registro de auditoría:** `lease_requested` (antes de preguntar a drone; si no se puede escribir, 503 y no se pide), `lease_ended` con el motivo (`released`, `failed`, `lost`) y quién la soltó. Las renovaciones no se apuntan. **Con `append()`, no con `appendLimited()`**, que descarta sin decirlo: cada reserva queda apuntada. Para que el registro no crezca sin fin, una clave pide como mucho 60 reservas nuevas por minuto, y después 429 `too_many_leases` con `Retry-After`. Si `lease_ended` no se puede escribir, se dice por stderr.

#### Precisiones para el encargo B1, el runner (Opus)
- **`RunOptions` gana una lista de reservas prestadas**, `{agente, id del puerto, lease_id, ttl_sec}`, en el orden en que hay que renovarlas (la ordena el Controller). `RunResult` gana la lista de las devueltas, cada una con su vencimiento como `QDeadlineTimer`, contado desde antes de pedir la renovación.
- **`ScenarioRunner::run()` las adopta antes de `checkScenario()`:** por cada una, mira la cancelación, conecta si no lo está ya (el mismo `Agents`, así `checkScenario()` no vuelve a conectar) y la renueva con 30 s y `callTimeoutMs`. La primera que falla acaba el trabajo con el código de drone. Una reserva de un agente que el escenario no nombra es un error de quien llama: `unknown_agent`.
- **`DroneClient` lleva una lista de reservas, cada una con sus puertos.** Un solo temporizador las renueva todas. `leaseLost()`: alguna se perdió. `renewLease()`: todas, y al primer `connection_lost` no pregunta por las demás.
- **`checkIdle()` no mira el dueño de un puerto adoptado en esa conexión.** Que esté enviando sigue siendo `port_busy`.
- **`acquireLeases()` pide solo los puertos que envían y no están adoptados**, una vez por drone. Lo mismo de hoy si no hay prestadas.
- **`stopPorts()` con una reserva perdida para los puertos de las otras**, que siguen siendo suyos; los de la perdida no, que pueden ser ya de otro. Hoy, con una sola, se dejaba todo a que venciera.
- **`keepLease()` por puerto:** el que sigue enviando no se suelta ni se devuelve. Si drone está mudo, ninguna.
- **`releaseLeases()` recorre los drones conectados, no los puertos**, porque `checkScenario()` puede fallar a medias con reservas ya adoptadas. Las propias se sueltan; las adoptadas se renuevan con su `ttl_sec`. Una que ya no existe borra los resultados, como hoy.
- **Con la lista vacía, las llamadas a drone son las mismas y en el mismo orden que hoy.** Lo comprueban los tests de `tst_cli` y los de reservas de `tst_scenariorunner`, sin tocarlos.
- `FakeDrone` usa la `LeaseTable` de verdad, con la conexión de cada llamada, como `connectionOf()` de `server/myservice.cpp`; sus mandos de hoy (`holders`, `takeAwayAt`, `leaseTtlMs`...) siguen igual hacia fuera.

#### Precisiones para el encargo B2, el Controller (Opus)
**Pedir y renovar**
- **Se reserva en dos pasos, en la misma conexión: con 30 s, y luego se renueva con `ttl_sec`.** Si la respuesta al primero se pierde, nadie sabe el `lease_id` y nadie puede soltarla: así el puerto queda cogido 30 s y no 5 minutos. El `error` de ese `failed` lo dice.
- **Una renovación sin respuesta puede haber llegado:** `expires` pasa a ser lo que venza antes, lo de antes o lo que daría la renovación contado desde antes de pedirla. Al pasar de 300 s a 5 s, creer lo de antes la daría por viva cuando drone ya la soltó.
- Los plazos son los de un latido: 4 s para conectar y 5 s por llamada. La respuesta de drone, 1 MiB como mucho.
- El token se toma del registro en cada petición. Con el token rechazado no se conecta: `POST` es 409 `agent_refused_token`, y un `DELETE` deja la reserva en `releasing` con ese error hasta que venza.
- `{id}` de la ruta es el `id` que da `GET /ports`. Se parte por los últimos dos puntos, y el número va sin ceros delante. Lo que no sea eso, 404.

**La cola**
- **Un `POST` se niega con 16 peticiones en marcha; soltar no se niega nunca:** pasa a `releasing` en el acto y espera su turno. Al acabar una petición se atienden las que esperan.
- Soltar una `pending`: se suelta al saber su `lease_id`; si drone la negó, desaparece. Otro `DELETE` sobre una `releasing` sin petición en marcha lo intenta de nuevo.
- `POST` de su clave sobre una `releasing`: 409 `lease_not_ready`. De otra clave, siempre `port_reserved`.
- **La tabla no pasa de 256, contando las `failed` y `lost` que aún se ven.** Si está llena, sale la más vieja de esas; el 429 es solo cuando las 256 están vivas. Si no, quien falle 60 veces por minuto dejaría sin sitio a los demás.

**Con los trabajos**
- `JobManager` recibe el `LeaseManager`, que vive más que él. En `start()`: con los puertos ya sabidos, le pregunta si puede usarlos (respuesta de error, o las reservas en el orden de vencimiento) después de `port_in_use` y antes de `job_started`; y las marca como prestadas cuando el trabajo ya está en `running_`. Todo en el hilo principal, sin nada entre medias.
- Una `active` que ya venció, aunque el repaso no haya pasado, cuenta como perdida: el puerto va como sin reserva.
- Mientras está prestada no la toca el repaso, y un `POST` no cambia su `ttl_sec`.
- `ended()` devuelve cada una: las de `RunResult::returned`, `active` con su vencimiento. **Las que el trabajo no llegó a pedir** (`RunResult::borrowedAsked` dice cuántas pidió, en el orden de la lista) siguen como estaban, con el vencimiento de antes: están vivas en drone, y darlas por perdidas dejaría el puerto cogido sin que nadie pudiera soltarlo. Las demás, `lost`: puede haber algo enviando, y solo su vencimiento lo para. Un trabajo cortado o que acaba con una excepción no devuelve ninguna.

**Al cerrar:** `main.cpp` reparte los mismos 10 s: primero los trabajos, y con lo que quede el `LeaseManager` suelta las `active`. Un `POST` mientras se cierra, 503 `closing`. Cada una deja su `lease_ended`: `released`, o `lost` con el código `closing`. Si el Controller muere de golpe, el registro se queda sin ese final: no hay nada en disco de lo que sacarlo.

**El hilo de una petición no toca la tabla, el registro ni la base de datos:** recibe una copia de lo que necesita y deja su resultado, que lee el hilo principal cuando ha acabado, como `JobManager::Job`.

### C. Las ráfagas en el límite de drone
- `rateProblem()` recibe también cuántas tramas van juntas. Con `Safety/MaxRate`, lo que ocupan no puede pasar de lo que el límite deja en un segundo; con `Safety/MaxPacketRate`, tampoco su número. Con el 1 % de margen de siempre.
- En secuencial, la ráfaga de cada stream; en intercalado, las de todos juntas. El error sale por el mismo camino, y dice el stream, lo que pide y la clave que lo impide.
- **Cuenta la ráfaga mayor, no la media:** con longitudes distintas, una ráfaga puede llevar solo las largas. drone tiene las tramas hechas, así que cuenta sus bytes.
- **En intercalado, la última ráfaga de una vuelta y la primera de la siguiente pueden salir seguidas:** cuentan juntas.
- Sin límites en `drone.ini`, nada cambia.

#### Precisiones para el encargo C, drone (Opus)
- **No se cuentan ráfagas: se cuenta lo que se acumula.** Cada trama suma lo que ocupa, y el tiempo hasta la siguiente resta a la velocidad del límite, sin bajar de cero. Si lo acumulado pasa de un segundo al límite, se rechaza. Da lo mismo con una ráfaga sola, y ve además las que salen casi seguidas: las de varios streams a un microsegundo, la última de una vuelta con la primera de la siguiente, y dos streams secuenciales pegados. Y no rechaza dos ráfagas del mismo turno que salen lejos una de otra.
- Lo mismo con el número de tramas para `Safety/MaxPacketRate`.
- **Una trama sola pasa siempre:** el tope es un segundo al límite, con el 1 % de margen, o la trama mayor si es más. Con `MaxPacketRate=0.5` nada se enviaría si no.
- **Un juego de tramas que se repite no se recorre entero:** repetido, lo acumulado se estabiliza a la segunda vuelta, porque la media ya cabe en el límite. Bastan cuatro números por juego: cuánto cambia, con cuánto acaba, su máximo y su máximo si empieza con algo acumulado. Así no se guarda ninguna trama ni se recorre dos veces la lista.
- El tiempo entre tramas es el que recibe el hilo que envía, cortado a microsegundos (`listUsecs()`), y el del final del juego.
- Va después de `rateProblem()`, que no cambia: lo que va a tope ya se ha rechazado. En secuencial dice el stream; en intercalado, el puerto.
- El cálculo va en `server/safetypolicy.*`, con sus tests en `tst_safetypolicy` sin puertos; los de las listas, donde los de hoy (`tst_pcapbackend`).
- **La cuenta, exacta.** Un trozo de lista son cuatro números: `d`, lo que cambia lo acumulado si nunca llegara a cero; `e`, con cuánto acaba si empieza en cero; `p`, su máximo si empieza en cero; `q`, cuánto sube como mucho por encima de lo que hubiera al empezar.
  - Una trama de `a`: `d = e = p = q = a`. Una espera de `t` segundos: `d = -v*t`, `e = p = q = 0`.
  - A y después B: `d = dA+dB`; `e = max(eA+dB, eB)`; `p = max(pA, eA+qB, pB)`; `q = max(qA, dA+qB)`.
  - Un trozo repetido `n` veces, con `g = max(d, 0)`: `d = n*d`; `e = e+(n-1)*g`; `p = max(p, e+(n-2)*g+q)` si `n > 1`; `q = q+(n-1)*g`.
  - **`v` es el límite con su 1 %,** el mismo con el que `rateProblem()` deja pasar la media. Con el límite pelado, una lista que va un 0,5 % por encima, que hoy vale, acumularía sin fin al repetirse.
- **La lista que vuelve a empezar** (`goto`, y siempre en intercalado) se mira repetida dos veces: basta, porque su media cabe.
- **Los motores externos también:** `safetyRefusal()` (`server/engines/scriptbackend.cpp`) mira solo la media, y TRex y MoonGen mandan las ráfagas a toda velocidad. Allí las tramas son de longitud fija: en secuencial, cada ráfaga del stream; en intercalado, una trama de cada stream, que salen todas a la vez. Lo halló Opus al preparar el encargo.

## Alcance permitido
- **A:** `controller/httpapi.{h,cpp}`, `controller/settings.h` (solo el crédito), `controller/jobmanager.cpp` (solo el orden de `start()`), `controller/openapi.json`, `tests/tst_controller.cpp`
- **B:** crear `controller/leasemanager.{h,cpp}`, `tests/tst_leasemanager.cpp`; modificar `controller/{httpapi,jobmanager,agentregistry}.{h,cpp}`, `controller/main.cpp`, `controller/openapi.json`, `controller/CMakeLists.txt`, `runner/{droneclient,scenariorunner}.{h,cpp}`, `tests/{tst_controller,tst_jobmanager,tst_scenariorunner}.cpp`, `tests/fakedrone.h`, `tests/CMakeLists.txt`
- **C:** `server/safetypolicy.{h,cpp}`, `server/abstractport.cpp`, `server/engines/scriptbackend.cpp`, y los tests que ya tienen
- Encargos, uno detrás de otro: A; B en el runner; B en el Controller; C
- **Documentos (los hace Opus):** `CONTROLLER.md`, `SAFETY.md`, `SECURITY_MODEL.md`, `ARCHITECTURE.md`, `FINDINGS-1.3.0.md`, `README.md`, `CLAUDE.md`, ADR-0006 y el plan de la fase

## Fuera de alcance
- `common/protocol.proto`, `server/leasetable.*`, `rpc/`, `client/`, `cli/`; los fixtures de `tests/compat/`
- Romper la reserva de otro por la API (`take_away`): se hace con la GUI («Break Lease...»)
- Reservar varios puertos de una vez, y guardar las reservas en disco
- TRex ASTF (OST-504b), eventos en vivo (OST-505b), el SDK (OST-506)

## Interfaces y compatibilidad
- Protobuf, sesiones, PCAP y base de datos: nada. Dependencias: ninguna.
- La CLI y la GUI no cambian. Un drone 1.3.0 sin reservas: `failed` con `leases_unsupported`.
- C: un puerto con `Safety/` puede rechazar ahora una ráfaga larga que antes pasaba. `Safety/` aún no ha salido en ninguna versión.

## Tests (rojos primero)
- **A:** lo primero, con TLS y sin él, `bodyAfterTheKeyArrivesWhole_data`: 1 MiB con clave válida, con el cuerpo ya esperando cuando el búfer crece. **Si con TLS se queda parado, se para la parte A y se cuenta**: no se rodea. Después `largeBodyWithoutKeyIs401_data` (sin clave, mala, revocada, caducada, `Content-Length` que no es un número, cabecera partida en trozos), `answerArrivesWhileTheBodyIsSent`, `bufferGoesBackAfterTheRequest`, `twoRequestsTogether`, `keyFailureIsLoggedOnce`; `checksLeaveRoomForStop` (muchas comprobaciones grandes de una clave y un `stop` detrás), `startsLeaveRoomForStop` (muchos `start` que acaban en 409 y un `stop` detrás), `smallChecksAreNotRefused`, `otherKeysAreNotRefused`.
- **B, API:** `leaseIsAskedAndReleased`, `sameKeyRenews`, `otherKeyGets409`, `otherOperatorCannotRelease`, `adminReleases`, `refusedByDroneSaysWhy_data`, `forgottenLeaseEnds`, `failedRenewalKeepsItUntilItExpires`, `leaseSecretNeverReturned` (respuestas, registro, stderr), `muteDroneDoesNotDelayTheApi`, `releaseWhilePending`, `capsOfLeases_data` (también las 60 por minuto), `releaseUnansweredStaysVisible`, `closingReleasesThem`, `agentWithLeaseIsNotDeleted`, `auditFailureAsksNothing`, y `routesMatchOpenApi` en verde.
- **B, trabajos:** `jobUsesTheLeaseOfItsStarter_data` (un puerto; uno reservado y otro no; uno que solo recibe), `leaseGoesBackAfterTheJob_data` (acabado, parado, fallido), `otherKeysJobGets409`, `lostLeaseSendsNothing`, `startDuringARenewalIs409`, `shortLeaseOutlivesASlowDrone` (el primer drone lento y una reserva de 5 s en el segundo), `ownerTextIsNotEnough`, `portStillSendingIsNotGivenBack`, `leaseInUseIsNotReleased`, `controllerDeathEndsTheAdoptedLease`.
- **B, runner:** `adoptedLeaseIsRenewedAtOnce`, `severalLeasesOneMuteDrone` (la parada sigue en 10 s). `FakeDrone` pasa a tener varias reservas con su id y su conexión, **con la `LeaseTable` de verdad** en vez de imitarla. Los tests de `tst_cli` y los de reservas de `tst_scenariorunner`, sin tocar.
- **C:** `longBurstIsRefused_data` (secuencial, intercalado con dos, por bits, por tramas, una de justo un segundo que pasa, sin límites). Más dos casos que halló la sesión principal en el límite del Controller y que lo acumulado tiene que ver solo: `packetsOfManyStreamsGoTogether` (cientos de streams de un paquete en intercalado, todos en el instante 0 de cada vuelta) y `longRangeOfLengthsIsRefused` (un `Decrement` de 16384 a 64 a 15 por segundo: la media cabe y el primer minuto va casi al doble), cada uno con su caso que sí pasa.
- Las cinco configuraciones y `git diff --check`.

## Lo que mido yo después
- La memoria de 64 conexiones sin clave que mandan 1 MiB: hoy, 194 MiB.
- La API con 16 peticiones de reserva a drones mudos.
- Lo que espera un `stop` con 64 comprobaciones de 1 MiB de una clave por delante.

## Criterios de aceptación
- [ ] Sin clave válida, una conexión no hace retener más que la cabecera y 8 KiB de cuerpo, en las copias que haga Qt
- [ ] Con una clave abusando de `validate`, un `stop` de otra se atiende en 2 s
- [ ] Entre dos trabajos seguidos de la misma clave nadie puede coger el puerto
- [ ] Matar el Controller con un trabajo sobre una reserva suelta deja que venza en 30 s; sin trabajo, en su `ttl_sec`
- [ ] El `lease_id` de drone no aparece en ninguna respuesta, archivo ni registro
- [ ] Ninguna ruta espera a un drone
- [ ] Con `Safety/MaxRate`, ninguna ráfaga lleva más de lo que cabe en un segundo al límite
- [ ] No se modificó ningún archivo fuera del alcance
- [ ] Comandos de test exactos y resultados reales en el informe

## Riesgos y rollback
- **Quien no renueva pierde el puerto** en su `ttl_sec`. Es lo que se busca, y la guía lo dice.
- **Un Controller que muere de golpe deja sus puertos cogidos hasta 5 minutos.** Se pueden romper antes con la GUI.
- La parte A mete código antes de Qt en el camino de cada petición: un fallo deja fuera a clientes buenos. Por eso lo que vale sigue en `answer()`, y la prueba con TLS va la primera.
- El crédito es por clave: varias claves abusando a la vez suman. Se revocan con `ostinato-controller key revoke`.
- `DroneClient` lo usan también la CLI y todos los trabajos: sus tests de hoy no se tocan.
- Dos puertos se reservan uno a uno: dos clientes pueden quedarse con uno cada uno. El que no consigue los dos suelta el suyo, o vence.
- Sin drone real hasta la prueba en vivo del cierre de 4B, que se aprueba aparte.
- Rollback: `git revert` de cada commit por separado.

## Aprobaciones
- Revisión de Opus: aprobada (2026-12-30)
- Aprobación del usuario: aprobada el 2026-12-30 («Si»), con los cuatro cambios frente al plan. Después, a raíz de la revisión de la sesión principal, Opus precisó el registro de reservas, que `start` gasta crédito, la adopción por un trabajo, y qué pasa al soltar y al cerrar; se le cuenta al usuario. No incluye la prueba con un drone real, ni push ni PR
