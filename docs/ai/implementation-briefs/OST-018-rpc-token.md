# Brief de implementación — OST-018: token opcional en el RPC de drone

- **Plan:** Ostinato Next Plan Maestro, cierre de la Fase 1, Tarea 18. Decisión: [ADR-0003](../../next/ADR-0003-rpc-token.md), aceptado el 2026-12-06 con las mejoras 1 y 2 ("Si con las mejoras").
- **Riesgo (§34.7):** alto. Es autenticación y cambia `common/protocol.proto`. El ADR está aprobado; la implementación sigue el ciclo normal.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `88b3fd4`.

## Objetivo
drone acepta una clave `RpcServer/Token` en `drone.ini`.
- Con token, solo pasan `checkVersion` los clientes que lo envían. A los demás se les responde `kIncompatible` con `auth_failed` y se cierra la conexión.
- La GUI envía el token de cada `host:port` y lo pide con un diálogo, de uno en uno, cuando drone lo rechaza.
- Ningún log muestra el token.
- Sin token, todo sigue como hoy, salvo un cambio: una versión no válida también cierra la conexión (mejora 1).

## Comportamiento actual (evidencia del scout, comprobada por Opus)
- `common/protocol.proto:24-36`: proto2. `VersionInfo` tiene `version = 1` y `client_name = 2`; `VersionCompatibility` tiene `result = 1` (`kIncompatible = 0`, `kCompatible = 1`) y `notes = 2`. El número 3 está libre en los dos.
- `server/myservice.cpp:794-836` (`checkVersion`):
  - compara mayor y menor (`:819`);
  - si coinciden, `kCompatible` y `EnableNotif(client_name != "python-ostinato")` (`:820-822`);
  - si no, `kIncompatible`, la nota "Drone needs controller version %1.%2.x" y `TriggerDisconnect()` (`:824-828`);
  - una versión no válida (`:815-816`) hace `SetFailed("invalid version information")` **sin** `TriggerDisconnect()` (`:834-836`).
- `rpc/rpcconn.cpp`:
  - la puerta deja pasar solo el método 15 hasta `isCompatCheckDone` (`:332-339`);
  - `isCompatCheckDone = true` tras cualquier respuesta a 15, sea cual sea el resultado (`:197-200`);
  - `_exit` cierra si `controller->Disconnect()` (`:202-204`);
  - la rama de error (`:131-142`) también pasa por `_exit`;
  - los volcados de depuración `req->DebugString()` están en `:389` y `:408` (el de `:408`, para todo método salvo el 13).
- `rpc/pbrpcchannel.cpp:204`, `:222`, `:251` y `:466`: el cliente también vuelca `req->DebugString()`.
- `server/drone.cpp:61-102` (`Drone::init`):
  - lee `drone.ini` con `appSettings`;
  - una dirección no válida escribe en stderr y devuelve `false` (`:72-80`);
  - `service` se crea en el constructor (`:44`) antes de `init()`.
- Cliente:
  - `client/portgroup.cpp:172-192` envía `checkVersion` (`client_name = "ostinato"`);
  - `:212-234`: con `kIncompatible` pone `reconnect = false`, abre un `QMessageBox` modal y no reconecta;
  - `connectToHost()` está en `client/portgroup.h:84-88`;
  - la reconexión pasa por `on_rpcChannel_disconnected()` (`client/portgroup.cpp:252-284`).
- Lista de port groups:
  - `PortGroupList` es un `QObject` sin señales propias (`client/portgrouplist.h:33-35`);
  - `addPortGroup` conecta las señales de cada `PortGroup` y llama a `connectToHost()` (`client/portgrouplist.cpp:85-115`);
  - `indexOfPortGroup(quint32)` existe (`:153-160`);
  - `PortsWindow` guarda la lista en `plm` (`client/portswindow.cpp:49`).
- Ajustes de la GUI: `appSettings` global (`client/settings.h:26`, `client/main.cpp:109-114`): `ostinato.ini` en modo portable o el registro del usuario.
- Sesión: `PortGroupContent` solo tiene `server_name` y `server_port` (`common/fileformat.proto:46-51`).
- Biblioteca `pbrpc`: enlaza `protobuf::libprotobuf` y `Qt6::Network`, no `ostproto` (`rpc/CMakeLists.txt`). Por eso la ocultación del token en los logs se hace por reflexión, sin conocer `VersionInfo`.

## Comportamiento deseado e interfaces (exactas)

### Protobuf (`common/protocol.proto`)
- `VersionInfo`: `optional string auth_token = 3;`
- `VersionCompatibility`: `optional bool auth_failed = 3;`
- Sin valores nuevos en el enum (lo explica el ADR, decisión 1).

### `rpc/rpctoken.h` (nuevo, solo cabecera, cabecera GPL del repo)
- `constexpr int kMinRpcTokenLength = 16;`
- `const char kRpcAuthFailedNote[] = "Authentication required: the token is missing or wrong";`
- `inline bool rpcTokenMatches(const QByteArray &expected, const QByteArray &given)`:
  - calcula SHA-256 de los dos con `QCryptographicHash`;
  - compara los 32 bytes acumulando XOR, sin salida temprana;
  - devuelve si son iguales. Sin casos especiales: decidir qué hacer con un token vacío es cosa de quien llama.
- `inline bool rpcTokenFromSetting(const QVariant &value, QByteArray *token, QString *problem)`:
  - un `QVariant` no válido o una cadena vacía dejan `*token` vacío y devuelven `true` (sin autenticación);
  - un `QStringList`, que es lo que da QSettings con una coma en un valor INI sin comillas, devuelve `false` con `*problem = "contains a comma: put the whole value in double quotes"`;
  - una cadena de menos de `kMinRpcTokenLength` (`QString::size()`) devuelve `false` con `*problem = "is too short: use at least 16 characters"`;
  - en otro caso, `*token = value.toString().toUtf8()` y devuelve `true`.
- `inline std::string rpcRedactedDebugString(const google::protobuf::Message &msg)`:
  - si el descriptor tiene un campo `auth_token` de tipo string y está puesto, devuelve el `DebugString()` de una copia (`msg.New()` y `CopyFrom`) con ese campo puesto a `"<redacted>"`;
  - si no, devuelve `msg.DebugString()`;
  - nunca modifica `msg`, y libera la copia (`std::unique_ptr`).
- Añadirla a la lista de `rpc/CMakeLists.txt`.

### `server/versioncheck.h` (nuevo, solo cabecera)
- `enum class VersionCheck { Accepted, Refused, Invalid };`
- `inline VersionCheck checkClientVersion(const QByteArray &token, const QString &serverVersion, const OstProto::VersionInfo &request, OstProto::VersionCompatibility *reply)`, por este orden:
  1. Si `token` no está vacío y `!rpcTokenMatches(token, QByteArray::fromStdString(request.auth_token()))`: `reply` con `kIncompatible`, `auth_failed = true` y `notes = kRpcAuthFailedNote`. Devuelve `Refused`. El token va antes que la versión.
  2. Si la versión del cliente tiene menos de 2 partes separadas por `.`: devuelve `Invalid` sin tocar `reply`.
  3. Si mayor y menor coinciden con `serverVersion`: `kCompatible`. Devuelve `Accepted`.
  4. Si no: `kIncompatible` con `notes = "Drone needs controller version %1.%2.x"`, la misma frase de hoy. Devuelve `Refused`.
- `MyService::checkVersion` se reduce a llamar a `checkClientVersion(rpcToken_, QString(version), *request, response)` y aplicar el resultado:
  - `Accepted`: `EnableNotif(request->client_name() != "python-ostinato")`, como hoy;
  - `Refused`: `TriggerDisconnect()`;
  - `Invalid`: `SetFailed("invalid version information")` **y** `TriggerDisconnect()`. Es la mejora 1.
  - Después, `done->Run()`.

### drone
- `server/settings.h`: `const QString kRpcServerToken("RpcServer/Token");`
- `server/myservice.h/.cpp`:
  - `void setRpcToken(const QByteArray &token);` y el miembro `QByteArray rpcToken_;`;
  - se fija una vez en `Drone::init()`, antes de `registerService`, así que antes de cualquier conexión: luego solo se lee desde los hilos de conexión, sin bloqueo. Comentarlo en la cabecera.
- `server/drone.cpp` (`Drone::init`), antes de `registerService`:
  - `rpcTokenFromSetting(appSettings->value(kRpcServerToken), &token, &problem)`;
  - si falla, escribe en stderr `"RpcServer/Token <problem>\n"`, hace `fflush` y devuelve `false`, como con la dirección no válida;
  - si el token no está vacío, `service->setRpcToken(token)` y escribe en stderr `"Clients must send the token set in RpcServer/Token\n"`. Nunca el token.

### Logs
- `rpc/rpcconn.cpp:389` y `:408`, y `rpc/pbrpcchannel.cpp:204`, `:222`, `:251` y `:466`: `rpcRedactedDebugString(*req)` (o `*call.request`) en lugar de `DebugString()`.
- `rpc/rpcconn.cpp`, en `sendRpcReply`: cuando la respuesta al método 15 pide cerrar (`controller->Disconnect()`), escribe en stderr, antes de `disconnectFromHost()`, una línea:
  - formato: `"Client <address>:<port> refused at the version check: <motivo>\n"`;
  - motivo: si la llamada falló, `controller->ErrorString()`; si no, el campo `notes` de la respuesta leído por reflexión (`FindFieldByName("notes")`);
  - el token nunca aparece.
  - Comprobar que `pendingMethodId` todavía vale 15 en ese punto; si se reinicia antes, guardar el valor.

### Cliente
- `client/rpctokenstore.h` (nuevo, solo cabecera):
  - `const QString kRpcTokensGroup("RpcTokens");`
  - `inline QString rpcTokenSettingsKey(const QString &host, quint16 port)` devuelve `"RpcTokens/<host>:<port>"`;
  - `inline QByteArray storedRpcToken(const QSettings &settings, const QString &host, quint16 port);`
  - `inline void storeRpcToken(QSettings &settings, const QString &host, quint16 port, const QByteArray &token);`: el token vacío borra la clave;
  - `inline void removeRpcToken(QSettings &settings, const QString &host, quint16 port);`
  - el valor se guarda como `QString::fromUtf8(token)`.
- `client/portgroup.h/.cpp`:
  - miembros `QByteArray authToken_;` y `bool connectWhenDisconnected_ = false;`;
  - pública `void connectWithToken(const QByteArray &token);` y señal `void authenticationRequired(quint32 portGroupId);`;
  - constructor: `if (appSettings) authToken_ = storedRpcToken(*appSettings, serverName, port);`;
  - `on_rpcChannel_connected()`: si `authToken_` no está vacío, `verInfo->set_auth_token(authToken_.toStdString())`;
  - `processVersionCompatibility()`: antes del `QMessageBox` de versión, si `kIncompatible` y `auth_failed()`:
    - `logError(id(), "Drone needs a token: the token sent is missing or wrong")`;
    - `compat = kIncompatible`, `reconnect = false`, `emit portGroupDataChanged(mPortGroupId)` y `emit authenticationRequired(mPortGroupId)`;
    - sin `QMessageBox`, y `goto _error_exit`;
  - `connectWithToken()`: `authToken_ = token`. Si el canal está en `UnconnectedState`, `connectToHost()`; si no, `connectWhenDisconnected_ = true`;
  - `on_rpcChannel_disconnected()`: al final, si `connectWhenDisconnected_`, lo pone a `false` y llama a `connectToHost()`;
  - `disconnectFromHost()` también pone `connectWhenDisconnected_ = false`.
- `client/portgrouplist.h/.cpp`: señal `void authenticationRequired(quint32 portGroupId);`. En `addPortGroup`, `connect(&portGroup, &PortGroup::authenticationRequired, this, &PortGroupList::authenticationRequired);`.
- `client/tokenpromptqueue.h/.cpp` (nuevo, `QObject`):
  - `void request(quint32 portGroupId)`:
    - ignora un id que ya se está preguntando o que ya está en la cola;
    - si no hay ninguno en curso, lo pone en curso y emite `promptNeeded(id)`;
    - si lo hay, lo añade a la cola.
  - `void finished()`: deja de haber uno en curso; si la cola no está vacía, toma el primero, lo pone en curso y emite `promptNeeded`.
  - `bool isBusy() const;` y `int queued() const;`
  - señal `void promptNeeded(quint32 portGroupId);`
- `client/tokendialog.h/.cpp` (nuevo, `QDialog` hecho en código, sin `.ui`):
  - título "Drone Token";
  - un `QLabel` en texto plano (`Qt::PlainText`) con "The drone at %1 needs a token to accept this connection.", donde `%1` es `serverFullName()`;
  - `QLineEdit` con `QLineEdit::Password`, `objectName` `tokenEdit`, nombre accesible "Token" y su `QLabel` "&Token:" con `setBuddy`;
  - `QCheckBox` "&Remember the token for this drone", `objectName` `rememberCheck`, desmarcado;
  - `QDialogButtonBox` con Ok y Cancel. Ok desactivado mientras el campo esté vacío;
  - `QByteArray token() const` (UTF-8) y `bool remember() const`;
  - sin colores ni tamaños fijos: lo pintan los temas.
- `client/portswindow.h/.cpp`:
  - miembro `TokenPromptQueue tokenPrompts_;`;
  - en el constructor:
    - `connect(plm, &PortGroupList::authenticationRequired, &tokenPrompts_, &TokenPromptQueue::request);`
    - `connect(&tokenPrompts_, &TokenPromptQueue::promptNeeded, this, &PortsWindow::showTokenPrompt, Qt::QueuedConnection);` (en cola, para no anidar diálogos);
  - slot privado `void showTokenPrompt(quint32 portGroupId)`:
    1. Busca el índice. Si no existe, `tokenPrompts_.finished()` y vuelve.
    2. Toma `serverName()`, `serverPort()` y `serverFullName()` y muestra `TokenDialog` con `exec()`.
    3. Al volver, **busca el índice otra vez**, porque el port group puede haberse borrado con el diálogo abierto.
    4. Si se aceptó y el port group sigue: con `remember()`, `storeRpcToken`; sin él, `removeRpcToken`, para que no se reutilice un token recordado erróneo. Después, `connectWithToken(token)`.
    5. Al final, siempre, `tokenPrompts_.finished()`.
- Añadir los archivos nuevos a `client/CMakeLists.txt`.

### Documentación
- `README.md`, en la parte de drone/seguridad, una sección corta sobre el token:
  - la clave `[RpcServer] Token=...`: al menos 16 caracteres y, si lleva comas, entre comillas;
  - cómo generar uno aleatorio:
    - en Windows PowerShell 5.1: `$b = New-Object byte[] 16; [Security.Cryptography.RandomNumberGenerator]::Create().GetBytes($b); -join ($b | ForEach-Object { $_.ToString('x2') })`;
    - en Linux: `openssl rand -hex 16`;
  - que la GUI lo pide y puede recordarlo en sus ajustes en texto plano. Cita la línea real que escribe QSettings, sacada del test de ida y vuelta: el implementer la copia en su informe;
  - que **el token viaja en claro** y no cifra nada;
  - que un cliente externo (python-ostinato) debe enviar `auth_token` (campo 3 de `VersionInfo`).
- `docs/next/SECURITY_MODEL.md`:
  - la fila del listener de 7878 (`:26`) y la de permisos (`:45`) deben reflejar el token opcional, con citas `ruta:línea` reales;
  - corregir las dos citas obsoletas: `:27` (la puerta está en `rpc/rpcconn.cpp:332-339` o donde quede tras el cambio) y `:46` (el socket se crea en `rpc/pbrpcchannel.cpp:43`).

## Alcance permitido
- `common/protocol.proto`
- `rpc/rpctoken.h` (nuevo), `rpc/CMakeLists.txt`, `rpc/rpcconn.cpp`, `rpc/pbrpcchannel.cpp`
- `server/versioncheck.h` (nuevo), `server/myservice.h`, `server/myservice.cpp`, `server/settings.h`, `server/drone.cpp`, y `server/CMakeLists.txt` solo si hace falta para la cabecera
- `client/rpctokenstore.h`, `client/tokenpromptqueue.h/.cpp` y `client/tokendialog.h/.cpp` (nuevos); `client/portgroup.h/.cpp`, `client/portgrouplist.h/.cpp`, `client/portswindow.h/.cpp`, `client/CMakeLists.txt`
- `tests/tst_rpctoken.cpp` y `tests/tst_tokenprompt.cpp` (nuevos), `tests/tst_rpcserver.cpp`, `tests/CMakeLists.txt`
- `README.md`, `docs/next/SECURITY_MODEL.md`

## Fuera de alcance
- TLS, reto-respuesta, pausa tras fallos, registro de auditoría, segundo token, token automático del drone local y menú "Set/Forget token": son OST-021, OST-301/303 y OST-507.
- El formato de sesión (`common/fileformat.proto`): el token **no** se guarda en sesiones.
- `Updater` y cualquier otra cosa de drone o de la GUI.
- `CLAUDE.md`, el ADR y el plan: los actualiza Opus.

## Interfaces y compatibilidad
- **C++/Qt/API:** las de arriba. Archivos nuevos con la cabecera GPL del repo (como `client/themedlogo.h`), en LF y ASCII.
- **Protobuf:** los dos campos `optional` nuevos. Compatibles en el cable en los dos sentidos (ADR, "Consequences").
- **Sesiones y PCAP:** sin cambios.
- **Windows y Linux:** el mismo código. `QCryptographicHash` es Qt Core.
- **Compatibilidad hacia atrás:**
  - sin `RpcServer/Token`, drone y GUI funcionan como hoy;
  - única diferencia: una versión no válida cierra la conexión tras el error (mejora 1).

## Dependencias y licencia
- Ninguna nueva. Qt Core (`QCryptographicHash`) y protobuf (reflexión) ya se usan.

## Tests (primero, en rojo)
Hay que **mostrar el rojo real** antes de implementar: la salida del compilador o del test, con la línea del error. En OST-017 no se mostró el rojo por no compilar; aquí es obligatorio.

1. `tests/tst_rpctoken.cpp` (nuevo). `INCLUDES` `${PROJECT_SOURCE_DIR}/rpc` y `${PROJECT_SOURCE_DIR}/server`; `LIBS` `ostproto pbrpc Qt6::Core`. Casos:
   - `tokenMatches` (con datos):
     - iguales: `true`;
     - distintos con la misma longitud: `false`;
     - longitudes distintas: `false`;
     - vacío frente a no vacío: `false`;
     - los dos vacíos: `true`;
     - iguales con caracteres no ASCII (UTF-8): `true`.
   - `tokenFromSetting` (con datos):
     - `QVariant()` y `""` dan `true` con token vacío;
     - 15 caracteres da `false` y "too short";
     - 16 caracteres da `true` con el token en UTF-8;
     - `QStringList{"abcdefgh", "ijklmnop"}` da `false` y "comma".
   - `redactedDebugString`:
     - `VersionInfo` con `version "1.3"` y `auth_token "s3cret-token-0123"`: el texto no contiene "s3cret", contiene "<redacted>" y contiene "1.3";
     - el mensaje original sigue con su token;
     - un `VersionInfo` sin token y un mensaje sin ese campo (p. ej. `OstProto::PortId`) dan exactamente `DebugString()`.
   - `versionCheck` (con datos; `serverVersion "1.3.0"`):

     | token de drone | token enviado | versión del cliente | resultado | `result` | `auth_failed` | `notes` |
     |---|---|---|---|---|---|---|
     | — | — | `1.3.0` | Accepted | kCompatible | false | — |
     | — | `cualquier-cosa-123` | `1.3.0` | Accepted | kCompatible | false | — |
     | T | — | `1.3.0` | Refused | kIncompatible | true | `kRpcAuthFailedNote` |
     | T | otro de 16+ | `1.3.0` | Refused | kIncompatible | true | `kRpcAuthFailedNote` |
     | T | T | `1.3.0` | Accepted | kCompatible | false | — |
     | T | T | `0.9` | Refused | kIncompatible | false | "Drone needs controller version 1.3.x" |
     | — | — | `1` | Invalid | — | — | — |
     | T | — | `1` | Refused | kIncompatible | true | `kRpcAuthFailedNote` |

   - `sessionHasNoTokenField`: `OstProto::PortGroupContent::descriptor()->FindFieldByName("auth_token") == nullptr`.
2. `tests/tst_rpcserver.cpp` (ampliar). Un servicio de test `VersionCheckService : OstProto::OstService` con un token, cuyo `checkVersion` aplica `checkClientVersion` igual que `MyService`. El cliente es `PbRpcChannel` con `OstService::Stub`, como en `tst_pbrpcchannel`, contra `127.0.0.1:0`. Casos:
   - `authFailureClosesConnection`: sin token, el `done` recibe `kIncompatible` y `auth_failed`, y el canal se desconecta en menos de 2 s.
   - `rightTokenKeepsConnection`: `kCompatible`. Una segunda llamada (p. ej. `getPortIdList`, que el servicio vacío no implementa) recibe respuesta, así que pasó la puerta, y el canal sigue conectado.
   - `invalidVersionClosesConnection`: versión `"1"` da `controller->Failed()`, y el canal se desconecta en menos de 2 s (mejora 1).
3. `tests/tst_tokenprompt.cpp` (nuevo). `SOURCES` `client/tokenpromptqueue.*`, `client/tokendialog.*` y `client/rpctokenstore.h`; `INCLUDES` `client`; `LIBS` `Qt6::Widgets`; offscreen. Casos:
   - `firstRequestPromptsAtOnce`;
   - `secondRequestWaits`;
   - `duplicateRequestIgnored`, tanto el que está en curso como uno en cola;
   - `finishedPromptsNextInOrder`, en orden de llegada;
   - `finishedWhenEmptyGoesIdle`: después, una petición nueva pregunta en el acto;
   - `tokenStoreRoundTrip`, con QSettings INI en `QTemporaryDir`:
     - guardar y leer;
     - otro `host:port` da vacío;
     - guardar vacío borra la clave, y `removeRpcToken` también;
     - el test imprime con `qInfo` la línea del INI, para el README;
   - `tokenDialogDefaults`: echo `Password`, "Remember" desmarcado, Ok desactivado hasta que hay texto.
4. **Regresión:** `ctest --preset msvc-release` en verde (21 tests de antes y 2 nuevos), y en WSL `ctest --preset linux-release` en verde. Sin avisos nuevos en los archivos tocados.

## Criterios de aceptación
- [x] Rojo mostrado con la salida real antes de implementar. (En la ronda 1 solo hubo rojo de configuración de CMake; en la ronda 2 sí hubo rojo de compilación y de test. Ver Resultados.)
- [x] Pasan todos los casos de `tst_rpctoken`, de `tst_tokenprompt` y los nuevos de `tst_rpcserver`.
- [x] `ctest --preset msvc-release` y `ctest --preset linux-release` (WSL) en verde, con el número de tests.
- [x] Sin avisos de compilación nuevos en los archivos tocados (MSVC y GCC).
- [x] Ningún `DebugString()` de una petición sin pasar por `rpcRedactedDebugString` en `rpc/`.
- [x] Ningún archivo fuera del alcance. Archivos en LF y ASCII.
- [x] Comandos exactos y resultados reales en el informe, con la línea del INI que escribe QSettings.

## Prueba a mano (la hace Opus por UIA, sin tráfico, solo en loopback)
Instalación en `out/live-test/ost018`, drone con `-a 127.0.0.1` y la GUI con `-c` más una sesión generada:
1. Token de 15 caracteres en `drone.ini`: drone sale con 1 y escribe "RpcServer/Token is too short...".
2. Token válido, sin token en la GUI:
   - aparece el diálogo "Drone Token", no el aviso de versión;
   - drone escribe "Client 127.0.0.1:<port> refused at the version check: Authentication required...";
   - Cancel deja el port group desconectado y el log de la GUI lo dice.
3. Token correcto recordado en `ostinato.ini` (portable): conecta sin diálogo y llega la lista de puertos.
4. Token recordado erróneo: el diálogo aparece otra vez.
5. Sesión con dos port groups que piden token (dos drones, en 7878 y 7879): solo hay un diálogo abierto a la vez.
6. drone con `-d`: el log muestra `auth_token: "<redacted>"`, nunca el token.
7. drone sin token y GUI con un token recordado: conecta, porque drone ignora el campo.

## Riesgos y rollback
- **Un error en la comparación o en el orden token/versión** podría dejar pasar a un cliente sin token. Lo cubren las filas de `versionCheck` y los casos de `tst_rpcserver`.
- **Un `connectWithToken` con el canal aún cerrándose** podría reconectar dos veces o ninguna. Lo resuelve el diseño con `connectWhenDisconnected_`; Opus lo comprueba a mano.
- **Un valor INI con coma** daba un `QStringList`. Ahora el arranque falla con un mensaje claro.
- **Rollback:** `git revert` del commit de la tarea. El campo 3 queda libre otra vez; nada persistente depende de él, salvo la clave `RpcTokens` de los ajustes de la GUI, que se ignora.

## Resultados
**Implementer (Sonnet), ronda 1**
- **Desviación:** el rojo fue solo de configuración, porque los tests y `tests/CMakeLists.txt` se escribieron antes que los fuentes: `CMake Error ... Cannot find source file: .../client/tokenpromptqueue.h`. No hubo rojo de compilación de `rpctoken.h` ni de `auth_token`. En el primer build verde salió `error C2668: 'PbRpcController::SetFailed': llamada ambigua`, que corrigió.
- **Verde:**
  - `tst_rpctoken` `Totals: 26 passed, 0 failed`;
  - `tst_tokenprompt` `9 passed`;
  - `tst_rpcserver` `9 passed`;
  - `ctest` 23/23 en Windows y en WSL.
- **Línea del INI** que escribe QSettings: `[RpcTokens]` / `127.0.0.1%3A7878=0123456789abcdef`. QSettings escapa los dos puntos.
- **Desviaciones aceptadas:**
  - `ostprotogui` en las LIBS de `tst_rpctoken`, porque `PortGroupContent` está en `fileformat.proto`;
  - `INCLUDES rpc server` en `tst_rpcserver`;
  - `PortGroupList::indexOfPortGroup` pasa a público;
  - `isCompatCheckDone = !controller->Disconnect()` en `rpc/rpcconn.cpp`, como defensa en profundidad. No se puede mostrar en rojo: la comprobación del estado del socket (`rpc/rpcconn.cpp:303`) ya descarta los datos que llegan detrás de un rechazo.

**Revisión de Opus de la ronda 1: FAIL (menor)**, con tres correcciones:
- el `VersionCheckService` del test copiaba el `switch` de `MyService::checkVersion`, así que el código real quedaba sin probar;
- `rpcTokenSettingsKey` usaba `.arg()` encadenado: con una zone id IPv6 (`fe80::1%3`) el `%3` se sustituía por el puerto;
- el test usaba una dirección privada en vez de la dirección de documentación `192.0.2.10` (RFC 5737).

**Implementer, ronda 2**
- **Rojo:**
  - `tests\tst_rpcserver.cpp(57): error C3861: 'applyVersionCheck': no se encontró el identificador` y `tests\tst_rpctoken.cpp(246): error C2039`;
  - con el `.arg()` antiguo: `FAIL! : TestTokenPrompt::tokenStoreRoundTrip()`, `Actual (rpcTokenSettingsKey("fe80::1%3", 7878)): "RpcTokens/fe80::17878:7878"`, `Totals: 8 passed, 1 failed`.
- **Cambios:**
  - `applyVersionCheck()` en `server/versioncheck.h`, que usan `MyService::checkVersion` y el servicio del test;
  - la clave se forma por concatenación;
  - `192.0.2.10` en el test;
  - un caso de datos `applyVersionCheck` en `tst_rpctoken`, con Accepted ("ostinato" y "python-ostinato"), Refused e Invalid.
- **Verde:** `tst_rpctoken` 30 passed, `tst_tokenprompt` 9 y `tst_rpcserver` 9; `ctest` 23/23 en Windows y WSL.

**Revisión de Opus de la ronda 2: FAIL (solo documentación).** OST-018 había desplazado líneas en `server/drone.cpp`, `rpc/rpcconn.cpp`, `rpc/pbrpcchannel.cpp`, `client/portgroup.cpp` y `server/settings.h`, y unas 15 citas de `docs/next/SECURITY_MODEL.md` apuntaban a otra cosa: las filas 26 a 28, 55, 61, 85 y 86.

**Implementer, ronda 3**
- Corrigió esas citas.
- Con un script que compara cada cita con su línea de HEAD encontró una más: `client/portgroup.h:38` pasa a `:39`.
- Solo cambió `SECURITY_MODEL.md` (+10 / -10).

**Revisión de Opus**
- **Diff leído entero:**
  - 20 archivos modificados (+342 / -56) y 11 nuevos;
  - nada fuera del alcance;
  - `git diff --check` limpio;
  - sin datos personales.
- **Ejecutado por Opus:**
  - build `ninja: no work to do`;
  - `tst_rpctoken` `Totals: 30 passed, 0 failed`, `tst_tokenprompt` `9 passed`, `tst_rpcserver` `9 passed`. En el log del test salen `Client 127.0.0.1:<port> refused at the version check: Authentication required: the token is missing or wrong` y `... invalid version information`;
  - `ctest --preset msvc-release` 23/23;
  - en WSL, `ctest --preset linux-release` 23/23.
- **Citas de `SECURITY_MODEL.md`:** comprobadas una a una contra el código (texto de HEAD frente a la línea actual).
- **qt-cpp-review:**
  - el linter da DEP-10 (`QSignalSpy::count()`) y un ERR-1 falso: `f.open()` está dentro de `QVERIFY`;
  - `rpcToken_` se fija antes de `listen` y luego solo se lee;
  - `showTokenPrompt` busca otra vez el port group después de `exec()`;
  - la cola abre un solo diálogo cada vez y la conexión a `promptNeeded` es en cola;
  - el diálogo tiene texto plano y echo `Password`.
- **security-review:**
  - SHA-256 de los dos lados y comparación sin salida temprana;
  - el token se comprueba antes que la versión, y la respuesta es la misma con el token ausente o erróneo;
  - la conexión se cierra al rechazar, y también con una versión no válida (mejora 1);
  - ningún log de drone ni de la GUI imprime el token (`rpcRedactedDebugString` en las dos peticiones de `rpcconn` y las cuatro de `pbrpcchannel`);
  - el token no entra en las sesiones (`sessionHasNoTokenField`);
  - un token de menos de 16 caracteres o con coma hace fallar el arranque;
  - **límites conocidos (ADR-0003):** sin TLS el token viaja en claro, la GUI lo guarda en claro si se marca Remember, y no hay pausa tras los fallos (OST-507).

**Prueba a mano (Opus, por UIA; aprobada por el usuario: "Si, hazlo y luego los test")**
- **Montaje:**
  - instalación en `out/live-test/ost018`, fuera de git;
  - `drone.ini` con `PortList/Include` de solo loopback;
  - drone a mano con `-a 127.0.0.1`;
  - la GUI con `-c` y un `ostinato.ini` portable vacío;
  - sesiones generadas con un port group (`127.0.0.1:7878`) y con dos (7878 y 7879);
  - token de prueba aleatorio de 32 caracteres hexadecimales.
  - Tráfico: el RPC en `127.0.0.1` y, sin que se supiera entonces, la consulta de versión que drone hacía a upstream en cada arranque (HTTP a `update.ostinato.org`; en el log con `-d` del paso 6 salen `Updater: user-agent: ...` y `Updater: latest version = 2.1.0`). OST-019 la quita.
  - Toda la interacción fue por patrones de UIA (`ValuePattern`, `TogglePattern`, `InvokePattern`, `WindowPattern.Close`), sin entrada sintética.
- **1. Token de 15 caracteres:** drone escribe `RpcServer/Token is too short: use at least 16 characters`, sale con código 1 y no escucha.
- **2. Token válido, GUI sin token:**
  - drone escribe `Clients must send the token set in RpcServer/Token` y `Client 127.0.0.1:<port> refused at the version check: Authentication required: the token is missing or wrong`;
  - la GUI abre "Drone Token" y no el aviso de versión. El diálogo dice "The drone at 127.0.0.1 needs a token...", con Remember desmarcado y OK desactivado;
  - Cancel deja el port group con 0 puertos. El log de la GUI dice `Drone needs a token: the token sent is missing or wrong` y `PortGroup disconnected`;
  - dos minutos después sigue habiendo un solo rechazo y ninguna conexión: no reconecta.
- **3. Token recordado:**
  - el token escrito por `ValuePattern` sale enmascarado también por accesibilidad (`●●●…`);
  - con Remember y OK conecta y llega "Port 0: if0 (Adapter for loopback traffic capture)";
  - `ostinato.ini` guarda `[RpcTokens]` `127.0.0.1%3A7878=<el token>`;
  - al reabrir la GUI conecta sin diálogo y drone no registra ningún rechazo nuevo.
- **4. Token recordado erróneo:** el diálogo vuelve a salir, con Remember desmarcado. El token correcto sin Remember conecta, y la clave errónea y la sección `[RpcTokens]` desaparecen del INI.
- **5. Dos drones (7878 y 7879) con token:**
  - un solo diálogo abierto, el de "127.0.0.1";
  - tras Cancel sale el de "127.0.0.1:7879" (`serverFullName()` omite el puerto por defecto, como la lista de puertos);
  - con su token conecta. Al final el 7878 está desconectado y el 7879 conectado.
- **6. drone y GUI con `-d`** (`QT_FORCE_STDERR_LOGGING=1`):
  - los dos logs muestran `auth_token: "<redacted>"` en la petición con token;
  - la petición sin token no lleva el campo;
  - el token aparece 0 veces en los dos logs.
- **7. drone sin token y GUI con un token recordado:** drone no anuncia token y la GUI conecta sin diálogo.
- **Cierre:** ni drone ni la GUI siguen en marcha, y 7878 y 7879 no escuchan. Después, `ctest` sigue en 23/23 en Windows y en WSL.

## Aprobaciones
- ADR-0003: aprobado por el usuario el 2026-12-06 ("Si con las mejoras").
- Revisión de Opus: **PASS** (2026-12-06) tras la ronda 3, en código, tests, documentación y la prueba a mano.
- Aprobación del usuario: el ADR cubre el diseño. La prueba a mano solo debía generar RPC en 127.0.0.1; drone hizo además, en cada arranque, su consulta de versión a upstream, que quita OST-019.
