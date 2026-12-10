# Brief de implementación — OST-014: selección caducada en Port Statistics

- **Plan:** Plan Maestro, "Cierre de la Fase 1", Tarea 14 (hallazgo 2 de OST-012).
- **Riesgo (§34.7):** medio. Solo cambia la GUI: la barra de Port Statistics y cómo `PortStatsModel` traduce una columna a un puerto. No hay dependencias nuevas, ni cambios de protocolo, ni red real. La comprobación en vivo la hace Opus con el usuario, aparte.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `5527d3a`.
- **Estado:** cerrada el 2026-12-05 con PASS, también en vivo (ver "Comprobación en vivo").

## Objetivo
Pulsar un botón de la barra de Port Statistics no puede actuar sobre un grupo de puertos o un puerto que ya no existe:
1. `PortStatsModel::portListFromIndex` descarta las columnas que no corresponden a ningún puerto. Así nunca da un `portGroupId` fuera de `PortGroupList::mPortGroups`.
2. `PortStatsWindow` deja de guardar la selección en una caché. Las acciones leen la selección en el momento del clic, y los botones se desactivan cuando el modelo se reinicia y la selección se vacía.

## Comportamiento actual (evidencia de Opus y del scout)

**El fallo, reproducido el 2026-12-05 sin tráfico:**
1. Un port group (el drone local, en `127.0.0.1`) con la columna "Port 0-0" seleccionada en Port Statistics.
2. Se para drone y luego se pulsa un botón de la barra. Fue Start Transmit: el log de la GUI termina en `In PortGroup::startTx`.
3. Resultado: `0xc0000005` en `ostinato.exe+0x44d56`. Es el mismo binario que el informe de WER (marca de tiempo PE `6b129a6c`).
- El desensamblado da la misma instrucción que el fallo de OST-012 (`+0x45126`, en `stopTx`): `cmp dword ptr [r15+10h],0`, la lectura de `state()` justo después de `qDebug("In %s", __FUNCTION__)` (`client/portgroup.cpp:1588-1614`), con un `this` no válido.
- En OST-012, drone se reinició durante la sesión de la GUI para añadir el filtro `PortList` (brief de OST-012, líneas 147-154), así que la lista de puertos también había cambiado.

**La causa:**
- `PortStatsWindow::selectedColumns` (`client/portstatswindow.h:71`) solo se escribe en `when_tvPortStats_selectionChanged` (`client/portstatswindow.cpp:131-160`). Allí se calculan también los 9 botones que dependen de la selección (`:148-159`).
- La única conexión es la del `selectionChanged` del modelo de selección (`:94-99`). No hay ninguna a `modelReset`, `layoutChanged` ni `columnsRemoved`.
- Al parar drone:
  1. `PortGroup::on_rpcChannel_disconnected` borra `mPorts` (`client/portgroup.cpp:249-250`) y emite `portListChanged` (`:253`).
  2. `PortStatsModel::when_portListChanged` (`client/portstatsmodel.cpp:379-396`) reinicia el modelo con `beginResetModel`/`endResetModel`.
  3. El proxy reinicia también y `QItemSelectionModel::reset()` vacía la selección. Según la documentación de Qt 6.12, "Clears the selection model. Does not emit any signals."
- Resultado: `selectedColumns` conserva la columna antigua y los botones siguen activos.
- `getDomainIndexes` (`client/portstatsmodel.cpp:75-97`) no valida la columna:
  - si es `>= numPorts.last()`, termina con `portGroupIdx == numPorts.size()`;
  - si `numPorts` está vacío, devuelve el grupo 0.
- `portListFromIndex` (`:337-374`) mete ese índice en la lista sin comprobarlo. Los 9 handlers lo pasan a `PortGroupList::portGroupByIndex` (`client/portgrouplist.h:71`: `return *(mPortGroups[index]);`), que tampoco comprueba nada. El resultado es una referencia fuera de rango.

**Otros casos que salen del mismo código (scout):**
- Tras `removeAllPortGroups` (`client/portgrouplist.cpp:132-147`) `numPorts` queda vacío y una columna caducada da el grupo 0 sobre una lista vacía.
- Si la columna caducada sigue dentro del rango pero el puerto ha cambiado, la acción se ejecuta sobre otro puerto, sin ningún error.
- `numPorts` (`client/portstatsmodel.h:155-158`) son totales acumulados de puertos por grupo, en el orden de `mPortGroups`, y solo se recalculan en `when_portListChanged`. Así que `numPorts.size() == mPortGroups.size()`, y `numPorts.last()` es el número total de columnas (`columnCount`, `:64-73`).
- `data()` (`:110-114`) y `headerData()` (`:267`, `:306`) ya comprueban la columna antes de llamar a `getDomainIndexes`. `portListFromIndex` es el único llamador sin comprobación.
- `on_tbClearAll_clicked` (`client/portstatswindow.cpp:302-332`) no usa la caché: toma las columnas visibles en el momento.

**Pasos del plan que no hacen falta:** la causa está confirmada sin PDB. Así que los pasos 1 y 2 de la Tarea 14 (el preset `msvc-relwithdebinfo`, cdb o la clave `LocalDumps` de HKLM) no se hacen. No hay ni descargas ni cambios en el registro.

## Comportamiento deseado

### 1. Traducción de columna a puerto con comprobación

Nuevo `client/portstatsdomain.h`, solo inline, sin `QObject`, con la cabecera GPL de `client/richtexticon.h`:

```cpp
// Port group and port of a column of PortStatsModel. 'numPorts' holds the
// running totals of ports per port group, in port group order:
// {2, 2, 5} = 2 ports in group 0, none in group 1, 3 in group 2.
// Returns false, and writes neither output, if 'column' is not a port column.
inline bool portStatsColumnToPort(const QList<quint16> &numPorts, int column,
                                  uint *portGroupIdx, uint *portIdx);
```

- Devuelve false si `column < 0`, si `numPorts` está vacío o si `column >= numPorts.last()`.
- Si no, el grupo es el primer `i` con `column < numPorts.at(i)`, y el puerto es `column - (i > 0 ? numPorts.at(i - 1) : 0)`. Los grupos sin puertos se saltan solos.
- No cambia el resultado de las columnas válidas respecto a `getDomainIndexes`.

En `PortStatsModel`:
- `getDomainIndexes` pasa a devolver `bool` y queda como una llamada a `portStatsColumnToPort(numPorts, index.column(), ...)`. Las salidas pueden seguir siendo referencias `uint &`.
- `data()` y `headerData()` devuelven `QVariant()` si `getDomainIndexes` da false. Hoy sus comprobaciones previas ya lo evitan, así que no cambia nada.
- `portListFromIndex` se salta, con `continue`, las entradas para las que `getDomainIndexes` da false, y también las `QModelIndex` no válidas, porque su columna es -1.

### 2. `PortStatsWindow` sin caché de selección
- Se quita el miembro `selectedColumns` y se añade un método privado `QModelIndexList selectedSourceColumns() const`. Devuelve `tvPortStats->selectionModel()->selectedColumns()`, pasado por `proxyStatsModel->mapToSource()` si hay proxy, como hoy en `:135-144`.
- Los 9 handlers que usaban `selectedColumns` llaman a `model->portListFromIndex(selectedSourceColumns(), ...)`. Son tbStartTransmit, tbStopTransmit, tbStartCapture, tbStopCapture, tbViewCapture, tbResolveNeighbors, tbClearNeighbors, tbClear y tbGetStreamStats.
- `when_tvPortStats_selectionChanged(...)` se sustituye por un slot privado sin argumentos, `void updateSelectionActions()`. Activa o desactiva los mismos 9 botones según `selectedSourceColumns().isEmpty()`.
- En el constructor, después de `tvPortStats->setModel(...)`, `updateSelectionActions` se conecta con la sintaxis de puntero a miembro a:
  - el `selectionChanged` de `tvPortStats->selectionModel()`, que sustituye a la conexión de `:94-98`;
  - `modelReset`, `layoutChanged` y `columnsRemoved` de `tvPortStats->model()`.

  Después se llama una vez a `updateSelectionActions()`, como hoy en `:99`.
- Un comentario explica el orden. El modelo de selección se conecta a esas señales del modelo al hacer `setModel()`, así que sus slots se ejecutan antes que los nuestros, y la selección ya está actualizada cuando los nuestros la leen. En Qt, los slots de una señal se ejecutan en el orden en que se conectaron.
- `clearCurrentSelection()`, `showMyReservedPortsOnly()`, `on_tbClearAll_clicked()` y `on_tbFilter_clicked()` no cambian.

## Alcance permitido
- `client/portstatsdomain.h` (nuevo)
- `client/portstatsmodel.h`, `client/portstatsmodel.cpp` (solo `getDomainIndexes`, `data`, `headerData` y `portListFromIndex`)
- `client/portstatswindow.h`, `client/portstatswindow.cpp`
- `tests/tst_portstatsdomain.cpp` (nuevo), `tests/CMakeLists.txt`

## Fuera de alcance
- `PortGroupList::portGroupByIndex` y sus otros llamadores (`client/portswindow.cpp:196, 251, 257`).
- `PortModel::parent` con `indexOfPortGroup() == -1` (`client/portmodel.cpp:260`, `client/portgrouplist.cpp:153-160`). El reinicio de modelo ya lo cubre (`client/portswindow.cpp:109-130, 421-424`).
- **La mezcla de índice e id de puerto.** `portListFromIndex` guarda la posición del puerto en el grupo, `PortGroup::startTx` la envía como id (`client/portgroup.cpp:1558`), y `PortWidget` envía `port(...).id()` (`client/portwidget.cpp:100, 112`). Está en el FIXME de `client/portswindow.cpp:582`. Es un comportamiento de upstream; se anota como riesgo abierto.
- El hueco de `removePortGroup` (`client/portgrouplist.cpp:117-130`): `numPorts` es antiguo entre `delete pg` y `when_portListChanged()`. Es código síncrono, sin bucle de eventos en medio.
- Cualquier otro widget, los temas, `client/CMakeLists.txt` (la cabecera nueva no tiene `Q_OBJECT`), drone, el RPC y el `.proto`.
- Pruebas en vivo: las hace Opus con el usuario.

## Interfaces y compatibilidad
- C++/Qt/API: `portStatsColumnToPort()` es nueva. `PortStatsModel::getDomainIndexes` (privado) pasa de `void` a `bool`. En `PortStatsWindow` (privado), `when_tvPortStats_selectionChanged` se sustituye por `updateSelectionActions()` y `selectedColumns` por `selectedSourceColumns()`. La API pública de las dos clases no cambia.
- Protobuf: sin cambios.
- Sesiones y PCAP: sin cambios.
- Windows y Linux: el mismo código; sin cambios de plataforma.
- Compatibilidad hacia atrás: el comportamiento con columnas válidas es el mismo. Lo único que cambia es que los botones se desactivan cuando la selección se vacía al reiniciarse el modelo.

## Dependencias y licencia
- Dependencia nueva o cambiada: ninguna.
- Licencia: los archivos nuevos llevan la cabecera GPL del repo.
- Aprobación: no hace falta.

## Tests
- **Unitario nuevo `tests/tst_portstatsdomain.cpp`** (`QTEST_APPLESS_MAIN`, como `tst_txpacket`):
  ```cmake
  # Port stats column to port group and port, with bounds (client/portstatsdomain.h)
  ost_add_test(tst_portstatsdomain
      INCLUDES ${PROJECT_SOURCE_DIR}/client
      LIBS Qt6::Core)
  ```
  Test `columnToPort` con datos, en el que cada fila da `numPorts`, `column`, `ok`, `group` y `port`. Las salidas empiezan en el centinela `0xDEADu`; si `ok` es false se comprueba que siguen así; si es true, que valen `group` y `port`.

  | Fila | `numPorts` | `column` | `ok` | `group` | `port` |
  |---|---|---|---|---|---|
  | `no port groups` | `{}` | 0 | false | — | — |
  | `group without ports (drone stopped)` | `{0}` | 0 | false | — | — |
  | `negative column` | `{1}` | -1 | false | — | — |
  | `first port` | `{1}` | 0 | true | 0 | 0 |
  | `column past the last port (port list shrank)` | `{1}` | 3 | false | — | — |
  | `column equal to the total` | `{2, 2, 5}` | 5 | false | — | — |
  | `second group, first port` | `{1, 2}` | 1 | true | 1 | 0 |
  | `second group, second port` | `{1, 2}` | 2 | false | — | — |
  | `skips an empty group` | `{2, 2, 5}` | 2 | true | 2 | 0 |
  | `last port` | `{2, 2, 5}` | 4 | true | 2 | 2 |

  `{1, 2}` son 1 puerto en el grupo 0 y 1 en el grupo 1: la columna 2 no existe.
- **Antes del arreglo, el test falla:** no compila porque `client/portstatsdomain.h` no existe. El informe copia el primer error de compilación.
- **La parte de `PortStatsWindow` no tiene test unitario.** La ventana necesita `PortGroupList`, y con ella casi todo el cliente (`PortGroup`, el RPC, los modelos). Se comprueba en la revisión y en vivo.
- Windows: `cmake --build --preset msvc-release` y `ctest --preset msvc-release`, todo en verde (19 tests con el nuevo).
- Linux (WSL): `cmake --build --preset linux-release` y `ctest --preset linux-release`, todo en verde.
- Fixtures: no hacen falta; no hay red.

## Criterios de aceptación
- [ ] `portStatsColumnToPort` cumple la tabla, y `tst_portstatsdomain` pasa en Windows y en WSL.
- [ ] `portListFromIndex` nunca da un `portGroupId >= numPorts.size()` ni un puerto `>=` los de su grupo: usa solo `getDomainIndexes`, que usa solo el helper.
- [ ] `PortStatsWindow` ya no tiene `selectedColumns`. Los 9 handlers leen `selectedSourceColumns()` en el momento del clic.
- [ ] `updateSelectionActions` está conectado a `selectionChanged`, `modelReset`, `layoutChanged` y `columnsRemoved`, después de `setModel()`, con sintaxis de puntero a miembro.
- [ ] Build sin avisos nuevos en MSVC; ctest en verde en Windows y en WSL.
- [ ] No se modificó ningún archivo fuera del alcance (`git status` y `git diff --stat` en el informe).
- [ ] Comandos de test exactos y resultados reales en el informe.

## Riesgos y rollback
- **Riesgo:** un handler deja de actuar con una selección válida si `selectedSourceColumns()` devuelve algo distinto de la caché. Es el mismo cálculo que `:135-144`, así que no debería; la comprobación en vivo lo confirma con Start, Stop y Fetch Stream Stats.
- **Riesgo:** los botones parpadean al refrescarse las columnas (`headerDataChanged` → filtro de columnas del proxy). Solo cambian de estado si cambia la selección.
- **Rollback:** `git revert` del commit de OST-014. No hay datos ni configuración que migrar.

## Comprobación en vivo (Opus con el usuario, después del PASS de la revisión)
1. GUI y drone local en `127.0.0.1`, sin streams y sin tráfico.
2. Seleccionar la columna del puerto en Port Statistics: los 9 botones se activan.
3. Parar drone: los botones se desactivan en cuanto la columna desaparece.
4. Arrancar drone otra vez: el puerto vuelve, sin selección y con los botones desactivados.
5. Pasa si la GUI no cae y los botones siguen los pasos 2 a 4.

### Resultado (2026-12-05): PASS

**Montaje:**
- El build revisado se instaló con `cmake --install out/build/msvc-release --prefix out/live-test/dist`, que terminó con código 0. Es la misma carpeta de la reproducción, y se conservaron su `bin\drone.ini` y su `bin\ostinato.ini`.
- `drone.ini` lleva `[RpcServer] Address=127.0.0.1` y `[PortList] Include=Adapter for loopback traffic capture`. `Get-NetTCPConnection` muestra solo `127.0.0.1:7878` en escucha.
- La GUI se arrancó con `ostinato.exe -c -d`.
- El estado de los 11 botones de la barra se leyó por UI Automation (`IsEnabled`), sin enviar teclas ni clics. Las selecciones las hizo el usuario.

| Paso | Qué se hizo | Botones que dependen de la selección (9) | GUI |
|---|---|---|---|
| Inicio | GUI conectada, nada seleccionado | desactivados (Clear All y Filter, activos) | abierta |
| 2 | El usuario selecciona "Port 0-0" | activados | abierta |
| 3 | Ctrl-C a drone | desactivados | abierta |
| 4a | drone otra vez; la GUI reconecta (`connected`) | activados: el usuario volvió a seleccionar la columna, como confirmó | abierta |
| 3, repetido | Ctrl-C a drone, sin tocar la GUI | desactivados | abierta |
| 4, repetido | drone otra vez; la GUI reconecta y recarga los puertos (`getPortIdList`, `processPortConfigList`) | desactivados: el puerto vuelve sin selección | abierta |

- En toda la prueba, el mismo proceso de la GUI siguió en marcha. El log de la GUI tiene 2 desconexiones y 3 conexiones.
- **Antes del arreglo, en la reproducción del mismo día**, los botones seguían activos tras parar drone, y Start Transmit tumbaba la GUI con `0xc0000005`.
- No se pulsó ningún botón de acción con drone parado: estaban desactivados. El arreglo de `portListFromIndex` lo cubre el test unitario.

## Aprobaciones
- **Revisión de Opus, 2026-12-05, ronda 1: una corrección.**
  - El diff es el del brief: 5 archivos modificados y 2 nuevos. Fuera del alcance solo aparece este mismo brief.
  - El test falla antes del arreglo: `fatal error C1083: No se puede abrir el archivo incluir: 'portstatsdomain.h'`.
  - Comprobado por Opus: build y `ctest --preset msvc-release` dan 19/19.
  - El linter de qt-cpp-review marca DEP-4 en una línea nueva: el `foreach` de `selectedSourceColumns()`. Se devuelve al implementer.
- **Ronda 2: PASS.**
  - El bucle pasa a `for (const QModelIndex &index : std::as_const(indexList))`, con `reserve()`. El implementer aplicó el cambio, pero se quedó sin cuota de uso antes de verificarlo; la verificación la hizo Opus.
  - Windows: `ninja` vuelve a compilar y `ctest --preset msvc-release` da `100% tests passed, 0 tests failed out of 19`. El único aviso, `C4805` en `client/streamconfigdialog.cpp:857`, es de un archivo que no se toca: se recompila porque incluye `portstatsmodel.h` de forma indirecta.
  - WSL (Ubuntu): `ctest --preset linux-release` da también 19/19. Los avisos de GCC al compilar `portstatswindow.cpp` son todos de `client/columnfilterproxymodel.h` (`invalidateColumnsFilter()` obsoleto en Qt 6.12) y de `client/xtableview.h`, que no se tocan. `portstatsmodel.cpp` no da ninguno.
  - Linter: ninguna regla en las líneas nuevas. Quedan el `foreach` de `on_tbGetStreamStats_clicked`, `LCY-2` (`portstatsmodel.cpp:40`), `API-5` (`getDomainIndexes`, nombre de upstream) y `ENM-9` (`statusIcons`), todos de código anterior.
  - Análisis de qt-cpp-review hecho por Opus en línea, sin lanzar los seis agentes por lo pequeño del diff (+64/−55). Por dominios:
    - Contratos del modelo: `data()` y `headerData()` devuelven lo mismo que antes con columnas válidas.
    - Propiedad: no hay reservas nuevas.
    - Hilos: solo el hilo de la GUI.
    - API: `getDomainIndexes` y `when_tvPortStats_selectionChanged` son privados.
    - Errores: las columnas que no son de un puerto se descartan.
    - Rendimiento: `selectedSourceColumns()` se calcula en cada cambio de selección y en cada clic, sobre unas pocas columnas.
  - El orden de los slots en que se apoya el comentario del constructor está documentado en Qt: los slots se activan en el orden en que se conectaron. `QItemSelectionModel` se conecta a `modelReset` y `layoutChanged` del modelo al crearse en `setModel()`.
- **Aprobación del usuario:** no hace falta (riesgo medio, sin dependencias, descargas, `sudo`, red real, push ni release). La comprobación en vivo se hace con el usuario, sin tráfico.
