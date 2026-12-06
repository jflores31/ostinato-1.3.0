# Brief de implementación — OST-021b: Connect tras una conexión rechazada y refresco de las acciones

- **Plan:** Ostinato Next Plan Maestro, punto D22 de "Mejoras pendientes" (hallazgo de la prueba en vivo de OST-021).
- **Riesgo (§34.7):** bajo. Solo cambia qué acciones del port group están activas en la GUI; no toca el protocolo, drone ni ningún formato de archivo.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `a4b3279`.

## Objetivo

1. **Connect tras un rechazo.** Cuando drone rechaza la conexión (token ausente o erróneo, o versión incompatible) y la cierra, "Connect Port Group" debe quedar activa, para que el usuario pueda volver a conectar, por ejemplo tras "Set Port Group Token...".
2. **Refresco de las acciones.** Cuando cambia el estado del port group o del puerto seleccionado (se conecta, se desconecta, lo rechaza drone, cambia el control exclusivo), las acciones deben actualizarse sin tener que volver a seleccionarlo.

## Comportamiento actual (evidencia del scout, comprobada por Opus)

- **`PortGroup::state()`** (`client/portgroup.h:121-125`) devuelve `QAbstractSocket::SocketState(-1)` si `compat == kIncompatible`; si no, `rpcChannel->state()`.
  - Lo usan el icono de estado (`client/portmodel.cpp:118-138`: con -1 cae en `default` y muestra `bullet_error.png`), `updatePortViewActions` (`client/portswindow.cpp:503`) y las guardas `state() != ConnectedState` de `client/portgroup.cpp` (`:413`, `:590`, `:915`, `:1599`… `:2099`), para las que -1 es "no conectado".
- **`updatePortViewActions`** (`client/portswindow.cpp:474-545`): con un port group seleccionado, el `switch` sobre `state()` activa Connect con Unconnected/Closing (`:505-510`) y Disconnect con HostLookup/Connecting/Connected (`:512-518`). Con -1 cae en `default` (`:521-526`, "unexpected state") y **no toca ninguna de las dos**: se quedan como estuvieran, a menudo las dos desactivadas.
- **Rechazo:** drone cierra la conexión tras un `Refused`, con `auth_failed` y con versión distinta (`server/versioncheck.h:51-58`, `:74-77`, `:99-101`). En la GUI, las dos ramas fijan `compat = kIncompatible` y `reconnect = false` (`client/portgroup.cpp:222-223`, `:234-235`) y emiten `portGroupDataChanged` (`:224`, `:236`); al cerrarse el socket, `on_rpcChannel_disconnected` lo emite otra vez (`:281`).
- **Volver a conectar ya funciona:** `connectToHost()` pone `reconnect = true` y `compat = kUnknown` (`client/portgroup.h:86-95`), y `on_actionConnect_Port_Group_triggered` lo llama (`client/portswindow.cpp:671-680`). Solo falta que la acción esté activa.
- **El refresco no funciona** (`client/portswindow.cpp:397-430`):
  - `when_portModel_dataChanged` recibe índices del modelo fuente (`plm->getPortModel()`, conexión de `:109-112`; `PortModel::when_portGroupDataChanged` emite `dataChanged(index, index)` en `client/portmodel.cpp:338-352`);
  - los compara (`:420-423`) con `tvPortList->currentIndex()`, que es un índice del proxy: `proxyPortModel` se crea siempre (`:50`) y la vista usa el proxy (`:102-104`);
  - dos índices de modelos distintos nunca son iguales, y con una sola fila (`topLeft == bottomRight`) la condición exige `topLeft < current` y `current < topLeft` a la vez: nunca se cumple. Por eso las acciones solo se actualizan con `currentChanged` (`:128-130`, `:344-355`) o con un reset del modelo (`:432-435`).
  - **Corrección de Opus tras la revisión:** cada vez que cambia la lista de puertos (al conectarse, al llegar los puertos, y en todo `on_rpcChannel_disconnected`, `client/portgroup.cpp:274-280`), `PortModel` se reinicia (`client/portmodel.cpp:380-384`), la vista pierde la selección y las acciones quedan desactivadas, que es lo correcto sin nada seleccionado. Eso explica lo que se vio en la prueba en vivo de OST-021 tras conectarse, no la comparación muerta. El refresco de este brief sirve para los cambios sin reset: HostLookup, Connecting y Connected con el port group seleccionado, un drone que no cierre tras un rechazo, y los cambios de un puerto (`portDataChanged`, `client/port.cpp:564`).
- **Dónde están las acciones:** `client/portswindow.ui:295-308`; menú contextual de la lista (`client/portswindow.cpp:72-73`) y, a través de las acciones de la ventana (`:82`), el menú File. Nadie más las activa o desactiva.

## Comportamiento deseado

1. **Connect y Disconnect se deciden por el estado del socket**, no por `PortGroup::state()`:
   - Unconnected o Closing: Connect activa, Disconnect inactiva (como hoy);
   - HostLookup, Connecting o Connected: Connect inactiva, Disconnect activa (como hoy). Así, un drone antiguo que no cierre tras un rechazo deja Disconnect activa, y no se intenta conectar un socket que sigue abierto;
   - Bound, Listening o un valor fuera del enum (un socket de cliente no los tiene): las dos inactivas, explícitamente, en lugar de dejarlas como estaban.
2. **El icono de estado no cambia:** sigue con `PortGroup::state()`, así que un port group rechazado muestra `bullet_error.png` hasta la próxima conexión.
3. **Refresco:** cuando el modelo fuente emite `dataChanged` y el índice actual (pasado al modelo fuente) cae dentro del rango, se llama a `updatePortViewActions(tvPortList->currentIndex())`.
   - Solo las acciones: no se vuelve a llamar a `when_portView_currentChanged`, que reasignaría el port, los streams y los devices de los widgets de detalle en cada cambio de datos (con el proxy, esa llamada nunca se ejecutó, y activarla ahora queda fuera de alcance).
   - `updatePortViewActions` ya llama a `updateTokenActions` (`:544`), así que Set y Forget también se refrescan.
4. Desaparecen el bloque `#if 0` de `:416-419` y la comparación muerta de `:420-429`, sustituidos por la comprobación correcta.

## Alcance permitido

- `client/portviewactions.h` (nuevo): helpers puros, inline, con la cabecera GPL del repo.
- `client/portgroup.h`: el accesor `socketState()`.
- `client/portswindow.cpp`: `updatePortViewActions` y `when_portModel_dataChanged`.
- `tests/tst_portviewactions.cpp` (nuevo) y su `ost_add_test` en `tests/CMakeLists.txt`.
- `CMakeLists.txt` de `client/` solo si el header nuevo tiene que figurar en la lista de fuentes (comprobar cómo están listados los otros headers inline, como `client/rpctokenstore.h`).
- Este brief no lo toca el implementer.

## Fuera de alcance

- `PortGroup::state()` y sus llamadores (icono y guardas de `client/portgroup.cpp`).
- Reconexión automática tras un rechazo (`reconnect = false` se queda: no se reintenta con un token que drone ya rechazó).
- Llamar a `when_portView_currentChanged` desde `dataChanged` (ver punto 3).
- drone, el protocolo, `rpc/`, la documentación de usuario (README) y `docs/next/`.

## Interfaces y compatibilidad

`client/portviewactions.h` (guarda `_PORT_VIEW_ACTIONS_H`, como `server/versioncheck.h`):

```cpp
// Connect and Disconnect of a port group
struct PortGroupConnectActions {
    bool connect;
    bool disconnect;
};

// From the state of the port group's socket (PortGroup::socketState(), not
// PortGroup::state(), which hides it behind -1 once drone refused the
// connection)
PortGroupConnectActions portGroupConnectActions(QAbstractSocket::SocketState socketState);

// True if 'index' is valid, belongs to the same model as 'topLeft', has the
// same parent and lies within the rows and columns of topLeft..bottomRight
bool indexWithinRange(const QModelIndex &index, const QModelIndex &topLeft,
                      const QModelIndex &bottomRight);
```

- Las dos funciones `inline`. En `portGroupConnectActions`, un `switch` con todos los enumeradores de `QAbstractSocket::SocketState` y sin `default:` (para que el compilador avise si falta uno), con un `return {false, false};` después del `switch` para los valores fuera del enum.
- `client/portgroup.h`: `QAbstractSocket::SocketState socketState() const { return rpcChannel->state(); }`, con un comentario que diga en qué se diferencia de `state()`.
- `updatePortViewActions`, rama de port group: sustituir el `switch` de `:503-527` por la llamada al helper con `plm->portGroup(current).socketState()` y los dos `setEnabled`.
- `when_portModel_dataChanged`: mantener la validación inicial y la expansión del grupo (`:404-414`); después, pasar `tvPortList->currentIndex()` al modelo fuente con `proxyPortModel->mapToSource()` (si hay proxy) y, si `indexWithinRange(...)`, llamar a `updatePortViewActions(tvPortList->currentIndex())`. `updatePortViewActions` espera el índice de la vista, porque lo pasa al modelo fuente ella misma (`:478-479`).
- Sin cambios de protocolo, de settings ni de formatos.

## Dependencias y licencia

Ninguna nueva. El test enlaza `Qt6::Network` (por `QAbstractSocket`) y `Qt6::Gui` (por `QStandardItemModel`), módulos que ya usa el proyecto.

## Tests

### Unitarios: `tests/tst_portviewactions.cpp` (nuevo)

Con el estilo de `tests/tst_portlistfilter.cpp` (cabecera GPL, clase `TestPortViewActions`, `_data` con `QTest::addColumn`). En `tests/CMakeLists.txt`: `ost_add_test(tst_portviewactions INCLUDES ${PROJECT_SOURCE_DIR}/client LIBS Qt6::Network Qt6::Gui)`, con su comentario de una línea como los demás.

- **`connectActions`** (con datos de tabla), las 7 filas del enum y una fuera de él:
  - Unconnected → connect true, disconnect false;
  - Closing → true, false;
  - HostLookup → false, true;
  - Connecting → false, true;
  - Connected → false, true;
  - Bound → false, false;
  - Listening → false, false;
  - `QAbstractSocket::SocketState(-1)` → false, false.
- **`indexWithinRange`**, con un `QStandardItemModel` de 3 filas en la raíz y 2 hijos bajo la fila 1:
  - el mismo índice como rango de una fila → true;
  - la fila 1 dentro de 0..2 → true;
  - la fila 2 con el rango 0..1 → false;
  - un hijo frente a un rango de filas de la raíz → false (padre distinto);
  - un índice inválido → false;
  - el índice de la misma fila en un `QSortFilterProxyModel` sobre ese modelo, frente al rango del modelo fuente → false (modelo distinto: es justo el fallo que se corrige);
  - el mismo caso pasando el índice del proxy por `mapToSource()` → true.

### Regresión y comandos

- Los 25 tests existentes siguen en verde; con el nuevo, 26.
- Windows: `cmake --build --preset msvc-release` y `ctest --preset msvc-release`.
- Linux (WSL): `cmake --build --preset linux-release` y `ctest --preset linux-release`.
- Sin avisos nuevos del compilador en los archivos tocados.

### Prueba en vivo (la hace Opus; aprobada: "Sí, en loopback (Recomendado)")

Solo loopback, `PortList` limitado al adaptador de loopback, drone en 127.0.0.1, sin tráfico de paquetes, la GUI por UIA.

1. GUI1 normal (con su drone y el token automático) y `Token=` de prueba en `drone.ini`.
2. GUI2 con `-c` y la sesión de `127.0.0.1:7878`: recibe el rechazo y el diálogo Required; se cancela.
3. Con el port group seleccionado, en el menú File: Connect activa, Disconnect inactiva (antes, las dos inactivas).
4. Connect: drone vuelve a rechazar y sale otra vez el diálogo Required; con el token de prueba y OK, se conecta.
5. Al llegar los puertos el modelo se reinicia y se pierde la selección (ver "Comportamiento actual"); se vuelve a seleccionar el port group: Connect inactiva y Disconnect activa.
6. Disconnect, y de nuevo se selecciona el port group: Connect activa y Disconnect inactiva.

El refresco por `dataChanged` no se puede ver en loopback: el paso por Connecting dura milisegundos, y cada conexión o desconexión reinicia el modelo. Lo cubre `indexWithinRange` (el caso del proxy).

**Al acabar:** ningún proceso colgado, el puerto 7878 libre y `drone.ini` solo con `PortList`.

## Criterios de aceptación

- [ ] Tras un rechazo de drone, Connect queda activa y Disconnect inactiva, y el port group conserva el icono de error.
- [ ] Las acciones se refrescan cuando cambian los datos del port group o del puerto seleccionado sin reiniciar el modelo, sin volver a seleccionarlo.
- [ ] Con el socket abierto, Connect nunca está activa.
- [ ] El test nuevo y los 25 existentes pasan en Windows y en WSL, sin avisos nuevos.
- [ ] No se modificó ningún archivo fuera del alcance.
- [ ] El informe trae los comandos exactos, la salida roja antes de implementar y la verde después.

## Riesgos y rollback

- **Refrescar las acciones en cada `dataChanged` del índice actual:** `updatePortViewActions` es barata (habilita acciones y consulta `rpcTokenMemory()`, que lee `QSettings`); los cambios de datos de un port group o un puerto no son por paquete.
- **Connect activa en Closing**, como upstream: si se pulsa mientras el socket se cierra, `QAbstractSocket::connectToHost` avisa y no hace nada; no cambia respecto a hoy.
- **Rollback:** revertir el commit de OST-021b.

## Resultados

**Implementer (Sonnet), una ronda:**
- **Rojo:** con el test y su `ost_add_test`, y sin el header, la compilación falló con `tst_portviewactions.cpp(21): fatal error C1083: No se puede abrir el archivo incluir: 'portviewactions.h': No such file or directory`.
- **Verde:** `tst_portviewactions` 11 passed (8 filas de `connectActions`, `indexWithinRange`, más `initTestCase` y `cleanupTestCase`); `ctest --preset msvc-release` 26/26 y, en WSL, `ctest --preset linux-release` 26/26.
- **Cambios:** los 5 archivos del alcance: `client/portviewactions.h` y `tests/tst_portviewactions.cpp` nuevos; `client/portgroup.h`, `client/portswindow.cpp` y `tests/CMakeLists.txt` con 29 líneas añadidas y 39 quitadas. `client/CMakeLists.txt` no hizo falta, porque los headers inline no figuran en la lista de fuentes.

**Revisión de Opus: PASS**
- Diff leído entero:
  - nada fuera del alcance, `git diff --check` limpio, LF y sin datos personales;
  - el `#if 0` y la comparación muerta desaparecen, sustituidos por `mapToSource()` e `indexWithinRange()`;
  - `PortGroup::state()` y sus llamadores no cambian, así que el icono de error se conserva.
- Ejecutado por Opus: `tst_portviewactions` 11 passed y `ctest --preset msvc-release` 26/26. En WSL, `ctest --preset linux-release` 26/26.
- **Fila -1:** convertir -1 a `QAbstractSocket::SocketState` está fuera del rango de valores del enum, así que en rigor es comportamiento indefinido. Se comprobó con `linux-asan` (GCC con UBSan y `UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1`): pasa sin aviso. Se acepta como nit, porque es justo el valor que devuelve `PortGroup::state()` en upstream.
- **qt-cpp-review:** el linter no da nada en las líneas nuevas; su único aviso en los archivos tocados ya existía (`client/portgroup.h:190`).
- **Interfaz:** sin cambios visibles salvo qué acciones están activas: Connect y Disconnect se excluyen mutuamente con el socket abierto o cerrado, y las dos quedan inactivas en un estado que un cliente no tiene.
- **Corrección del brief por Opus:** la primera versión atribuía a la comparación muerta que las acciones no se actualizaran tras conectarse. La causa real es el reinicio de `PortModel`; se corrigió el brief ("Comportamiento actual") y los pasos 5 y 6 de la prueba en vivo antes de ejecutarla.

**Prueba en vivo en loopback (2026-12-06)**
- **Montaje:**
  - instalación portable en `out/live-test/ost021b`, con `bin/drone.ini` en `Include=Adapter for loopback traffic capture` y `Token=` de prueba;
  - sin tráfico de paquetes: solo conexiones RPC en 127.0.0.1;
  - Opus manejó las GUI por UI Automation (Select, Invoke y SetValue), sin teclas ni clics.
- **Logs**, fuera de git: `out/live-test/gui-ost021b-1.log` y `gui-ost021b-2.log`.

1. **GUI1:** se conecta con el token automático; drone escribe `Clients must send the token set in RpcServer/Token or the one given in OSTINATO_DRONE_TOKEN`.
2. **GUI2 con `-c` y la sesión:** recibe el rechazo (10:55:07) y el diálogo Required; se cancela. No hay ningún "Reconnect attempt".
3. **Con el port group seleccionado:** Connect activa y Disconnect inactiva. Antes de la corrección, las dos inactivas. **PASS.**
4. **Connect:** drone vuelve a rechazar (10:55:40) y sale otra vez el diálogo Required; con el token de prueba y OK, se conecta (10:55:56) y el port group pasa a "(1)". **PASS.**
5. **Tras el reinicio del modelo,** se vuelve a seleccionar el port group: Connect inactiva; Disconnect, Set y Forget activas. **PASS.**
6. **Disconnect** (10:56:44) y se vuelve a seleccionar el port group: Connect activa y Disconnect inactiva. **PASS.**
- **Particularidad de UIA:** tras un reinicio del modelo, el primer `Select` solo marca la fila. Para que pase a ser la actual hay que repetirlo, o seleccionar otra fila y volver.
- **Ningún log** (`gui-ost021b-*.log` y `.out`) contiene el token de prueba ni un hexadecimal de 64 caracteres.
- **Cierre:**
  - las dos GUI salieron con `WindowPattern.Close`, y la que arranca drone lo paró al salir;
  - no quedó ningún proceso y el puerto 7878 quedó libre;
  - `drone.ini` volvió a tener solo `PortList`.

## Aprobaciones

- Revisión de Opus: **PASS** (2026-12-06).
- Aprobación del usuario: la corrección, "Sí, corrígelo aquí"; la prueba en vivo en loopback, "Sí, en loopback (Recomendado)" (2026-12-06). Sin dependencias, descargas, `sudo`, push ni release.
