# Brief de implementación — OST-500b: fallos conocidos de la GUI y de los tests

- **Plan:** `docs/superpowers/plans/2026-12-24-ostinato-next-fase4-api-seguridad-protocolos-gui.md`, tarea OST-500b
- **Riesgo (§34.7):** medio — lo que contesta un drone y el arranque de TLS en la GUI; el resto es un tema y tests
- **Worktree:** `.claude/worktrees/next-fase4-dd22ba`, rama `JeshuF/next-fase4-dd22ba`, base: el commit de OST-500a

## Objetivo
1. Un drone que contesta con puertos que no existen no tumba la GUI.
2. Un drone que acepta la conexión y calla durante el saludo TLS no la deja «conectando» para siempre.
3. Los títulos de las estadísticas de stream se leen enteros en los seis temas.
4. Dos tests dejan de depender del reloj y de la pantalla del equipo.

## Comportamiento actual (evidencia)
- **Id de puerto usado como índice**, sin comprobar, con un id que llega de la red: `client/portgroup.cpp:694` (`processPortConfigList`), `:1360` (`processUpdatedPortConfig`, que además emite el id como índice) y `:2351` (`processPortStatsList`). Los puertos se guardan en el orden de la respuesta (`:592-604`). Con el drone de siempre coinciden; nada lo asegura. `tests/fakedrone.h` da los ids 1 y 2.
- **Tipo equivocado:** `processModifyDeviceGroupAck()` (`:1005`) trata la petición como `DeviceGroupIdList`, y es `DeviceGroupConfigList`. Solo se lee al haber un error, y OST-500a añade errores ahí.
- **Saludo TLS sin plazo** (`rpc/pbrpcchannel.cpp`): `callTimer_` solo mide llamadas. Con TLS, `on_mpSocket_connected()` no avisa a nadie, y si `encrypted()` no llega no hay error ni desconexión. `kRpcTlsHandshakeTimeoutMs` (`rpc/rpctls.h:63`, 10 s) solo la usa drone.
- **Cabeceras de `QTableView#streamStats`:** `resizeColumnsToContents()` (`client/streamstatswindow.cpp:52, 71`) y, en los temas material, `text-transform: uppercase` en `QHeaderView::section` (`client/themes/material-dark.qss:1199-1209`, igual en `-light`). La causa del recorte es una sospecha: el test la confirma o la descarta.
- **`nestedScriptCallKeepsOneDeadline`, fila `passes`** (`tests/tst_userscript.cpp:918-967`): el script gasta 600 ms con `Date.now()` de un límite de 1000 ms. Con el equipo cargado, o si el reloj salta atrás, pasa del límite.
- **Pantalla:** `ost_add_test()` (`tests/CMakeLists.txt:4-15`) solo cambia `PATH`. Un test que necesita pantalla pasa en WSL y falla en la CI (Fase 1 y `25052c1`).

## Comportamiento deseado
1. **`int PortGroup::portIndexById(uint id) const`**: posición en `mPorts` del puerto con ese id, o -1. La usan los tres sitios; `processUpdatedPortConfig()` emite `portGroupDataChanged()` con la **posición**. Un id desconocido se salta. Se anota un aviso por respuesta en configuración; en estadísticas, que llegan cada segundo, **uno por conexión**. `processModifyDeviceGroupAck()` usa el tipo correcto.
2. **Plazo del saludo** (`rpc/pbrpcchannel.{h,cpp}`):
   - Un `QTimer` de un solo disparo que arranca en `on_mpSocket_connected()` cuando hay TLS y se para en `on_mpSocket_encrypted()` y `on_mpSocket_disconnected()`. `kRpcTlsHandshakeTimeoutMs` por defecto y `void setTlsHandshakeTimeout(int ms)` para los tests, como en `RpcServer`.
   - La espera de la conexión TCP sigue como hoy, con o sin TLS.
   - Al vencer: `error(QAbstractSocket::SslHandshakeFailedError)` y después `mpSocket->abort()`, que da `disconnected()`. `errorString()` devuelve en ese caso `the TLS handshake did not end in 10 s` (los segundos, de lo configurado), y vuelve al texto del socket en el siguiente `establish()`. Así `PortGroup` escribe el mensaje que ya tiene y reconecta como siempre, sin tocarlo. Nunca `connected()` y nunca en texto claro.
   - Un slot de `error()` puede llamar a `tearDown()` o a `establish()`: después de emitir solo se aborta si sigue siendo el mismo intento.
   - Mientras el usuario decide sobre un certificado no hay conexión abierta: no le afecta.
3. **Cabeceras:** si el test ve texto cortado, lo que menos código pida: `QTableView#streamStats QHeaderView::section:horizontal { text-transform: none; }` en el bloque «Ostinato overrides» del final de los dos temas material (nunca en el medio: son archivos generados). Si el corte no viene de las mayúsculas, o lo tienen otros temas, parar y decirlo.
4. **`passes`** no espera: los 600 ms solo hacen falta en la fila `hangs`. El comentario del test se ajusta.
5. **`ost_add_test()`** añade `DISPLAY=unset:` y `WAYLAND_DISPLAY=unset:` a `ENVIRONMENT_MODIFICATION`, en una lista con el `PATH` de hoy. En Windows no cambia nada.

## Alcance permitido
`client/portgroup.{h,cpp}`, `rpc/pbrpcchannel.{h,cpp}`, `client/themes/material-dark.qss`, `client/themes/material-light.qss`, `tests/CMakeLists.txt`, `tests/fakedrone.h`, `tests/{tst_pbrpcchannel,tst_rpctls,tst_thememanager,tst_userscript}.cpp` y `tests/tst_portgroup.cpp` (nuevo).

## Fuera de alcance
- `docs/`, `README.md`, `CLAUDE.md` y `.claude/`: los escribe Opus.
- Los demás usos de `portIndex` en `PortGroup`, el orden de `mPorts` y `Port`. El plazo de la conexión TCP. Los otros cuatro temas y las demás tablas.

## Interfaces y compatibilidad
Sin cambios en protobuf, sesiones ni ajustes. Con un drone normal, la GUI hace lo mismo. Un drone cuyo saludo TLS tarda más de 10 s deja de poder conectarse: drone ya corta a los 10 s por su lado.

## Tests (escritos y vistos fallar antes)
- `tst_portgroup` (nuevo): un `PortGroup` de verdad contra `FakeDrone`, con lo que ya enlaza `tst_portcapture` (`tests/CMakeLists.txt:293-312`) y los `extern` de `client/` que haga falta definir. `FakeDrone` gana un mando para añadir ids de más a las respuestas.
  - `portsAreFoundById`: ids 1 y 2; cada puerto tiene su nombre y sus estadísticas (hoy, acceso fuera de rango).
  - `unknownPortIdIgnored_data`: en configuración, configuración actualizada (por notificación) y estadísticas, con un id 7 y otro 4 294 967 295; los puertos buenos se actualizan, y hay un solo aviso.
  - `updatedConfigSignalsTheIndex`: `portGroupDataChanged` con la posición, no con el id.
- `tst_pbrpcchannel` o `tst_rpctls`:
  - `stalledHandshakeTimesOut`: un `QTcpServer` que acepta y calla, plazo de 200 ms: un `error(SslHandshakeFailedError)` y un `disconnected`, ningún `connected`, el texto con el plazo, y otro `establish()` contra un drone bueno conecta.
  - `endedHandshakeStopsTheTimer`: con plazo de 1 s, un saludo bueno sigue conectado a los 1,5 s.
  - `reconnectFromTheErrorSlotIsKept`: un `establish()` a otro servidor desde el slot de `error()` no lo tira el `abort()` del intento viejo.
- `tst_thememanager`, `streamStatsHeadersFit_data` (seis temas): una `QTableView` llamada `streamStats` con los títulos reales (`Port 0-0\n` y los de `client/streamstatsmodel.*`) y `resizeColumnsToContents()`. Se mide lo **pintado**: cada sección a su ancho y otra vez con 200 px de más; si el ancho de la tinta crece, el texto estaba cortado.
- `tst_userscript`: la fila `passes` acaba en menos de 500 ms.
- Pantalla: en WSL, con `DISPLAY` puesto, un test provisional que llame a `qgetenv("DISPLAY")` desde ctest lo ve vacío; se borra después y se dice en el informe.

## Criterios de aceptación
- [ ] Todos los tests de arriba, vistos en rojo y luego en verde.
- [ ] ctest completo en `msvc-release` y `linux-asan`, 0 informes de ASan y UBSan. Opus pasa las otras tres.
- [ ] Sin avisos nuevos del compilador. Ningún archivo fuera del alcance.
- [ ] El informe da los comandos exactos y su salida real.

Los guiones son los de OST-500a (`out/fase4/msvc.ps1` y `out/fase4/linux.sh`).

## Riesgos y rollback
- Un `PortGroup` de verdad arrastra mucho de `client/`. Si `tst_portgroup` pide más de cinco archivos nuevos aparte de los de `tst_portcapture`, parar y decirlo.
- Rollback: `git revert` del commit.

## Aprobaciones
- Revisión de Opus: aprobada
- Aprobación del usuario: aprobada con el plan (D10): «apruebo el plan con tus recomendaciones», 2026-12-24
