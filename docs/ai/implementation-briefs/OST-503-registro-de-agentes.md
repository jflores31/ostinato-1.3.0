# Brief de implementación — OST-503: registro de agentes

- **Plan:** `docs/superpowers/plans/2026-12-24-ostinato-next-fase4-api-seguridad-protocolos-gui.md`, tarea OST-503; [ADR-0006](../../next/ADR-0006-controller.md), decisiones 3, 6 y 7; AUT-004
- **Riesgo (§34.7):** alto — el Controller guarda los tokens de los drones y se conecta a donde le digan
- **Worktree:** `.claude/worktrees/next-fase4-dd22ba`, rama `JeshuF/next-fase4b-controller`, base `163f2b3`

## Objetivo
El Controller conoce los drones («agentes»):
1. un `admin` los da de alta con su dirección, su token y la huella de su certificado;
2. el Controller comprueba cada 10 s si contestan;
3. cualquiera con clave ve cuáles están en marcha, sus puertos y qué sabe hacer cada uno.

Todavía no envía tráfico ni cambia nada en un drone: eso es OST-504a.

## Lo que hay hoy (evidencia)
- `DroneClient` (`runner/droneclient.h`) conecta, comprueba la huella y hace llamadas que bloquean su hilo. No reconecta: para otro intento hace falta otro objeto. No aplica ninguna regla sobre a quién se manda el token.
- Esa regla está solo en la CLI: `checkTokenAgents()` (`cli/clicommands.cpp:469`).
- La lista de puertos en JSON y el documento del agente se arman dentro de las órdenes `ports` y `agents` de la CLI (`cli/clicommands.cpp:305` y `:372`).
- La función de una ruta contesta en el acto, en el hilo principal (`controller/httpapi.cpp:377`): si esperase a un drone, pararía a todos los clientes.
- **Un token malo castiga a toda la dirección** (`rpc/authpause.h`): 1, 2, 4... 60 s en los que drone rechaza también el bueno. En `127.0.0.1` eso incluye a la GUI. Solo el rechazo por esa pausa trae `retry_after_sec`.
- **Un drone que construye una lista larga no contesta sobre ese puerto.** `build()` tiene el cerrojo del puerto en escritura (`server/myservice.cpp:1819`), y `getPortConfig`, `getCapabilities` y `getStats` lo piden en lectura (`:818`, `:842`, `:1598`). Puede durar minutos: la CLI le da 300 s. `checkVersion` no lo usa.
- **`RpcServer/StopTransmitOnLastDisconnect`** (`server/drone.cpp:240`, apagado por defecto) para el tráfico cuando se va el último cliente. Un Controller siempre conectado haría que nunca se fuera el último.
- **En Windows, una carpeta de datos que ya existía se acepta con un aviso, y sin aviso si ya trae `controller.db`** (`controller/store.cpp`). Lo señaló la revisión automática de seguridad, y es cierto: otro usuario del PC podría dejar preparada una con una clave de `admin` suya. Con la carpeta por defecto no pasa, porque está en el perfil del usuario.

## Cambios frente al plan (los apruebas con el brief)
1. **No hay conexión fija.** En cada latido el Controller se conecta, pregunta y se va. Así no anula `StopTransmitOnLastDisconnect`, no ocupa un sitio de los clientes de drone, y el primer intento, el normal y el de después de una caída son el mismo código.
2. **Tras un token rechazado no reintenta** hasta que un `admin` lo cambie o se reinicie el Controller. Si no, dejaría fuera a los demás programas de su PC cada 10 s.
3. **`GET /ports` exige `agent_id`.** Una respuesta con los puertos de 64 agentes no cabría en el máximo de 1 MiB.
4. **En Windows, una carpeta de datos a la que llegan otros usuarios impide arrancar**, como ya ocurre en Linux. En OST-502b aprobaste un aviso; ahora habrá tokens dentro.
5. `offlineAgentReleasesJobs` y el 409 de borrar un agente con un trabajo en marcha pasan a OST-504a: aún no hay trabajos.

## Comportamiento deseado

### Rutas
| Ruta | Papel | |
|---|---|---|
| `GET /api/v1/agents` | viewer | todos, con su estado |
| `POST /api/v1/agents` | admin | da de alta: 201 con el agente, sin esperar a que conteste |
| `PATCH /api/v1/agents/{id}` | admin | cambia el token o la huella, y vuelve a intentarlo |
| `DELETE /api/v1/agents/{id}` | admin | lo quita |
| `GET /api/v1/agents/{id}/capabilities` | viewer | lo que drone dice de sí mismo y de cada puerto |
| `GET /api/v1/ports?agent_id=<id>` | viewer | sus puertos |

- **Alta:** `{"address": "host[:puerto]", "token": "...", "tls_pin": "<SHA-256>"}`; solo `address` es obligatorio. Un miembro desconocido o de otro tipo: 400. Cuerpo máximo, 8 KiB.
- **Cambio:** solo `token` y `tls_pin`. Lo que no aparece no cambia; `null` lo quita. **La dirección no se cambia**: el token de un drone no acaba en otro por un error; se borra y se da de alta.
- **Un agente en la respuesta:** `id` (UUID), `address`, `tls` y `has_token` (sí o no), `state`, `checked_at` (última vez que contestó, UTC, o `null`) y `error` (`{"code"}` o `null`). **Nunca el token ni la huella** (ADR-0006, decisión 6).
- El id de un puerto es `<agente>:<número>`, como en OST-504a.
- Errores: 404 agente desconocido; 409 dirección ya dada de alta; 422 `bad_address`, `bad_token`, `bad_pin`, `token_needs_tls` y `too_many_agents` (64). Ningún mensaje repite un valor recibido.

### A quién se manda el token
- Solo a `localhost`, a una dirección local, o con TLS y huella. Si no, 422 al dar de alta y al cambiar. Es la regla de la CLI: pasa a `runner/` y la usan los dos. Sin `allow_agent`.
- `tls_pin` enciende TLS; no hay TLS sin huella.
- Un drone sin token en otra máquina se puede dar de alta sin TLS, como hoy en la CLI.
- El nombre admite letras, cifras, `.`, `-` y `_`, o una IP: hasta 253 caracteres.

### El latido
- Un hilo por agente. Cada 10 s, contados desde que acaba el anterior: conectar (4 s), versión y llamadas (5 s cada una), leer y desconectar.
- **Estados:** `connecting` (aún no se sabe), `online`, `offline`. Con tres fallos seguidos, `offline`. Un token comparado y rechazado, una huella distinta o una versión incompatible lo dejan `offline` a la primera.
- **Contestar a la versión es estar vivo.** Si después vence una llamada sobre los puertos, el drone está ocupado, no caído: sigue `online`, no cuenta como fallo, se sirve lo último sabido y `warnings` lo dice. Las llamadas de puertos se repiten entonces cada 60 s, y no cada 10, hasta que una conteste: cada una que se corta deja en drone una conexión esperando el cerrojo, de las 32 que comparte cada dirección.
- **Token rechazado sin `retry_after_sec`:** no se vuelve a intentar hasta un `PATCH`. Con él, la pausa la causó otro y el token no se ha comparado: se espera ese tiempo, 60 s como mucho, **el estado no cambia y no cuenta como fallo**. Si no, un programa del mismo PC con un token viejo tumbaría los trabajos del Controller.
- **Un cambio o un borrado manda sobre el latido que estuviera a medias**: cada `PATCH` crea otro objeto, y lo que traiga el anterior se descarta. Si no, un rechazo del token viejo apagaría los intentos con el nuevo.
- `error.code` es uno de los códigos de `DroneClient`. Los textos que mande drone no salen por la API.
- Lo último sabido se sigue sirviendo con el agente `offline`, con su `checked_at`. Está en memoria: al reiniciar, vacío.
- Los hilos no tocan la base de datos: dejan una copia de lo leído bajo un cerrojo, y las rutas leen esa copia.
- **Parar no espera a los plazos:** `QThread::quit()` corta también los bucles que `DroneClient` tiene dentro. Al cerrar el Controller se avisa primero a todos los hilos y luego se espera.

### Lo que dice un drone es entrada de fuera
Se recorta antes de guardarlo:
- 256 puertos; textos de 256 caracteres; el manifiesto de un puerto, 64 KiB (`portCapabilities()` ya lo hace); el documento del agente, 256 KiB, y tiene que ser un objeto.
- Todo lo de un agente, 512 KiB **del JSON ya escrito**, porque un carácter de control ocupa seis bytes: lo que no quepa sale como `null`. Lo recortado se dice en `warnings`.
- Una respuesta de más de 768 KiB, de cualquier ruta, se convierte en un 500 `answer_too_large` en `answer()`, en vez de una conexión cortada (`kMaxUnsentBytes`).

### Datos y registro
- Tabla `agents` (`id`, `address` única y normalizada, `token`, `pin`, `created`). La versión del esquema sigue siendo 1: no se ha publicado ninguna.
- `PRAGMA secure_delete = ON`: un token cambiado o borrado no queda en el archivo.
- **`agent_add`, `agent_change` y `agent_remove` se escriben en el registro antes de hacerlo**, con quién (el id de la clave), qué agente y qué cambia, nunca el valor. Si no se pueden escribir, 503 y no se hace nada.

### La carpeta de datos en Windows
Con una carpeta o un `controller.db` que ya existían se leen el dueño y la lista de permisos. El Controller no arranca si el dueño no es el usuario, Administradores o SYSTEM, si no hay lista, o si la lista da acceso a alguien más. CREATOR OWNER (`S-1-3-0`) y OWNER RIGHTS (`S-1-3-4`) no son «alguien más». El mensaje dice qué hacer: dejar que el Controller cree la carpeta, o quitar a los demás. Vale también para las órdenes `key`.

## Alcance permitido
- Crear: `controller/agentregistry.{h,cpp}`
- Modificar: `controller/{CMakeLists.txt,main.cpp,store.*,httpapi.*,openapi.json}`; `runner/` y `cli/clicommands.cpp` (mover la regla del token y el armado del JSON de puertos y agente, para que la CLI y la API usen lo mismo; un plazo opcional para la versión en `connectTo()`, y el `retry_after_sec` que hoy tira); `tests/{CMakeLists.txt,fakedrone.h,rpcservertest.h,tst_controller.cpp}`
- Documentos (Opus): `CONTROLLER.md`, `SECURITY_MODEL.md`, `ARCHITECTURE.md`, `ADR-0006` (los nombres de las tablas), `CLAUDE.md`, el plan

## Fuera de alcance
- Reservas, trabajos y escenarios (OST-504a); avisos en vivo (OST-505b).
- Dar de alta agentes desde la línea de órdenes o desde `controller.ini`, un nombre propio para cada agente, buscar drones en la red.
- `drone`, la GUI, protobuf y los fixtures.

## Interfaces y compatibilidad
- `ostinato-cli`: la misma salida y los mismos códigos. `tst_cli` no se toca.
- `ostinato-cli` da el mismo plazo de hoy a la versión: el nuevo parámetro es opcional.
- drone ve un cliente corriente que se conecta y se va. No pide reservas ni cambia puertos.

## Dependencias y licencia
Ninguna nueva. `ostcontroller` pasa a enlazar `ostrunner`.

## Tests (primero, y en rojo)
`tst_controller`, con `FakeDrone` en `127.0.0.1` y plazos cortos. A `FakeDrone` le falta: callar, tardar en cualquier llamada, y cerrar y volver en el mismo puerto.
- **Papeles y rutas:** `viewerCannotRegister`, `agentRoles_data`; `routesMatchOpenApi` y `everyRouteHasARole` crecen solos.
- **Alta y cambio:** `registerAgent_data` (direcciones, token, huella, miembros desconocidos, 64 y uno más, repetida con otra escritura), `clearTextTokenToRemoteRefused_data` (alta y cambio; `192.0.2.1`, un nombre, `0.0.0.0`), `rotateToken`, `patchKeepsTheRest`.
- **Secretos:** `agentTokenNeverReturned` (todas las rutas, el registro y stderr), `oldTokenLeavesTheFile` (tras cambiar y tras borrar, se busca en todos los archivos de la carpeta).
- **Latido:** `heartbeatMarksOffline`, `agentComesBack`, `silentAgentGoesOffline`, `slowAgentDoesNotBlockOthers` (los demás agentes y las rutas), `wrongTokenIsTriedOnce`, `pauseIsRespected` (se espera, y el agente sigue `online`), `busyDroneStaysOnline` (contesta la versión y calla en `getPortConfig`), `patchDuringAHeartbeat` (el rechazo del token viejo llega después del cambio), `pinMismatchGoesOffline`, `noConnectionBetweenBeats`, `lastKnownWhileOffline`, `removeAndCloseDoNotWait` (con un drone mudo, en menos de 1 s).
- **Entrada de fuera:** `hostileAgentIsBounded_data` (300 puertos, nombres enormes y con NUL, manifiestos de 64 KiB, documento que no es un objeto o de 1 MiB, ids repetidos; en todas, las rutas contestan 200), `answerTooLargeIs500`.
- **Registro:** `agentChangesAreLoggedFirst`, y con el registro roto, 503 y nada cambia.
- **Carpeta en Windows:** `sharedFolderRefused_data` (Usuarios en la lista de la carpeta, solo en la de `controller.db`, sin lista) y `ownFolderAccepted_data` (la hecha por el Controller, una heredada del perfil, y con CREATOR OWNER y con OWNER RIGHTS en la lista). El rojo de hoy: arranca.
- `tst_cli` y `tst_scenariorunner`, sin tocar y en verde.

Ningún test arranca el programa con una dirección que pueda escuchar fuera del PC, ni conecta con otra que no sea `127.0.0.1`: las altas de direcciones remotas aceptadas se prueban con `192.0.2.1` y el latido parado.

## Criterios de aceptación
- [ ] Los tests nuevos, vistos en rojo con su mensaje
- [ ] ctest completo en las cinco configuraciones, 0 avisos, 0 informes de ASan/UBSan
- [ ] La salida de `ostinato-cli ports` y `agents` no cambia
- [ ] El programa instalado y `make_sbom.py`, bien
- [ ] Ningún archivo fuera del alcance
- [ ] `qt-cpp-review` y `ecc:security-review`; peticiones hostiles y memoria, medidas con el programa real

## Riesgos y rollback
- **Quien sea `admin` puede hacer que el Controller se conecte a cualquier dirección y puerto** que él alcance. Solo recibe un código de error, no lo que contesten. Se documenta.
- **Un drone hostil** puede mandar respuestas de 64 MiB, el máximo del RPC, y el Controller las tiene en memoria mientras las lee, 5 s como mucho. Se documenta: dar de alta solo drones de confianza.
- **Con el drone parado, otro usuario del mismo PC puede escuchar en su puerto** y recibir el token en claro en cada latido. Con la GUI ya pasa, pero aquí es continuo. Se documenta: en un PC compartido, TLS y huella también en local.
- **Un cliente que prueba tokens** desde el PC del Controller: cada latido bueno borra la cuenta de fallos de esa dirección, como ya hace hoy cualquier cliente que entra bien.
- **Sin clave**, el cuerpo de 8 KiB sube lo que alguien puede hacer reservar a unos pocos MB en total. Se mide.
- **Rollback:** revertir el commit. La tabla nueva no molesta a la versión anterior.

## Ajustes al implementarlo
- Archivos nuevos `runner/droneinfo.{h,cpp}`: la regla del token, la huella, la lista de puertos y el documento del agente, que usan la CLI y el Controller. Con un tope de puertos se pide solo lo que cabe, y lo que drone añada sin pedirlo se descarta; la CLI sigue sin tope.
- `error.code` tiene un valor más que los de `DroneClient`: `auth_paused`, la pausa que causó otro.
- `answer_too_large` se decide en `handleRequest()`, que es donde se escribe el JSON, y no en `answer()`.
- `DELETE` contesta 204 sin cuerpo. Qt añade `Content-Length: 0`, que la norma no quiere en un 204 y que ningún cliente nota.
- `"token": null` en el alta es un 400: `null` quita algo, y en el alta no hay qué quitar.
- La lista de puertos y el documento del agente se cambian juntos o no se cambian.
- `connectTo()` olvida el error, la huella y la pausa del intento anterior: una huella distinta de antes tapaba el fallo nuevo.
- `main.cpp` tiene los dos ganchos de direcciones MAC que pide `ostproto` y apaga `qDebug`: el canal RPC escribiría cada mensaje en cada latido.
- `tst_controller` tarda unos 2 minutos, con un límite de 600 s en CTest.

**Medido con el programa real y un drone falso en `127.0.0.1`** (`msvc-release`, un agente): el máximo de memoria al leer una respuesta es 73 MiB con una de 1 MiB, 276 con 4, 547 con 8 y **4336 con 64**, el máximo del RPC. La devuelve después, y las rutas siguen contestando en menos de 40 ms, salvo si un `admin` cambia o borra ese agente mientras se lee: el hilo principal espera al del agente, y la API entera se para 10 s con 64 MiB (33 ms con 4). El riesgo aceptado con el brief hablaba de los 64 MiB, no de lo que ocupan ya leídos.

### Tope de las respuestas (aprobado por el usuario el 2026-12-25, después del commit `4309760`)
- El Controller no lee una respuesta de drone de más de 1 MiB: corta la conexión con la cabecera, y `warnings` lo dice. `PbRpcChannel::setMaxMessageLength()`, que solo baja el límite de 64 MiB; lo pasa `DroneClient::connectTo()`. La GUI y la CLI siguen con 64 MiB. Amplía el alcance a `rpc/pbrpcchannel.{h,cpp}` y `tests/tst_pbrpcchannel.cpp`.
- La respuesta más grande de un drone nuestro con 256 puertos es la de los manifiestos: unos 800 bytes por puerto y unos 200 KiB en total (calculado con el código de drone, no medido con uno real).
- Medido: con una respuesta de 64 MiB el Controller se queda en 4 MiB. **Justo por debajo de 1 MiB, el peor caso no es el de antes**: una lista de estadísticas vacías, 2 bytes por elemento, ocupa 205 MiB (los 73 de arriba eran de otro mensaje). Con 64 drones así a la vez, más de 6 GiB, donde se cortó la medida; el máximo calculado son 13. Un cambio o un borrado mientras tanto, 32 ms.
- Dos filas de `hostileAgentIsBounded` mandaban más de 1 MiB: ahora mandan menos, y siguen probando el recorte.

## Aprobaciones
- Revisión de Opus: aprobada
- Revisado también por la sesión principal, que lo recomienda con cinco precisiones, ya incorporadas: drone ocupado, cambio con un latido a medias, pausa causada por otro, tamaño del JSON escrito y permisos de Windows.
- Aprobación del usuario: aprobado el 2026-12-25, con los cuatro cambios frente al plan
