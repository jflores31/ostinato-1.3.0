# Brief de implementación — OST-021: token automático del drone local y menú del token

- **Plan:** Ostinato Next Plan Maestro, Tarea 21 (mejoras 3 y 5 de la sección "Pending improvements" del ADR-0003).
- **Riesgo (§34.7):** alto. Toca la autenticación del RPC y cambia el comportamiento por defecto del drone que arranca la GUI, que pasa a exigir un token.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `f2529b5`.

## Objetivo

1. **Token automático.** El drone que arranca la GUI exige siempre un token aleatorio, nuevo en cada arranque.
   - La GUI se lo pasa por una variable de entorno y lo envía ella misma: el usuario no configura nada.
   - Otro usuario de la misma máquina ya no puede controlar ese drone.
2. **Menú del token.** El menú del port group tiene "Set Port Group Token..." y "Forget Port Group Token", para cambiar u olvidar el token sin esperar al diálogo.

## Decisiones del usuario (2026-12-06, las cuatro recomendadas)

1. **drone.ini y token automático:** el drone de la GUI acepta los dos, el de `RpcServer/Token` y el automático, comparados en tiempo constante.
2. **Desactivarlo:** clave `LocalDrone/AutomaticToken=false` en la configuración de la GUI (`ostinato.ini` o el registro), documentada en el README. Preferencias no cambia.
3. **Set Token en un port group conectado:** no corta la conexión. El token nuevo se usa en la próxima conexión.
4. **Dos GUI a la vez:** la segunda no puede arrancar su drone y se conecta al de la primera, cuyo token no conoce, así que pide el token con el diálogo. Queda documentado como límite.

## Comportamiento actual (evidencia del scout, comprobada por Opus)

**Arranque del drone local** (`client/mainwindow.cpp:77-104`):
- La GUI arranca drone con `QProcess::start(serverApp, {"-a", "127.0.0.1"})` (`:103`).
- No fija `QProcessEnvironment`: el hijo hereda el entorno de la GUI.
- El log solo escribe la ruta (`:90`).

**Port group local y sesiones:**
- El port group local se crea en `client/mainwindow.cpp:188-191`, con los valores por defecto 127.0.0.1 y `DEFAULT_SERVER_PORT` = 7878 (`client/portgroup.h:39`, `:83-84`).
- `PortGroupList::addPortGroup` lo conecta al momento (`client/portgrouplist.cpp:113`).
- Abrir una sesión borra todos los port groups y los vuelve a crear (`client/portswindow.cpp:219-229`). Se pierde todo lo que cada `PortGroup` tenía en memoria.

**El token en la GUI:**
- `PortGroup::authToken_` (`client/portgroup.h:60`) se lee una sola vez, en el constructor, de los tokens recordados (`client/portgroup.cpp:63-64`). Se envía en `checkVersion` (`:191-192`).
- `connectWithToken(const QByteArray&)` (`:309-316`) cambia el token y conecta.
- `PortsWindow::showTokenPrompt` (`client/portswindow.cpp:672-702`) muestra `TokenDialog` (`client/tokendialog.*`). Con Remember guarda el token con `storeRpcToken`; sin Remember borra el recordado con `removeRpcToken`. Después llama a `connectWithToken`.
- Los tokens recordados están en `client/rpctokenstore.h`, bajo `RpcTokens/<host>:<port>`.

**Acciones del port group:**
- Son `actionNew/Delete/Connect/Disconnect_Port_Group` (`client/portswindow.ui:277-312`).
- Se añaden al menú contextual en `client/portswindow.cpp:69-72`, y también al menú File con `portActions()` (`client/mainwindow.cpp:124-125`).
- Se activan y desactivan en `updatePortViewActions` (`client/portswindow.cpp:471-542`).

**drone:**
- `Drone::init()` lee `RpcServer/Token` con `rpcTokenFromSetting` (`server/drone.cpp:75-88`) y llama a `service->setRpcToken(token)` (`:85`).
- `MyService` guarda un solo token, `rpcToken_` (`server/myservice.h:47`, `:206`), que usa en `server/myservice.cpp:803`. La comprobación es `checkClientVersion(const QByteArray &token, ...)` (`server/versioncheck.h:40-72`).
- drone lanza procesos hijos: `WinPcapPort::hasExclusiveControl` y `setExclusiveControl` ejecutan `bindconfig.exe` con `QProcess::execute` (`server/winpcapport.cpp:117`, `:142`). Esto puede ocurrir al enumerar los puertos, antes de `Drone::init()` (`server/drone.cpp:46`, `server/drone_main.cpp:126-129`).

## Comportamiento deseado

### drone

1. **Variable de entorno `OSTINATO_DRONE_TOKEN`.**
   - `main()` la lee y la borra del entorno del proceso nada más empezar: justo después de `appParams.parseCommandLine` y antes de `initTurbo()` y de `new Drone()`. Así ningún hijo (`bindconfig.exe`) la hereda.
   - Se valida igual que `RpcServer/Token`: vacía o ausente significa que no hay token; con menos de 16 caracteres drone no arranca.
2. **Tokens aceptados.** drone acepta cualquiera de los tokens configurados, el del INI y el del entorno. Si no hay ninguno, no pide autenticación, como hoy.
3. **Líneas en stderr.** Nunca muestran el token.
   - Si el del entorno no es válido: `OSTINATO_DRONE_TOKEN <problema>`, con el mismo formato que `RpcServer/Token %s`, y drone sale con 1.
   - Solo el del INI: `Clients must send the token set in RpcServer/Token` (sin cambios).
   - Solo el del entorno: `Clients must send the token given in OSTINATO_DRONE_TOKEN`.
   - Los dos: `Clients must send the token set in RpcServer/Token or the one given in OSTINATO_DRONE_TOKEN`.

### GUI

4. **Token automático.** Si la clave `LocalDrone/AutomaticToken` no es falsa (por defecto vale true), antes de `localServer_->start(...)` la GUI:
   - crea un token con `newRpcToken()`;
   - lo pone en el entorno del hijo con `QProcessEnvironment::systemEnvironment()`, `insert` y `setProcessEnvironment`. Nunca en el entorno de la propia GUI: nada de `qputenv`;
   - lo registra como token automático de `127.0.0.1:7878` en la memoria de tokens.

   Con `-c` (sin drone local) no hace nada de esto.
5. **Memoria de tokens de la ejecución** (`RpcTokenMemory`, en `client/rpctokenstore.h`).
   - Guarda, por `host:port`, el token automático y los tecleados (en el diálogo o con Set). No se escribe en ningún archivo.
   - Un port group envía el token tecleado en esta ejecución; si no hay, el automático; si tampoco, el recordado en la configuración.
   - Así, el port group local que se vuelve a crear al abrir una sesión sigue usando el automático, y un token tecleado sin Remember no se vuelve a pedir al abrir una sesión.
6. **PortGroup** pide el token a la memoria en cada conexión (`on_rpcChannel_connected`), en lugar de leerlo en el constructor.
7. **"Set Port Group Token..."** (sobre el port group seleccionado):
   - abre `TokenDialog` en modo Change, con Remember marcado si ya hay un token recordado para ese `host:port`;
   - con OK, el token pasa a la memoria como tecleado. Con Remember se guarda; sin Remember se borra el recordado, como en el diálogo de OST-018;
   - escribe en el log `Token set: the port group sends it from its next connection`;
   - **no conecta ni desconecta**.
8. **"Forget Port Group Token"** (sobre el port group seleccionado):
   - borra el token tecleado en esta ejecución y el recordado, y escribe en el log `Token forgotten`;
   - no conecta ni desconecta. En el port group local se vuelve a usar el automático;
   - solo está activa si hay algo que olvidar: un token tecleado o uno recordado. El automático no cuenta.
9. **El diálogo de siempre** (`showTokenPrompt`) además guarda el token como tecleado en la memoria antes de reconectar.
10. **Activación:**
    - las dos acciones nuevas, igual que Delete Port Group: activas con un port group seleccionado, inactivas con un puerto o sin selección;
    - Forget, además, según el punto 8;
    - el estado se recalcula tras Set, tras Forget y tras el diálogo.
11. **Ningún log ni mensaje muestra un token.**

## Alcance permitido

- `rpc/rpctoken.h`
- `server/versioncheck.h`, `server/myservice.h`, `server/myservice.cpp` (solo la llamada de `:803`), `server/drone.h`, `server/drone.cpp`, `server/drone_main.cpp`
- `client/rpctokenstore.h`, `client/settings.h`, `client/mainwindow.cpp`, `client/portgroup.h`, `client/portgroup.cpp`, `client/portswindow.h`, `client/portswindow.cpp`, `client/portswindow.ui`, `client/tokendialog.h`, `client/tokendialog.cpp`
- `tests/tst_rpctoken.cpp`, `tests/tst_tokenprompt.cpp`; `tests/tst_rpcserver.cpp` y `tests/CMakeLists.txt` solo si el cambio de interfaz lo obliga
- `README.md` (punto "Token (optional)"), `docs/next/SECURITY_MODEL.md` (filas `:26` y `:29`, y el texto de `:81`), `docs/next/ADR-0003-rpc-token.md` (decisión 7 y filas 3 y 5 de "Pending improvements")

## Fuera de alcance

- `common/protocol.proto`, `rpc/rpcconn.cpp`, `rpc/pbrpcchannel.*`, `client/tokenpromptqueue.*`, `client/main.cpp`.
- Iconos nuevos: las dos acciones van sin icono.
- El diálogo de Preferencias.
- Compartir el token entre dos GUI con un archivo.
- El almacén de claves del sistema y TLS (S3).
- La pausa tras un fallo (OST-507).
- Cualquier otra opción de drone. Tampoco se añade una opción `-t`: un token en la línea de órdenes se ve en la lista de procesos.

## Interfaces y compatibilidad

### C++/Qt

**`rpc/rpctoken.h`** (nuevo):
- `const char kRpcTokenEnvVar[] = "OSTINATO_DRONE_TOKEN";`
- `inline QByteArray newRpcToken()`: 32 bytes de `QRandomGenerator::system()` en hexadecimal en minúsculas, es decir, 64 caracteres.
- `inline QString takeRpcTokenEnvironment()`: devuelve `qEnvironmentVariable(kRpcTokenEnvVar)` y hace `qunsetenv(kRpcTokenEnvVar)`. Si no está definida, devuelve un `QString` vacío.
- `inline bool rpcTokenMatchesAny(const QList<QByteArray> &expected, const QByteArray &given)`: pasa `rpcTokenMatches` por **todas** las entradas no vacías, sin salir antes (`ok |= ...`). Con una lista vacía, o solo con entradas vacías, devuelve false.

**`server/versioncheck.h`:**
- Sobrecarga principal `checkClientVersion(const QList<QByteArray> &tokens, const QString &serverVersion, const OstProto::VersionInfo &request, OstProto::VersionCompatibility *reply)`.
- Exige token si hay al menos una entrada no vacía, y lo comprueba con `rpcTokenMatchesAny`. El resto no cambia: primero el token, la misma respuesta `auth_failed` y después la versión.
- La sobrecarga de un `QByteArray` se queda y llama a la nueva.

**drone:**
- `server/myservice.h` y `myservice.cpp`: `void setRpcTokens(const QList<QByteArray> &tokens)` y el miembro `QList<QByteArray> rpcTokens_` sustituyen a `setRpcToken` y `rpcToken_`.
- `server/drone.h` y `drone.cpp`: `bool Drone::init(const QString &environmentToken)`, que valida el token con `rpcTokenFromSetting(QVariant(environmentToken), ...)`.
- `server/drone_main.cpp`: `const QString environmentToken = takeRpcTokenEnvironment();` justo después de `appParams.parseCommandLine(...)`; después, `drone->init(environmentToken)`.

**`client/settings.h`:** `const QString kLocalDroneAutomaticTokenKey("LocalDrone/AutomaticToken");`, con valor por defecto `true`.

**`client/rpctokenstore.h`:**
```cpp
class RpcTokenMemory {
public:
    void setAutomatic(const QString &host, quint16 port, const QByteArray &token);
    void setEntered(const QString &host, quint16 port, const QByteArray &token); // vacío: lo borra
    void forgetEntered(const QString &host, quint16 port);
    bool hasEntered(const QString &host, quint16 port) const;
    // Tecleado, si no automático, si no el recordado en 'settings' (puede ser nullptr)
    QByteArray token(const QString &host, quint16 port, const QSettings *settings) const;
    // ¿Tiene "Forget" algo que olvidar? (tecleado o recordado; el automático no cuenta)
    bool canForget(const QString &host, quint16 port, const QSettings *settings) const;
private:
    QHash<QString, QByteArray> automatic_, entered_;   // clave: rpcTokenSettingsKey()
};
inline RpcTokenMemory &rpcTokenMemory() { static RpcTokenMemory m; return m; }
```

**`client/portgroup.h` y `portgroup.cpp`:**
- Desaparecen `authToken_` y su lectura en el constructor.
- `on_rpcChannel_connected` envía `rpcTokenMemory().token(serverName(), serverPort(), appSettings)` si no está vacío.
- `connectWithToken(const QByteArray&)` pasa a ser `void connectWithNewToken()`: la misma lógica de conexión, sin parámetro.

**`client/tokendialog.h` y `tokendialog.cpp`:**
- `enum class Purpose { Required, Change };`
- Constructor `TokenDialog(const QString &serverName, Purpose purpose, bool remember, QWidget *parent = nullptr)`. El de dos argumentos llama a este con `(Required, false)`.
- Texto en modo Change: `The token is sent to the drone at %1 from the next connection.` El título sigue siendo "Drone Token".

**`client/portswindow.ui` y `portswindow.cpp`:**
- Acciones `actionSet_Port_Group_Token` (`Set Port Group Token...`) y `actionForget_Port_Group_Token` (`Forget Port Group Token`).
- Van en el menú contextual detrás de Disconnect, y por tanto también en el menú File.
- Slots `on_actionSet_Port_Group_Token_triggered()` y `on_actionForget_Port_Group_Token_triggered()`, conectados por nombre como los demás.
- Tras `exec()` del diálogo de Set, el port group se busca de nuevo por id, como en `showTokenPrompt`: puede haberse borrado mientras el diálogo estaba abierto.

### Protocolo, sesiones y plataformas

- **Protobuf:** sin cambios.
- **Sesiones:** sin cambios; el token sigue sin escribirse en `.ossn`.
- **Windows:** `qunsetenv` también cambia el entorno Win32 del proceso, así que los hijos que lance `QProcess::execute` no lo heredan.
- **Linux:** igual. `/proc/<pid>/environ` solo lo puede leer el propio usuario.

### Compatibilidad hacia atrás

- Un drone sin la variable funciona como hoy.
- Una GUI nueva con un drone viejo funciona: el drone ignora el campo 3.
- Un cliente sin token contra el drone de una GUI nueva queda fuera. Las salidas son `LocalDrone/AutomaticToken=false`, o arrancar drone a mano y la GUI con `-c`.

## Dependencias y licencia

Ninguna nueva.

## Tests

### Unitarios: `tests/tst_rpctoken.cpp`

- **`newTokenIsRandomHex`:**
  - el token tiene 64 caracteres `[0-9a-f]`;
  - dos llamadas dan valores distintos;
  - `rpcTokenFromSetting` lo acepta y lo devuelve igual.
- **`takeTokenEnvironment`:**
  - con la variable puesta (`qputenv`), devuelve su texto y después `!qEnvironmentVariableIsSet(kRpcTokenEnvVar)`;
  - sin ella, devuelve un `QString` vacío.
- **`tokenMatchesAny`:** con una lista vacía, false; con `{"", ""}`, false; acierta con la primera entrada, con la segunda y con ninguna.
- **`versionCheckTwoTokens`** (con datos de tabla):
  - con `{ini, env}`, el token del INI y el del entorno dan Accepted;
  - con `{ini, env}`, uno erróneo y la ausencia de token dan Refused con `auth_failed`;
  - con `{}` y con `{"", ""}`, un cliente sin token da Accepted.

### Unitarios: `tests/tst_tokenprompt.cpp`

- **`tokenMemoryOrder`** (INI en `QTemporaryDir`):
  - solo hay recordado: se usa el recordado;
  - se añade el automático: gana el automático;
  - se añade uno tecleado: gana el tecleado;
  - tras `forgetEntered`: vuelve el automático;
  - otro puerto u otro host no se ven afectados (`localhost` no es `127.0.0.1`);
  - `setEntered` con un token vacío lo borra.
- **`tokenMemoryCanForget`:** sin nada, false; solo el automático, false; con uno recordado, true; solo uno tecleado, true.
- **`tokenDialogChangeMode`:**
  - con `Purpose::Change` y `remember = true`, Remember sale marcado, el título es "Drone Token" y la etiqueta contiene `from the next connection`;
  - OK está desactivado mientras el campo está vacío.

### Regresión y comandos

- Los 25 tests existentes siguen en verde, incluidos `tst_rpcserver` y `tst_rpctoken` sin cambios de lógica.
- Windows: `cmake --build --preset msvc-release` y `ctest --preset msvc-release`.
- Linux (WSL): `cmake --build --preset linux-release` y `ctest --preset linux-release`.

### Prueba en vivo (Opus, con aprobación del usuario)

**Condiciones:**
- Solo loopback.
- `bin/drone.ini` con `PortList` limitado al adaptador de loopback.
- Sin tráfico de paquetes: solo conexiones RPC en 127.0.0.1.
- La GUI se maneja por UIA.

**Pasos:**
1. La GUI normal (sin `-c`) se conecta sola a su drone sin pedir token, y en stderr aparece `Clients must send the token given in OSTINATO_DRONE_TOKEN`.
2. Arrancada con una sesión `.ossn` de `127.0.0.1:7878` como argumento, el port group se vuelve a crear y se conecta sin diálogo.
3. Una segunda GUI con `-c` y la misma sesión recibe el diálogo "Drone Token", que se cancela.
4. Se pone un `Token=` de prueba en `drone.ini`. En la segunda GUI, "Set Port Group Token..." con ese token y después Connect: se conecta, y la primera GUI sigue conectada con el automático. "Forget Port Group Token" se activa y se desactiva como se espera.
5. Con `LocalDrone/AutomaticToken=false` en `ostinato.ini`, drone no escribe la línea de los tokens.

**Al acabar:** no queda ningún proceso colgado y el puerto 7878 está libre.

## Criterios de aceptación

- [ ] El drone de la GUI exige el token automático, y el port group local se conecta sin diálogo, también tras abrir una sesión.
- [ ] `RpcServer/Token` y el token automático valen los dos a la vez.
- [ ] `LocalDrone/AutomaticToken=false` desactiva el token automático.
- [ ] La variable se borra del entorno de drone antes de que pueda lanzar un hijo, y la GUI nunca la pone en su propio entorno (`git grep qputenv client/` sin resultados nuevos).
- [ ] Set y Forget funcionan según los puntos 7 y 8, sin tocar la conexión.
- [ ] Ningún log muestra un token: se comprueba en la revisión del diff y, en vivo, en el log de la prueba.
- [ ] Los tests nuevos y los 25 existentes pasan en Windows y en WSL, sin avisos nuevos del compilador.
- [ ] README, `SECURITY_MODEL.md` y ADR-0003 están actualizados.
- [ ] No se modificó ningún archivo fuera del alcance.
- [ ] El informe trae los comandos de test exactos y sus resultados reales.

## Riesgos y rollback

- **Un cliente sin token (python-ostinato) deja de conectar al drone de la GUI.** Mitigación: `LocalDrone/AutomaticToken=false`, documentado.
- **Dos GUI a la vez:** la segunda pide un token que no conoce. Es un límite aceptado y documentado.
- **El token en el entorno lo pueden leer el mismo usuario y un administrador.** El objetivo es dejar fuera a los demás usuarios, no al propio.
- **El token viaja en claro por el loopback.** No cambia respecto a OST-018 (TLS llega en S3), y las capturas de drone ya excluyen el puerto del RPC (OST-020).
- **Rollback:** revertir el commit de OST-021. No cambia ningún formato de archivo ni el protocolo.

## Resultados

**Implementer (Sonnet), dos rondas:** la implementación y, tras el FAIL de la revisión, la corrección de sus tres puntos.
- **Rojo:** `cmake --build --preset msvc-release --target tst_rpctoken tst_tokenprompt` falló con `tst_tokenprompt.cpp(173): error C2065: 'RpcTokenMemory': identificador no declarado`, y `tst_rpctoken` tampoco compilaba sin `newRpcToken`, `rpcTokenMatchesAny` y las demás funciones nuevas.
- **Verde:** los tests nuevos y los 25 existentes, en Windows y en WSL.
- **Cambios:** los 22 archivos del alcance (532 líneas añadidas, 42 quitadas). Los logs de build quedaron en `out/`, fuera de git.

**Revisión de Opus: FAIL y después PASS**
- **FAIL, primera ronda, tres puntos:**
  1. el README daba la ruta del registro como `HKCU\Software\Ostinato`, y es `HKCU\Software\Ostinato\Ostinato` (organización y aplicación);
  2. en `docs/next/SECURITY_MODEL.md` faltaba actualizar la fila del drone local (`:29`), y había citas desplazadas por el propio cambio;
  3. `newRpcToken` escribía con un `reinterpret_cast` sobre el buffer de un `QByteArray`, lo que rompe el aliasing estricto. Ahora llena un `quint32[8]` con `fillRange` y lo convierte a hexadecimal.
- **PASS tras la corrección:**
  - diff leído entero: nada fuera del alcance, `git diff --check` limpio, LF, y sin datos personales (rutas de perfil, nombres, correos, MAC ni IP locales);
  - citas comprobadas contra el código;
  - `ctest --preset msvc-release` 25/25 y, en WSL, `ctest --preset linux-release` 25/25;
  - `tst_rpctoken`: 40 passed, incluidas las 7 filas de `versionCheckTwoTokens`; `tst_tokenprompt`: 12 passed, 0 skipped.
- **qt-cpp-review:** el linter sobre los 18 archivos C++ tocados no da nada en las líneas nuevas. Sus 14 avisos ya existían (DEP-4, TMO-1, API-5, DEP-7, DEP-10 y ERR-1, fuera de los rangos añadidos).
- **security-review:**
  - el token sale de `QRandomGenerator::system()` (32 bytes) y va a drone por el entorno del proceso hijo, no por la línea de órdenes, que se ve en la lista de procesos;
  - la GUI no lo pone en su propio entorno (`QProcess::setProcessEnvironment`, sin `qputenv`), y drone lo borra en `main()` antes de que pueda lanzar `bindconfig.exe`;
  - la comparación es en tiempo constante con todas las entradas;
  - ningún log lo muestra: se comprobó en vivo;
  - límite aceptado: con dos GUI, la segunda pide el token.
- **qt-ui-design:**
  - "Set Port Group Token..." y "Forget Port Group Token" van detrás de Disconnect, con el estilo de nombre del menú;
  - los puntos suspensivos marcan la acción que abre un diálogo;
  - Forget solo está activa cuando hay un token que olvidar.

**Prueba en vivo en loopback (2026-12-06)**
- **Montaje:**
  - instalación portable en `out/live-test/ost021`, con `bin/drone.ini` en `Include=Adapter for loopback traffic capture`;
  - sin tráfico de paquetes: solo conexiones RPC en 127.0.0.1;
  - Opus manejó las GUI por UI Automation (Select, Invoke, SetValue, Toggle y `WindowPattern.Close`), sin teclas ni clics.
- **Logs**, fuera de git: `out/live-test/gui-ost021-1.log` a `gui-ost021-7.log` (drone escribe en el stderr de la GUI que lo arranca).

1. **GUI normal:** el port group local se conecta sin diálogo. La GUI envía `auth_token: "<redacted>"` y drone escribe `Clients must send the token given in OSTINATO_DRONE_TOKEN`.
2. **Con una sesión `.ossn` de `127.0.0.1:7878`:** el port group se vuelve a crear y se conecta sin diálogo. En la primera pasada, el port group inicial aún no se había conectado al abrirse la sesión; se repitió sin sesión para el paso 1.
3. **Segunda GUI con `-c` y la sesión:**
   - recibe `auth_failed` y el diálogo "Drone Token" en modo Required ("The drone at 127.0.0.1 needs a token to accept this connection.", Remember desmarcado, OK desactivado);
   - se cancela.
4. **`Token=` de prueba en `drone.ini`, Set y Forget:**
   - drone escribe `Clients must send the token set in RpcServer/Token or the one given in OSTINATO_DRONE_TOKEN`, y la primera GUI sigue conectada con el automático;
   - **desviación del guion:**
     - "Set Port Group Token..." abre el diálogo "Drone Token", pero UIA no puede leerlo ni manejarlo;
     - Qt ejecuta la acción del menú dentro de la llamada `Invoke` de UIA, y mientras el modal está abierto el proceso no responde a UIA (9 s, solo aparece la ventana);
     - se cerró con `WindowPattern.Close`, que equivale a Cancelar;
     - el modo Change lo cubre `tokenDialogChangeMode`;
   - **Set**, con el diálogo Required, que abre la conexión y no bloquea UIA: token de prueba, Remember marcado y OK. La GUI se conecta ("Port Group 0: [127.0.0.1]:7878 (1)"), y Set y Forget quedan activas. `ostinato.ini` guarda `[RpcTokens]` con un valor de 32 caracteres;
   - **reinicio:** se conecta sin diálogo con el token recordado;
   - **Forget:** el log escribe "Token forgotten", Forget pasa a inactiva, `[RpcTokens]` desaparece del INI y la conexión sigue abierta (Disconnect activa).
5. **`[LocalDrone] AutomaticToken=false` en `ostinato.ini`, sin `Token=` en `drone.ini`:**
   - drone no escribe ninguna línea de token y escucha solo en `127.0.0.1:7878`;
   - la GUI envía `VersionInfo` sin `auth_token`, recibe `kCompatible` y se conecta sin diálogo.
- **Ningún log** (`gui-ost021-*.log` y `.out`) contiene el token de prueba ni un hexadecimal de 64 caracteres.
- **Cierre:**
  - las GUI salieron con `WindowPattern.Close`, y la que arranca drone lo paró al salir;
  - no quedó ningún proceso y el puerto 7878 quedó libre;
  - `drone.ini` volvió a tener solo `PortList`, y `ostinato.ini` quedó sin token ni `[LocalDrone]`.
- **Hallazgo, de upstream (no lo introduce OST-021):**
  - tras un `auth_failed`, Connect y Disconnect quedan las dos desactivadas;
  - causa: `PortGroup::state()` devuelve `QAbstractSocket::SocketState(-1)` cuando `compat == kIncompatible` (`client/portgroup.h:121-124`), y `updatePortViewActions` cae en `default` sin tocarlas (`client/portswindow.cpp:521-526`);
  - consecuencia: después de cancelar el diálogo, un token fijado con Set no se puede usar hasta reiniciar la GUI o volver a crear el port group;
  - se propone al usuario como corrección aparte.

## Aprobaciones

- Revisión de Opus: **PASS** (2026-12-06).
- Aprobación del usuario: **aprobada** (2026-12-06), con la prueba en vivo en loopback incluida. Respuesta: "Sí, brief y prueba (Recomendado)". Sin dependencias, descargas, `sudo`, push ni release.
