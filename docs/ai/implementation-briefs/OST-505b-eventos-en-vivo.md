# Brief de implementación — OST-505b: eventos en vivo por WebSocket

- **Plan:** `docs/superpowers/plans/2026-12-24-ostinato-next-fase4-api-seguridad-protocolos-gui.md`, tarea OST-505b; [ADR-0006](../../next/ADR-0006-controller.md), decisión 3; AUT-006 («Stream job/port counters and state changes. Heartbeat, backpressure, reconnect, no telemetry loss blocking TX»)
- **Riesgo (§34.7):** alto — conexiones que duran horas en el mismo hilo que atiende los `stop`, abiertas desde la red
- **Worktree:** `.claude/worktrees/next-fase4-dd22ba`, rama `JeshuF/next-fase4b-controller`, base `620c2f7` (el arreglo de las plazas)

## Objetivo
Un `viewer` abre `ws://…/api/v1/jobs/{id}/events` y ve, sin preguntar, cada cambio de estado del trabajo y sus contadores una vez por segundo, hasta que acaba. Nada de lo que haga esa conexión frena el envío, un `stop` ni a los demás clientes.

## Lo que hay hoy (evidencia)
- El hilo del trabajo deja la fase y los contadores bajo un mutex (`controller/jobmanager.cpp:396-404`) y no avisa a nadie: hay que preguntar con `GET /jobs/{id}` y `/stats`. Solo su final avisa al hilo principal, en cola (`:869`).
- Los contadores llegan de drone una vez por segundo, y son **totales desde el principio del envío** (`runner/scenariorunner.cpp:905-917`).
- Una petición de cambio a WebSocket no tiene hoy verificador: Qt la da a `missingHandler()`, que la trata como otra cualquiera (`controller/httpapi.cpp`).
- `checkKey()` solo se mira al empezar cada petición: nadie vuelve a mirar la clave de una conexión abierta.
- Qt WebSockets ya está instalado, ya se descarga en la CI y ya va en la distribución, porque lo usa Qt HTTP Server (`docs/next/DEPENDENCIES.md:15`). **No hay dependencia nueva.**

**Medido con Qt 6.12.1** (programa aparte, en `127.0.0.1`; las fuentes de Qt no están en este PC):

| Qué | Resultado |
|---|---|
| Plazas de `setMaximumConnections` | cada petición de WebSocket gasta una para siempre, servida o no. Ya arreglado: las cuenta `watch()` |
| Negar en el verificador con `passToNext()` | la respuesta llega al cliente en unas 80 de 200 veces |
| Negar con `deny(estado, texto)` | llega en 200 de 200; `texto` va en la primera línea, **sin filtrar los saltos de línea**, y no hay cuerpo ni cabeceras propias |
| Tras aceptar | `newWebSocketConnection` llega en otra vuelta del bucle; `peerPort()` es el de la petición. **Qt desconecta las señales que `watch()` tenía en el socket**, pero su temporizador sigue vivo y cortaría la conexión |
| Petición de WebSocket mal hecha y aceptada (sin `Sec-WebSocket-Key`, otra versión, `POST`) | Qt la cierra solo |
| Cliente que manda `ping` sin leer | Qt contesta a todos: 240 MiB pendientes en 1,5 s |
| Mensaje mayor que `setMaxAllowedIncomingMessageSize()` | cerrada con 1009 |
| `close()` con un cliente que no contesta | la conexión se queda abierta |
| `deny()` (visto al implementar) | no cierra la conexión: la petición siguiente por ella se atiende. La cierra `upgrade()` |
| Búfer de lectura pequeño con TLS (visto en la revisión) | lo que no cabe se queda sin descifrar hasta que se escribe algo: un cliente que manda 16 KiB de golpe deja de ser oído. Arreglado con `peek()` en `JobEvents` |

## Cambios frente al plan (los apruebas con el brief)
1. **Sin historial, sin `since` y sin aviso de hueco.** El plan guardaba los 1000 últimos mensajes de cada trabajo para reenviar los perdidos. No hace falta: el primer mensaje de cada conexión dice cómo está el trabajo ahora, y los contadores son totales, así que el siguiente ya incluye lo que faltaba. Se ahorra la memoria de esos historiales y la parte más fácil de hacer mal. **Lo que se pierde:** quien dibuje una gráfica tendrá un hueco en el rato que estuvo desconectado.
2. **A un cliente lento se le saltan los contadores en cuanto tiene algo sin enviar**, no a partir de 1 MiB. Así recibe siempre los más nuevos y nunca una cola de viejos. El corte en 4 MiB se queda, contra quien inunda.
3. **Cuando se niega la conexión, llega el código HTTP y nuestro código de error, pero no el JSON de los demás errores**: es lo que Qt deja enviar sin que se pierda.

## Comportamiento deseado

### La ruta
`GET /api/v1/jobs/{id}/events`, papel `viewer`, con la clave en `Authorization: Bearer`. En la URL no se mira, como en las demás.

| Caso | Respuesta |
|---|---|
| Todo bien | 101 y los mensajes |
| Sin clave válida / sin ese trabajo / ya hay 32 oyentes | 401 / 404 / 429, con `unauthorized`, `not_found`, `too_many_listeners` en la primera línea |
| La misma ruta sin pedir WebSocket | 426 `upgrade_required`, con el JSON de siempre y la cabecera `Upgrade: websocket` |
| Pedir WebSocket en cualquier otra, exista o no | 400 `bad_request`, **y no se ejecuta nada**. Hoy se ejecuta, y la respuesta se pierde más de la mitad de las veces |

`answer()` sigue siendo el único sitio que decide quién entra, y el apunte `auth_failed` sale una sola vez por petición.

### Los mensajes
De texto, un objeto JSON cada uno:

```json
{"time": "2026-12-31T12:00:00.123Z", "type": "state", "data": { … }}
{"time": "2026-12-31T12:00:01.123Z", "type": "stats", "data": {"ports": [ … ]}}
```

- **`state`**: `data` es exactamente lo que da `GET /jobs/{id}`. Es siempre el primer mensaje. Después, uno cada vez que cambia: al arrancar, en cada fase, al pedir la parada y al acabar. No se repite uno igual al anterior. Una fase que dure un instante puede no verse.
- **`stats`**: `data.ports` es lo mismo que en `GET /jobs/{id}/stats`; `time` es cuando el hilo del trabajo los recibió de drone. Si pasan de 768 KiB no se mandan.
- Con el trabajo acabado, el último `state` y un cierre 1000 `ended`; a quien llega después, lo mismo de inmediato. Un `draft` se puede mirar antes de arrancarlo; si se borra, cierre 1000 `deleted`.
- Cierres por otra causa: 1008 `key_not_valid`, 1011 `internal` si las claves no se pueden leer, 1001 `closing` al cerrar el Controller, 1009 de Qt. El 1001 sale si da tiempo: es lo último que hace el programa, y no alarga sus 10 s por quien lee despacio.

### Lo que protege
- **El hilo del trabajo solo deja un aviso en cola.** No espera, no serializa ni toca un socket.
- **`stats` se manda solo a quien no tiene nada pendiente de enviar**; `state`, siempre: son unos pocos por trabajo.
- **`ping` cada 15 s, y corte al ir a mandar el tercero con dos sin contestar**, unos 45 s de silencio. También se corta a quien no contesta a un cierre en 5 s, y a quien tiene más de 4 MiB sin leer, que solo se alcanza inundando de `ping`.
- **Los plazos se cuentan en vueltas del temporizador de 1 s, nunca con el reloj.** Comprobar un escenario grande para el hilo principal, y al volver puede haber un `pong` sin leer: con el reloj se cortaría a quien sí contesta. Un parón, por largo que sea, da una sola vuelta, y entre dos vueltas el bucle lee los sockets.
- **Lo que manda el cliente se tira.** Mensajes de 1 KiB como mucho, y el socket conserva el búfer de lectura pequeño que le puso `watch()`: una vuelta del bucle no trata más que eso, y un `stop` no espera.
- **La clave se vuelve a mirar cada segundo** mientras haya oyentes: anulada o caducada, se corta. Si la base no se puede leer, se cortan todos: tampoco se les contestaría una petición.
- 32 oyentes en total, que cuentan entre las 64 conexiones y las 16 de una dirección. Quedan 32 plazas para las demás peticiones.
- **8 oyentes por dirección cuando hay tope por dirección** (añadido en la revisión, por aviso de la sesión principal): con las 16 ocupadas por quien mira, desde detrás de un proxy nadie podría mandar un `stop`.
- No se apunta en el registro quién mira, como en las demás lecturas.

## Diseño

**`controller/jobevents.{h,cpp}`**, sin saber nada de trabajos ni de HTTP:

```cpp
struct EventLimits
{
    int listeners = 32;
    // The times are counted in ticks, not with a clock: a thread that was busy
    // has made one, however long it was, and has not read the answers yet
    int tickMs = 1000;
    int pingTicks = 15;     // cut instead of a third one with two unanswered
    int closeTicks = 5;     // to answer a close
};

class JobEvents : public QObject
{
public:
    explicit JobEvents(const Store &store, const EventLimits &limits = {});
    ~JobEvents() override;

    bool isFull() const;
    bool hasListeners(const QString &job) const;    // or nothing is serialized
    // 'tcp' is the socket inside 'socket'; 'key': the id of the one it came with
    void add(std::unique_ptr<QWebSocket> socket, QTcpSocket *tcp,
             const QString &job, const QString &key);
    void sendState(const QString &job, const QJsonObject &data);
    void sendStats(const QString &job, const QJsonValue &ports,
                   const QDateTime &at);
    void close(const QString &job, const QString &why);     // 1000
    void closeAll();                                        // 1001
};
```

- Un temporizador de 1 s, parado sin oyentes, hace el resto: claves (con `listKeys()`, que ya existe), `ping`, plazos.
- Un `QWebSocket` no se borra nunca dentro de una señal suya: `deleteLater()`.
- `unsentBytes(const QTcpSocket *)` sale de `doesNotRead()` (`httpapi.cpp`) a `httpapi.h`: con TLS hay que contar también lo cifrado, y `QWebSocket::bytesToWrite()` no lo cuenta.
- `readyRead` del socket se conecta en `add()`: Qt quitó las de `watch()`.

**`JobManager`** tiene un `JobEvents` y gana `ApiReply canListen(const QString &id) const` (200, 404 o 429) y `void listen(std::unique_ptr<QWebSocket>, QTcpSocket *, const QString &id, const QString &key)`, que lo añade, le manda el estado y, si el trabajo corre, los últimos contadores. El hilo del trabajo avisa con `QMetaObject::invokeMethod(&context_, …, Qt::QueuedConnection)` después de soltar el mutex. `changed(id)` manda lo que da `show(id)`; un error de la base ahí se dice en stderr y no sale de la función. `close()` acaba primero los trabajos y después llama a `closeAll()`.

**`Route`** gana un último campo, `live`, vacío por defecto: la función a la que se da el WebSocket. En `answer()`, una ruta con `live` cuya función da 200 contesta 426, salvo si la llamada viene del verificador.

**`HttpApi`** registra un verificador: ruta sin `live` → `deny(400, …)`; si `answer()` da 200 → `accept()`; si no, `deny(estado, código)`, y **el código es siempre una constante nuestra**, nunca un texto de fuera. Al aceptar, guarda el trabajo y el id de la clave en el temporizador de esa conexión, que muere con ella, y lo deja con el plazo de una petición: si el WebSocket no llega a hacerse, se corta. En `newWebSocketConnection` lo busca por dirección y puerto, lo **para sin borrarlo** (`watch()` cuenta las plazas con él) y llama a `live`.

### Precisiones para el encargo (Opus)
- **`add()` pone él mismo los límites del socket**, sin contar con que otro los haya puesto: mensajes y tramas de 1 KiB, y 8 KiB de búfer de lectura en el `QTcpSocket`.
- **`listen()` vuelve a preguntar a `canListen()`.** El WebSocket llega en otra vuelta del bucle: entre medias pueden haberse aceptado otros, o haberse borrado el trabajo. Si ya no cabe, se corta sin más.
- **Una sola regla de cuándo vale una clave.** La comparación que hoy hace `checkKey()` sale a `const char *whyNotValid(const ApiKey &key, qint64 now)` en `apikeys.{h,cpp}` (`"revoked"`, `"expired"` o `nullptr`), y la usan los dos.
- `JobCaps` gana `EventLimits events`, para que los tests acorten las vueltas. No es una clave de `controller.ini`.
- La hora de los contadores se guarda con ellos, bajo el mismo mutex, en el hilo del trabajo.
- El hilo del trabajo avisa siempre; `hasListeners()` lo mira el hilo principal antes de leer la base.
- `ended()`: quitar el trabajo de `running_`, mandar el estado y cerrar con `ended`. Vale también cuando lo llama `close()`, donde no hay bucle.
- `closeAll()` escribe el cierre y vacía cada socket con `flush()`; no vuelve a cerrar los que ya se estaban cerrando.
- En el destructor de `JobEvents` se desconectan las señales de cada socket antes de borrarlo.
- `answer()` se parte: la búsqueda de la ruta queda en una función que usan `answer()` y el verificador. Quien pide un WebSocket en una ruta sin `live` recibe el 400 sin mirar la clave y sin apunte.

## Alcance permitido
- Nuevos: `controller/jobevents.{h,cpp}`, `tests/tst_jobevents.cpp`
- `controller/{httpapi,jobmanager}.{h,cpp}`, `controller/apikeys.{h,cpp}` (solo `whyNotValid()`), `controller/openapi.json`, `controller/CMakeLists.txt`, `CMakeLists.txt` (`WebSockets` en `find_package`), `tests/{tst_controller,tst_jobmanager}.cpp`, `tests/CMakeLists.txt`
- Opus: `docs/`, `CLAUDE.md`, y una nota en la ADR-0006: los eventos no se guardan en `jobs/<id>/`

## Fuera de alcance
- Eventos de reservas, de agentes o de todos los trabajos a la vez; histórico en disco; el SDK (OST-506) y la GUI; `runner/`, `server/`, `rpc/`

## Interfaces y compatibilidad
- C++/Qt/API: una ruta más. Cambia una respuesta: el WebSocket en otra ruta, de ejecutarse a 400
- Protobuf, sesiones, PCAP: nada
- Windows y Linux: igual; `Qt6WebSockets` ya se despliega
- Compatibilidad hacia atrás: el Controller no se ha publicado

## Dependencias y licencia
- Ninguna nueva: Qt WebSockets 6.12.1, ya en `DEPENDENCIES.md` y en el SBOM. Pasa de indirecta a directa

## Tests
Primero en rojo. Lo que nazca verde, demostrado quitando la línea que protege.

**`tst_jobevents`** (un `QWebSocketServer` de prueba con `handleConnection()`, y plazos cortos):
- `slowReaderKeepsStates` (con y sin TLS): sin leer, 100 `stats` de 256 KiB y un `state`. Al leer: el `state` está y es el último, y han llegado menos de 100 `stats`
- `silentClientIsCut`; `answeringClientStays` (lo que duran diez `ping`)
- `busyThreadCutsNobody`: el hilo de los oyentes parado más de lo que se tarda en cortar, con un cliente en otro hilo que contesta, y otra vez con el cierre a medias. Sigue conectado, y recibe el cierre
- `pingFloodIsCut`: sin leer, cerrada, y nunca más de 4 MiB y lo de una vuelta sin enviar
- `closeWithoutAnswerIsCut`; `largeMessageIsCut` (1009); `messagesAreIgnored`
- `revokedKeyIsCut`, `expiredKeyIsCut`: 1008 en 2 s, y el oyente con otra clave sigue
- `unreadableKeysCutAll`; `closingIsTold` (`closeAll()` y destruirlo sin volver al bucle: el cliente recibe el último `state` y el 1001); `sameStateIsSentOnce`; `closedOnesLeaveNothing` (0 `QWebSocket` vivos)

**`tst_jobmanager`** (con `FakeDrone`): `statesInOrder` (del `draft` a `completed`, sin repetidos, y el último con `ended_at`), `statsWhileItSends`, `lateListenerGetsTheEnd`, `reconnectTellsTheStateNow`, `deletedDraftCloses`, `readerNeverBlocksTheJob` (un oyente que no lee: el trabajo acaba y `stop` para en su plazo)

**`tst_controller`**: `noKeyNoUpgrade` (sin clave, falsa, caducada, anulada, en la URL: 401 y un solo apunte), `unknownJobIs404`, `listenerLimitIs429`, `plainGetIs426`, `upgradeElsewhereRunsNothing` (con `POST …/start`: 400 y el trabajo sigue en `draft`), `listenerOutlivesTheDeadlines` (más que `idle` y `request`), `badHandshakeLeavesNothing`, `listenersTakePlaces` (y las devuelven), `stopIsFastWithNoisyListeners` (un oyente inunda y lee: `stop` contesta en menos de 1 s). Con TLS, `noKeyNoUpgrade` y un trabajo entero. `upgradeIsAnOrdinaryRequest` se cambia por `upgradeElsewhereRunsNothing`. `routesMatchOpenApi` y `upgradeLeavesItsPlace` siguen

- Windows y Linux: las cinco configuraciones; ASan/UBSan sin informes
- Fixtures: ninguno. Todo en `127.0.0.1`, sin drone real

## Orden del trabajo
1. `JobEvents` con `tst_jobevents`
2. `JobManager` con `tst_jobmanager`
3. `HttpApi`, `openapi.json` y `tst_controller`
4. Opus: revisión (`qt-cpp-review` y `ecc:security-review`), un cliente aparte en Python escrito a mano contra el programa de verdad en `127.0.0.1`, también al pararlo, y documentos

Un solo commit: `feat: live job events over WebSocket`

## Criterios de aceptación
- [x] Los tests de arriba, y los 74 en las cinco configuraciones sin avisos
- [x] El hilo de un trabajo no llama a nada de `JobEvents`
- [x] Ningún texto de fuera en `deny()` ni en el motivo de un cierre
- [x] `openapi.json` describe la ruta, el 101, los errores y los dos mensajes
- [x] No se modificó ningún archivo fuera del alcance
- [x] Comandos de test exactos y resultados reales en el informe

## Riesgos y rollback
- **Alguien con clave puede ocupar los 32 sitios** y dejar a otros sin eventos en vivo, no sin API. Se le anula la clave, y se cortan en un segundo.
- **Un proxy** tiene que dejar pasar el cambio de protocolo (`proxy_http_version 1.1` y las cabeceras `Upgrade` y `Connection` en nginx). Irá en `CONTROLLER.md`, sin probar.
- **Qt pone en el 101 `Access-Control-Allow-Origin: *`.** No abre nada: una página web no puede mandar la clave en un WebSocket, y sin ella es un 401.
- Lo medido vale para Qt 6.12.1. Los tests lo fijan, y hay que repetirlos al cambiar de Qt.
- Volver atrás: `git revert` del commit. No cambia la base de datos ni ningún archivo.

## Aprobaciones
- Revisión de Opus: aprobada
- Aprobación del usuario: aprobada el 2026-12-31, con los tres cambios frente al plan
