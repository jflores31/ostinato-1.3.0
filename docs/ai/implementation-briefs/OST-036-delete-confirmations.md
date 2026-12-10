# Brief de implementación — OST-036: confirmación de Delete Port Group y Delete Device Group, y atajo Supr

- **Plan:** "Ostinato Next Plan Maestro", "Mejoras pendientes", punto G43 (scout de OST-028); tarea 36, propuesta el 2026-12-09 para cerrar la Fase 1.
- **Riesgo (§34.7):** bajo.
  - Solo cambia la GUI: dos borrados preguntan antes, y dos acciones tienen atajo.
  - No toca drone, el `.proto` ni el RPC.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `0b8c95f` (ya en el PR #1).

## Objetivo
- Delete Port Group y Delete Device Group piden confirmación antes de borrar, como Delete Stream desde OST-028, con Cancel por defecto.
- Supr borra los streams o device groups seleccionados, siempre a través de la confirmación, y solo con su tabla enfocada.

## Decisiones del usuario (2026-12-09)
- Pidió la tarea: "Sí, OST-036".
- **Port group:** "Siempre, Cancel por defecto (Recomendado)".
- **Device groups:** la misma confirmación que Delete Stream (propuesta de Opus en la pregunta; el usuario no la cambió).
- **Atajo Supr:** "Streams y device groups (Recomendado)".
- **Prueba en vivo:** "Sí, con teclas dirigidas (Recomendado)". La hace Opus.
- **Push:** "Sí, al PR #1 (Recomendado)", cuando pase la revisión.

## Comportamiento actual (evidencia del scout, verificada por Opus en `0b8c95f`)
- **Delete Stream:** `client/deletestreamsbox.h` (solo cabecera) da `struct DeleteStreamsButtons { del, cancel }` y `setupDeleteStreamsBox(QMessageBox &, int count)`:
  - título "Delete Streams";
  - "Delete the selected stream?" o "Delete the %1 selected streams?";
  - "You cannot undo this.";
  - icono Warning;
  - "Delete" (`AcceptRole`) y "Cancel" (`RejectRole`), que es el botón por defecto y el de Escape;
  - contexto de traducción "StreamsWidget".

  La usa `StreamsWidget::on_actionDelete_Stream_triggered()` (`client/streamswidget.cpp:296-311`), y la prueba `tst_streamdialog::deleteStreamsBox()` (`tests/tst_streamdialog.cpp:245-271`).
- **Delete Port Group** (`actionDelete_Port_Group`, `client/portswindow.ui:285-293`, sin atajo):
  - el handler `PortsWindow::on_actionDelete_Port_Group_triggered()` (`client/portswindow.cpp:649-658`) llama sin preguntar a `plm->removePortGroup(plm->portGroup(current))`;
  - `PortGroupList::removePortGroup()` (`client/portgrouplist.cpp:120-133`) desconecta, quita el grupo de la lista y lo borra; no envía nada a drone;
  - la acción está en el menú contextual de la lista de puertos y en el menú File (`client/mainwindow.cpp:141-142`).
- Al conectar, la GUI pide a drone su configuración, así que volver a añadir el port group recupera lo aplicado. Se pierden la entrada de la lista y los cambios sin aplicar.
- El texto del port group en la lista es `Port Group %1: %2 [%3]:%4 (%5)` (`client/portmodel.cpp:108-113`), con `serverName()` y `serverPort()` (`client/portgroup.h:118-121`).
- **Delete Device Group** (`actionDeleteDeviceGroup`, `client/deviceswidget.ui:176-184`, sin atajo):
  - el handler `DevicesWidget::on_actionDeleteDeviceGroup_triggered()` (`client/deviceswidget.cpp:201-214`) borra sin preguntar todas las filas seleccionadas;
  - el borrado es local hasta el Apply (`Port::deleteDeviceGroupAt()`, `client/port.cpp:833-844`);
  - la acción se añade a `deviceGroupList` y a `DevicesWidget` (`client/deviceswidget.cpp:49-54`), y la ventana principal la pone en el menú Devices (`client/mainwindow.cpp:145`).
- **Atajos:** ninguna acción de `client/` tiene atajo.
  - `actionDelete_Stream` se añade a `tvStreamList`, a `StreamsWidget` (`client/streamswidget.cpp:53-72`) y al menú Streams (`client/mainwindow.cpp:144`).
  - Con el contexto por defecto (`Qt::WindowShortcut`), Supr borraría streams pulsado en cualquier parte de la ventana.
  - Las celdas de nombre y "Goto Next" de la tabla de streams son editables (`client/streammodel.cpp:57-75`): con el editor abierto, Supr tiene que borrar texto.
- **Fuera del alcance, solo listado por el scout:**
  - Cut (Ctrl+X) quita filas sin preguntar (`client/xtableview.h:67-72`), pero lo cortado queda en el portapapeles;
  - Clear de Logs, de las estadísticas y de los vecinos;
  - Forget Port Group Token;
  - Find & Replace.

## Comportamiento deseado
1. **`client/deletebox.h`** (nuevo; sustituye a `client/deletestreamsbox.h`, que se borra), solo cabecera, con la cabecera GPL del repo:
   - `struct DeleteBoxButtons { QPushButton *del; QPushButton *cancel; };`
   - `inline DeleteBoxButtons setupDeleteBox(QMessageBox &box, const QString &title, const QString &text, const QString &informative)`:
     - icono Warning, el título y los dos textos;
     - "Delete" (`AcceptRole`) y "Cancel" (`RejectRole`);
     - Cancel como botón por defecto y de Escape;
     - los nombres de los botones, con el contexto "DeleteBox".
   - `inline DeleteBoxButtons setupDeleteStreamsBox(QMessageBox &box, int count)`: los mismos textos y el mismo contexto "StreamsWidget" de hoy, a través de `setupDeleteBox()`.
   - `inline DeleteBoxButtons setupDeleteDeviceGroupsBox(QMessageBox &box, int count)`, con el contexto "DevicesWidget":
     - título "Delete Device Groups";
     - "Delete the selected device group?" o "Delete the %1 selected device groups?";
     - "You cannot undo this."
   - `inline DeleteBoxButtons setupDeletePortGroupBox(QMessageBox &box, const QString &portGroup)`, con el contexto "PortsWindow":
     - título "Delete Port Group";
     - texto "Delete the port group %1?";
     - informativo "The port group is disconnected and removed from the list, with the changes not applied yet. Its drone keeps the configuration already applied."
   - `inline void setDeleteShortcut(QAction *action)`: `setShortcut(QKeySequence(QKeySequence::Delete))` y `setShortcutContext(Qt::WidgetShortcut)`. Con este contexto, el atajo solo actúa con el foco en el widget al que se añadió la acción (la tabla), no en su editor de celda ni en el resto de la ventana.
2. **`client/streamswidget.cpp`:**
   - incluye `deletebox.h`;
   - usa `DeleteBoxButtons`;
   - en el constructor, `setDeleteShortcut(actionDelete_Stream)`;
   - el handler no cambia.
3. **`client/deviceswidget.cpp`:**
   - `setDeleteShortcut(actionDeleteDeviceGroup)` en el constructor;
   - el handler cuenta `selectedRows().size()`, vuelve si es 0 y muestra la confirmación con `QMessageBox box(this)`;
   - solo borra, con el bucle de hoy, si `box.clickedButton() == b.del`.
4. **`client/portswindow.cpp`, `on_actionDelete_Port_Group_triggered()`:** con el índice válido, `setupDeletePortGroupBox(box, QString("[%1]:%2").arg(pg.serverName()).arg(pg.serverPort()))`, y llama a `removePortGroup()` solo si `box.clickedButton() == b.del`.
5. Nada más cambia: los `.ui`, las demás acciones y drone.

## Alcance permitido
- `client/deletebox.h`, nuevo; borrar `client/deletestreamsbox.h`.
- `client/streamswidget.cpp`, `client/deviceswidget.cpp` y `client/portswindow.cpp`: solo lo descrito arriba.
- `tests/tst_streamdialog.cpp` y `tests/CMakeLists.txt` (el `SOURCES` de `tst_streamdialog` y su comentario).
- La sección "Informe del implementer" de este brief.

## Fuera de alcance
- Cut (Ctrl+X), los Clear, Forget Port Group Token y Find & Replace.
- Un atajo para Delete Port Group.
- Los `.ui`, drone, el `.proto`, el RPC, `README.md` y `docs/next`.
- G35, G36 y E42.
- El About (`client/mainwindow.cpp:439`, `:449`, `client/about.ui`): no se toca nunca.

## Interfaces y compatibilidad
- **Nuevas:** `DeleteBoxButtons`, `setupDeleteBox()`, `setupDeleteDeviceGroupsBox()`, `setupDeletePortGroupBox()` y `setDeleteShortcut()`.
- **Cambian de sitio y de nombre:** `deletestreamsbox.h` pasa a `deletebox.h`, y `DeleteStreamsButtons` a `DeleteBoxButtons`.
- Sin cambios en el cable ni en los archivos.

## Dependencias y licencia
Ninguna nueva. El archivo nuevo lleva la cabecera GPL del repo.

## Tests (TDD: primero en rojo)
En `tests/tst_streamdialog.cpp` (incluye `deletebox.h`):
- **`deleteStreamsBox`:** igual que hoy, con `DeleteBoxButtons`.
- **`deleteDeviceGroupsBox`**, para 1 y para 3 device groups:
  - el título "Delete Device Groups";
  - el texto "Delete the selected device group?" o "Delete the 3 selected device groups?";
  - el informativo "You cannot undo this.";
  - el icono Warning y 2 botones;
  - los roles `AcceptRole` y `RejectRole`;
  - `defaultButton()` y `escapeButton()` son `cancel`.
- **`deletePortGroupBox`**, con `"[127.0.0.1]:7878"`:
  - el título "Delete Port Group";
  - el texto "Delete the port group [127.0.0.1]:7878?";
  - el informativo contiene "drone keeps";
  - lo mismo de botones, roles, botón por defecto y Escape.
- **`deleteShortcut`:** sobre un `QAction`, `setDeleteShortcut()` da `shortcut() == QKeySequence(QKeySequence::Delete)` y `shortcutContext() == Qt::WidgetShortcut`.

### Rojo esperado
No compila, porque `deletebox.h` no existe. El informe copia el error real.

## Criterios de aceptación
- [ ] El rojo real, en el informe.
- [ ] **Windows:** build sin avisos nuevos y `ctest --preset msvc-release` con 35/35. Opus repite el build y `ctest` en WSL (`linux-release`).
- [ ] **Linter:** `python <qt_review_lint.py>` sobre los archivos tocados, sin hallazgos nuevos en las líneas tocadas.
- [ ] `git diff --check` limpio. Solo cambian los archivos del alcance; nada del About.
- [ ] `git grep deletestreamsbox` sin resultados fuera de `docs/`.
- [ ] El informe trae los comandos exactos y su salida real.

## Riesgos y rollback
- **Un clic más** al borrar un port group o un device group: es lo que eligió el usuario.
- **Supr:** si el contexto no fuera `Qt::WidgetShortcut`, Supr borraría desde cualquier parte de la ventana. Lo comprueban el test y la prueba en vivo, que incluye editar el nombre de un stream.
- **Rollback:** `git revert` del commit de la tarea.

## Aprobaciones
- Usuario: riesgo bajo, sin dependencias ni red. Prueba en vivo aprobada ("Sí, con teclas dirigidas (Recomendado)"); la hace Opus. Push al PR #1 aprobado ("Sí, al PR #1 (Recomendado)").
- Opus: revisión PASS en la primera ronda y prueba en vivo PASS (V1 a V6), el 2026-12-09.

## Informe del implementer
- **Comportamiento:** Delete Port Group y Delete Device Group piden confirmación (Cancel por defecto y Escape). Supr, con `Qt::WidgetShortcut`, dispara Delete Stream y Delete Device Group solo con su tabla enfocada.
- **Archivos:**
  - `client/deletebox.h` (nuevo, cabecera GPL copiada de `deletestreamsbox.h`): `DeleteBoxButtons`, `setupDeleteBox()`, `setupDeleteStreamsBox()` (textos y contexto "StreamsWidget" iguales), `setupDeleteDeviceGroupsBox()` ("DevicesWidget"), `setupDeletePortGroupBox()` ("PortsWindow"), `setDeleteShortcut()`; "Delete"/"Cancel" con el contexto "DeleteBox".
  - `client/deletestreamsbox.h`: borrado del disco (Opus lo prepara en git).
  - `client/streamswidget.cpp`: include, `DeleteBoxButtons`, `setDeleteShortcut(actionDelete_Stream)` en el constructor.
  - `client/deviceswidget.cpp`: includes de `deletebox.h` y `<QMessageBox>`, `setDeleteShortcut(actionDeleteDeviceGroup)`, y el handler cuenta `selectedRows().size()`, vuelve si es 0, confirma y borra solo si `box.clickedButton() == b.del`.
  - `client/portswindow.cpp`: include de `deletebox.h` (`<QMessageBox>` ya estaba), y `on_actionDelete_Port_Group_triggered()` confirma con `[%1]:%2` y llama a `removePortGroup(pg)` solo si se pulsa Delete.
  - `tests/tst_streamdialog.cpp` (include, `DeleteBoxButtons`, tres slots nuevos con las aserciones del brief) y `tests/CMakeLists.txt` (`SOURCES` y comentario).
- **Desviaciones del brief:** ninguna. Se añadió un comentario de una línea sobre el atajo en cada constructor.
- **Rojo real:**
  - Comando: `cmake --build --preset msvc-release --target tst_streamdialog` (con solo las pruebas cambiadas), salida en `out\ost036-red.txt`.
  - `CMake Error at C:/Program Files (x86)/Microsoft Visual Studio/18/BuildTools/VC/vcpkg/scripts/buildsystems/vcpkg.cmake:615 (_add_executable): Cannot find source file: D:/Proyectos/ostinato-1.3.0/.claude/worktrees/next-fase1/client/deletebox.h`, y `ninja: error: rebuilding 'build.ninja': subcommand failed`.
- **Verde:**
  - Mismo build y `.\out\build\msvc-release\tst_streamdialog.exe -o 'out\ost036-sd.txt,txt'`: PASS de `deleteDeviceGroupsBox`, `deletePortGroupBox` y `deleteShortcut`; `Totals: 78 passed, 0 failed, 0 skipped, 0 blacklisted, 847ms`.
  - Build completo (`cmake --build --preset msvc-release *> out\ost036-full.txt`): código 0, 0 líneas con `warning C` o `error`.
  - `ctest --preset msvc-release`: `100% tests passed, 0 tests failed out of 35`.
- **Linter:** `qt_review_lint.py` sobre los cinco archivos de código: solo `client/streamswidget.cpp:263` y `:291` (DEP-4, `foreach`), líneas previas que no se tocaron.
- **Búsquedas:**
  - `git diff --check` limpio (código 0).
  - `git grep -n deletestreamsbox -- . ':!docs'` solo da `.claude/orchestrator-log.md:41`, el registro append-only que cita el archivo de OST-028; ningún código. El brief pedía "nada", pero ese registro no se debe editar.
  - `git status --short`: ` D client/deletestreamsbox.h`, ` M` en `client/deviceswidget.cpp`, `client/portswindow.cpp`, `client/streamswidget.cpp`, `tests/CMakeLists.txt`, `tests/tst_streamdialog.cpp`, `?? client/deletebox.h` y el brief; nada del About.
- **No ejecutado / riesgos:** WSL (`linux-release`) y la prueba en vivo (Supr con foco en la tabla, con el editor de nombre abierto y con foco fuera) los hace Opus. Los tests no cubren que `Qt::WidgetShortcut` funcione en la ventana real. Sin commit ni push.

## Revisión de Opus (2026-12-09)
**Veredicto: PASS en la primera ronda.**

- **Diff:**
  - Solo cambian los archivos del alcance, más el borrado de `client/deletestreamsbox.h`.
  - Nada del About.
  - `setupDeleteStreamsBox()` conserva los mismos textos y el contexto "StreamsWidget".
  - El handler de los device groups confirma antes del bucle de siempre.
  - El de los port groups guarda la referencia al `PortGroup` y solo llama a `removePortGroup()` si se pulsa Delete. Mientras el diálogo está abierto nada más borra port groups, porque es modal.
- **`Qt::WidgetShortcut`:** la acción está asociada a la tabla, a su widget contenedor y al menú de la ventana principal.
  - Qt solo activa el atajo si una de esas ventanas es el widget con el foco. Los dos contenedores no toman el foco, y el menú tiene su propia regla.
  - Por eso los dos atajos Supr nunca están activos a la vez y no son ambiguos.
  - Con el editor de una celda abierto, el foco lo tiene el editor y Supr borra texto.
- **Build en Windows**, rehecho por Opus tras tocar los archivos desde WSL:
  - 18 unidades, `build=0`, sin avisos;
  - `ctest --preset msvc-release`: 35/35;
  - `tst_streamdialog`: `Totals: 78 passed, 0 failed`.
- **WSL** (`scratchpad/ost036/wsl-review.sh`):
  - `linux-release` con 22 unidades, `build=0` y 0 avisos;
  - `ctest` sin pantalla, como en la CI: 35/35;
  - `tst_streamdialog`: 78 passed.
- **Linter, `git diff --check` y búsquedas:**
  - Linter: solo los dos `foreach` anteriores de `client/streamswidget.cpp`.
  - `git diff --check`: limpio.
  - `git grep deletestreamsbox`: solo da la fila de OST-028 del log append-only, que se queda como está.
- **`qt-cpp-review`:** nada que corregir.
  - Nit sin cambio: el texto informativo del port group es largo, pero dice lo que se pierde y lo que conserva drone.
- **`qt-ui-design`:**
  - Confirmación antes de un borrado, con un verbo en el botón y Cancel por defecto y como Escape.
  - El menú muestra "Del" junto a Delete Stream y Delete Device Group, así que el atajo se descubre. Pulsado fuera de la tabla no hace nada.

## Prueba en vivo (2026-12-09): PASS
**Condiciones:**
- Loopback de Npcap y build instalado en `out/live-test/ost036`.
- `PortList` de solo loopback: drone rechazó los otros 9 adaptadores.
- drone con `-d -a 127.0.0.1`.
- Sesión generada con dos streams de 64 bytes y dos device groups sin IP.
- Opus manejó la GUI por UIA, con teclas dirigidas por PostMessage a la ventana de la GUI (navegación, Supr, F2, Return y Escape), como aprobó el usuario.
- Sin Apply ni tráfico.

**Pasos:**
- **V1:** con el stream A seleccionado y el foco en la tabla de streams, Supr abre "Delete Streams" / "Delete the selected stream?" / "You cannot undo this.", con el foco en Cancel. Escape conserva los dos streams.
- **V2:** con el stream A seleccionado y el foco en la lista de puertos, Supr no abre nada.
- **V3:** con el editor del nombre abierto (F2), Supr borra el texto seleccionado del editor y no abre la confirmación. Escape cancela la edición y el nombre se conserva.
- **V4:** Supr en la tabla y después Delete borran el stream A; queda el B.
- **V5:**
  - En Devices, con el device group A seleccionado y el foco en su tabla, Supr abre "Delete Device Groups" / "Delete the selected device group?", con el foco en Cancel.
  - Return (el botón por defecto) conserva el device group.
  - Supr y después Delete lo borran; queda el B.
- **V6:**
  - File → Delete Port Group abre "Delete Port Group" / "Delete the port group [127.0.0.1]:7878?", con el texto informativo completo y el foco en Cancel.
  - Escape conserva el port group.
  - Delete lo quita de la lista. La GUI cierra la conexión, y drone sigue vivo y escuchando solo en `127.0.0.1:7878`.
  - La GUI no envió `deleteStream`, `deleteDeviceGroup` ni `startTransmit`: sin Apply, los borrados son locales.
  - El log de la GUI no tiene errores.

**Limitaciones de la prueba:**
- Abierta desde una acción de menú invocada por UIA, la confirmación no se puede leer por UIA: Qt la ejecuta dentro de `Invoke`, como en OST-021.
- Por eso, en V6 el texto se leyó abriendo el menú File por UIA y activando la acción con flechas y Return.
- No se probó la selección múltiple ("Delete the N selected ..."), porque UIA no amplía la selección. La cubre el test.

**Cierre:** GUI cerrada por UIA, drone parado y el puerto 7878 libre.
