# Brief de implementación — OST-507c: pausa tras un token erróneo, segundo token y tope de conexiones

- **Plan:** `docs/superpowers/plans/2026-12-24-ostinato-next-fase4-api-seguridad-protocolos-gui.md`, tarea OST-507c; [ADR-0003](../../next/ADR-0003-rpc-token.md), mejoras 4 y 8; SEC-001
- **Riesgo (§34.7):** alto — es la puerta de entrada de drone: un fallo deja fuera a quien tiene el token, o no frena a quien no lo tiene
- **Worktree:** `.claude/worktrees/next-fase4-dd22ba`, rama `JeshuF/next-fase4-dd22ba`, base: `e655713` (OST-507b)

## Objetivo
1. Quien prueba tokens desde una dirección espera cada vez más: 1, 2, 4… hasta 60 s.
2. El token se puede cambiar sin cortar a todos los clientes a la vez.
3. Un cliente no puede hacer que drone cree hilos sin límite, ni ocupar sitios sin identificarse.
4. Quien tiene el token bueno y se encuentra la pausa entra solo cuando acaba, sin volver a escribirlo.

## Comportamiento actual (evidencia)
- `RpcServer::incomingConnection()` crea un hilo por conexión, sin límite y antes de mirar nada (`rpc/rpcserver.cpp:63`). `connections_` solo cuenta.
- Una conexión en claro que no manda nada se queda para siempre: el único plazo es el del saludo TLS, y empieza con el primer byte (`rpc/rpcconn.cpp`, `startTls()`, 10 s).
- `checkClientVersion()` compara el token en tiempo constante y drone cierra tras cada fallo, pero se puede volver a conectar en el acto (`server/versioncheck.h`). Que falte el token y que sea erróneo dan la misma respuesta.
- `setRpcTokens()` ya admite varios: el de `drone.ini` y el que la GUI da a su drone por el entorno (`server/drone.cpp`).
- **GUI:** con `auth_failed` escribe un texto fijo, no reintenta y abre la ventana del token (`client/portgroup.cpp:308`, `client/portswindow.cpp:750`). La primera vez se conecta **sin** token si no lo tiene. Si drone cierra sin responder, reintenta a los 2, 4… 60 s. Manda `checkVersion` nada más conectar; con un certificado por aprobar, corta la conexión antes de preguntar.
- **CLI:** `auth_failed`, con el texto de drone y salida 3 (`cli/droneclient.cpp:235`). No reintenta.
- La GUI abre una conexión por grupo de puertos, y la CLI una por agente. Nada del repositorio se acerca a 32.
- Un cliente IPv4 puede llegar como `::ffff:a.b.c.d` si drone escucha en todas las interfaces.

## Comportamiento deseado

### 1. La pausa (`rpc/authpause.h`)
```cpp
// Who a peer is for the pause and for the limit of connections: its IPv4
// address, also when it comes mapped in IPv6, or the /64 of its IPv6 one
QHostAddress peerKey(const QHostAddress &peer);

// Not thread safe; the time is a parameter
class AuthPause {
public:
    int remainingSec(const QHostAddress &peer, qint64 nowMs) const; // rounded up; 0: none
    void failed(const QHostAddress &peer, qint64 nowMs);            // 1, 2, 4 ... 60 s
    void succeeded(const QHostAddress &peer);
};
```
- **Solo cuenta un token que se manda y es erróneo.** Uno que falta recibe siempre la respuesta de hoy, también durante la pausa y sin `retry_after_sec`, y no suma: la GUI se conecta así la primera vez, y no adivina nada.
- **Durante la pausa se rechaza sin mirar el token que se manda**, también el bueno: si el bueno pasara, la pausa no frenaría a nadie. Un rechazo durante la pausa no la alarga.
- Entrar con un token bueno borra la cuenta. También se olvida a los 10 minutos del último fallo.
- Guarda 1024 direcciones como mucho. Llena, deja caer la que antes acaba su pausa.
- `MyService` mira la pausa, compara y apunta el fallo bajo un mismo cerrojo: si no, 32 conexiones a la vez probarían 32 tokens por pausa. Ese cerrojo no se coge con el de un puerto.
- Afecta también a `127.0.0.1`. Sin tokens configurados no hay pausa.

### 2. Lo que ve el cliente
- `VersionCompatibility.retry_after_sec = 5` (uint32, opcional), solo en un rechazo por la pausa, junto a `auth_failed` y este texto: `Too many wrong tokens from this address: wait 8 s`. Un cliente de la 1.3.0 lo ignora y enseña el texto. Fuera de la pausa la respuesta es byte a byte la de hoy.
- **GUI:** con `retry_after_sec` no abre la ventana. Lo escribe en el registro y vuelve a conectar sola, con el mismo token, cuando pasa ese tiempo (con el temporizador de reconexión que ya tiene; el valor viene de la red: entre 1 y 60 s). Si el token resulta erróneo, entonces abre la ventana. Desconectar el grupo de puertos durante la espera cancela el reintento: hoy `disconnectFromHost()` no para `reconnectTimer` (`client/portgroup.h:99`), y vale para cualquier espera.
- **CLI:** `auth_failed`, como hoy, con el texto que dice cuánto esperar. No reintenta.

### 3. El tope de conexiones (`rpc/rpcserver.{h,cpp}`)
- **64 a la vez, 32 por dirección** (`peerKey()`). Siempre, haya token o no, y sin clave para cambiarlo.
- Se mira antes de crear el hilo, con `getpeername()` sobre el descriptor. La que sobra se cierra sin respuesta, no cuenta en `connectionCount()` y no emite `connectionClosed()` ni `lastClientDisconnected()`: si lo hiciera, `StopTransmitOnLastDisconnect` podría parar envíos.
- El sitio se libera cuando la conexión acaba, también si acaba mal.
- drone lo dice en stderr, una línea por minuto como mucho.

### 4. La conexión que no se identifica (`rpc/rpcconn.{h,cpp}`)
- La conexión que a los 10 s de entrar no ha pasado `checkVersion` se cierra, **haya token o no**. El plazo cuenta desde que entra, con TLS o sin él, y no se renueva por mandar bytes. Sin plazo, 32 conexiones mudas de una dirección, o 64 entre dos, dejarían fuera a los demás de un drone sin token.
- No quita nada a quien se identifica: antes de `checkVersion` drone no atiende otra cosa (`rpc/rpcconn.cpp:576`), y la GUI y la CLI lo mandan nada más conectar. **Sin comprobar:** python-ostinato, cuyo código no está en las direcciones probadas; si conecta y espera más de 10 s, tendrá que volver a conectar.
- `RpcServer::setVersionCheckTimeout(int ms)`, 10 s si nadie lo llama: solo lo cambian los tests.
- **Conexiones muertas:** drone pone `QAbstractSocket::KeepAliveOption` en cada una. Hoy no lo pone nadie: si la red se cae con la conexión en reposo, su sitio sigue ocupado hasta reiniciar drone. El plazo es el del sistema, unas 2 horas por defecto en Windows y Linux. También hace que `StopTransmitOnLastDisconnect` acabe saltando en ese caso.

### 5. El segundo token
- `RpcServer/PreviousToken`, con las reglas de `Token` (16 caracteres, sin coma suelta). Un cliente entra con cualquiera de los dos.
- Sin `RpcServer/Token`, o igual a él, drone no arranca: es un cambio de token a medias.
- Mientras exista, drone lo dice en stderr al arrancar: `RpcServer/PreviousToken still opens this drone: take it out when no client uses it`. Nunca escribe un token.

### 6. El registro de OST-507b
- `auth_failed` lleva `wait_s` si fue por la pausa. Sigue limitado a 60 por minuto.

## Reparto y detalle

**Parte C1, la entrada:** apartados 1, 2 (drone y CLI), 5 y 6. Archivos: `rpc/{authpause.h,CMakeLists.txt}`, `common/protocol.proto`, `server/{versioncheck.h,settings.h,drone.cpp,myservice.h,myservice.cpp}`, `tests/{tst_rpctoken,tst_myservice,tst_droneparams,tst_cli}.cpp`.
1. La lógica va en `server/versioncheck.h`, no en `MyService`: otra `checkClientVersion()`, que recibe además `AuthPause &`, la dirección y la hora. Sin tokens en drone o sin token en la petición, llama a la de hoy y no toca la pausa. Con uno: si hay pausa, rechaza sin compararlo; si no, llama a la de hoy y apunta `failed()` si la respuesta lleva `auth_failed`, o `succeeded()`.
2. `MyService::checkVersion()` la llama entera bajo un `QMutex` propio, y lo suelta antes del registro y de `done->Run()`. El reloj es `nowMs_`. La dirección sale de `RpcPeer::address`.
3. Los rechazos del arranque: `RpcServer/PreviousToken <problema>` con las reglas de `Token`; `RpcServer/PreviousToken needs RpcServer/Token: it is the token that clients may still use after a change` si falta `Token`, aunque la GUI dé el suyo por el entorno; `RpcServer/PreviousToken is the same as RpcServer/Token` si son iguales. Vacío es como si no estuviera, igual que `Token`.

**Parte C2, las conexiones y la GUI:** apartados 2 (GUI), 3 y 4. Archivos: `rpc/{rpcserver,rpcconn}.{h,cpp}`, `client/portgroup.{h,cpp}`, `tests/{tst_rpcserver,tst_portgroup}.cpp`, `tests/{rpcservertest.h,fakedrone.h}`.
0. Dos arreglos de la revisión de C1:
   - `retry_after_sec` va en la lista de campos posteriores a los fixtures (`compatFieldsAfterFixtures()`, `tests/compatfixtures.h`): sin él falla `tst_compatfixtures`. Los fixtures no se tocan.
   - `rpcTokensFromSettings()` pasa de `server/versioncheck.h` a `rpc/rpctoken.h`, junto a `rpcTokenFromSetting()`, recibe los dos `QVariant` y no los ajustes, y `versioncheck.h` deja de incluir `settings.h`. `client/settings.h` y `server/settings.h` tienen la misma guarda: con `fakedrone.h` incluido, `tst_portgroup` se quedaba sin el de la interfaz.
1. La que sobra se cierra con un `QTcpSocket` local que toma el descriptor y hace `abort()`: así no hace falta `closesocket()` ni `close()`. Si `getpeername()` falla, la conexión sigue como hoy y cuenta solo en el total.
2. El plazo es un `QTimer` de un solo disparo, creado en `RpcConnection::start()`. Al saltar mira si `checkVersion` pasó; no hace falta pararlo antes.
3. En la GUI, el tiempo de `retry_after_sec` va a `reconnectAfter`, y `on_rpcChannel_disconnected()` arranca el temporizador como siempre. `connectToHost()` lo para: si el usuario conecta a mano durante la espera, no queda un segundo intento pendiente.

**Parte C3, dos arreglos de la revisión de C2:** archivos `client/{portgroup.h,portgroup.cpp,portviewactions.h,portswindow.cpp}`, `tests/{tst_portgroup.cpp,tst_portviewactions.cpp,fakedrone.h}`.
1. **Un rechazo no se reintenta solo.** `on_rpcChannel_disconnected()` corre antes que `processVersionCompatibility()`, así que `reconnect = false` llega con el temporizador en marcha y la GUI vuelve a los 2 s con el mismo token. Es de antes de esta tarea, pero ahora cada reintento alarga la pausa mientras el usuario escribe el token bueno. Las ramas de `auth_failed` sin `retry_after_sec` y de versión incompatible paran `reconnectTimer`, como ya hace la de TLS; la segunda, antes de abrir su ventana.
2. **«Disconnect Port Group» se puede pulsar durante la espera.** Hoy el menú lo desactiva con el socket cerrado, y el apartado 2 promete que cancela el reintento. Con una reconexión pendiente quedan activos los dos: Connect (ahora) y Disconnect (cancela). Vale para cualquier espera, también la de un drone apagado. El menú se pone al día cuando la espera empieza y cuando se cancela.

## Alcance permitido
- Crear: `rpc/authpause.h`
- `rpc/{CMakeLists.txt,rpctoken.h,rpcserver.h,rpcserver.cpp,rpcconn.h,rpcconn.cpp}`, `common/protocol.proto` (el campo), `server/{settings.h,drone.cpp,versioncheck.h,myservice.h,myservice.cpp}`, `client/{portgroup.h,portgroup.cpp,portviewactions.h,portswindow.cpp}`
- `tests/{CMakeLists.txt,rpcservertest.h,fakedrone.h,compatfixtures.h,tst_rpctoken.cpp,tst_rpcserver.cpp,tst_droneparams.cpp,tst_myservice.cpp,tst_cli.cpp,tst_portgroup.cpp,tst_portviewactions.cpp}`
- **Opus, no el implementer:** `docs/next/{SAFETY,SECURITY_MODEL,ARCHITECTURE,ADR-0003-rpc-token,ADR-0004-rpc-v2}.md`, `README.md`, `CLAUDE.md`, el registro

## Fuera de alcance
- Un límite de peticiones por segundo a un cliente que ya entró.
- Claves para cambiar 64, 32, 10 s o 60 s.
- Decir qué cliente usa todavía el token anterior.
- Las claves con papeles del Controller (4B).

## Interfaces y compatibilidad
- Protobuf: un campo opcional nuevo, que solo aparece en un rechazo por la pausa.
- Un cliente de la 1.3.0 o python-ostinato entra como antes. Si manda un token erróneo muchas veces, espera.
- Fixtures de la 1.3.0: sin cambios.
- Windows y Linux: `getpeername()` está en los dos; la cabecera cambia.

## Dependencias y licencia
- Ninguna nueva.

## Tests (primero, y en rojo)
- `tst_rpctoken`: `pauseDoubles` (1, 2, 4… 60 y ahí se queda; a mitad de un segundo, redondea hacia arriba), `pauseIsPerPeer_data` (IPv4, mapeada en IPv6, mismo /64, otro /64), `refusalDoesNotExtendIt`, `rightTokenForgetsIt`, `tenQuietMinutesForgetIt`, `tableIsBounded`.
- `tst_myservice`: `rightTokenDuringThePauseIsRefused` (con `retry_after_sec`, y entra al acabar), `missingTokenIsNotAFailure` (antes de la pausa y durante ella, la respuesta de hoy byte a byte), `parallelGuessesCountOne` (32 hilos con tokens erróneos: solo uno se llega a mirar por pausa), `noTokenNoPause`.
- `tst_rpcserver`: `connectionOverTheLimitIsClosed_data` (32 por dirección, 64 en total con varias `127.0.0.x`), `closedConnectionLeavesItsPlace`, `refusedConnectionIsNotCounted` (ni `connectionClosed()` ni `lastClientDisconnected()`), `silentConnectionIsClosed` (con token y sin él), `slowConnectionIsClosed` (un byte cada poco no lo renueva), `checkedConnectionStays`, `keepAliveIsOn` (la opción, leída en el socket aceptado).
- `tst_droneparams`: `previousToken_data` (vale, sin `Token`, igual, corto, con coma) y que ningún token salga en stderr.
- `tst_cli`: el texto con la espera, y salida 3.
- GUI: que con `retry_after_sec` no se pida el token y se vuelva a conectar; que desconectar en la espera lo cancele, y que el valor de la red se limite.

## Criterios de aceptación
- [ ] Los tests nuevos, vistos en rojo con su mensaje antes del arreglo
- [ ] `ctest` completo en `msvc-release`, `msvc-debug`, `linux-release`, `linux-clang-release` y `linux-asan`
- [ ] Fixtures de la 1.3.0 idénticos byte a byte
- [ ] Ningún archivo fuera del alcance, y `git diff --check` limpio
- [ ] `qt-cpp-review` y `ecc:security-review` de Opus

## Riesgos y rollback
- **Quien comparte tu dirección puede dejarte fuera:** otro equipo tras el mismo router, otro usuario del mismo PC, o cualquier equipo de tu red local si os conectáis por IPv6 (drone los cuenta como uno solo). Si prueba tokens sin parar, el tuyo no entra mientras dure. Las conexiones ya abiertas siguen. `SAFETY.md` lo dice.
- **El tope protege a drone, no la disponibilidad:** dos direcciones pueden ocupar los 64 sitios. Cada sitio dura 10 s como mucho si no se identifica; sin token, identificarse no cuesta nada, así que ahí el tope solo protege la memoria y los hilos.
- **Quien tiene muchas direcciones** prueba más tokens. Contra eso está la longitud del token: el de 64 caracteres que propone el README no se adivina.
- **Vuelta atrás:** revertir el commit. No hay datos que migrar.

## Aprobaciones
- Revisión de Opus: aprobada
- Aprobación del usuario: «Apruebo el plan de OST-507c», 2026-12-24 (riesgo alto; incluye que durante la pausa tampoco entre el token bueno)
- Cambios sobre lo aprobado, el plazo de 10 s también sin token y `KeepAliveOption`: «añade los dos cambios al plan de OST-507c», 2026-12-24
