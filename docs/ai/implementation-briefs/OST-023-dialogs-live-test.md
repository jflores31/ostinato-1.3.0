# OST-023: prueba en vivo de los diálogos Port Configuration y Stream

- **Plan:** Plan Maestro, Tarea 23 (punto E18 de "Mejoras pendientes"). Ningún diálogo se había probado en vivo: en OST-012b se sustituyeron por una sesión generada.
- **Riesgo (§34.7):** medio. La GUI habla con drone en el loopback, pero no se transmite ni se captura nada: no se pulsa Start ni Capture.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `bf1a03a` (OST-022b y su fila del log). Es el build instalado en `out/live-test/ost023`.
- **No hay implementer:** es una prueba manual y no cambia código. Scout: `general-purpose` con `model: haiku`, solo lectura (mapa de los dos diálogos, de Apply y de lo que UIA puede manejar).
- **Revisión de interfaz:** `qt-development-skills:qt-ui-design` en modo auditoría (sección 5: Critical, Warning, Opportunity), sobre lo que muestran los diálogos en vivo y su `.ui`. Los hallazgos van al plan como pendientes; esta tarea no los corrige.

## Qué se comprueba

1. Port Configuration abre con los valores del puerto, y OK envía `modifyPort` solo con lo cambiado; Cancel no envía nada.
2. Descripción, modo de transmisión, reserva y estadísticas por stream llegan a drone y se ven en la GUI: la reserva como `[usuario] ` delante del puerto (`client/portmodel.cpp:161-162`).
3. El diálogo Stream crea y edita un stream: protocolos, longitud de trama, Stream Control y Packet View. OK lo guarda, y Apply lo lleva a drone (`addStream`/`modifyStream`/`build`).
4. La validación avisa antes de guardar un stream que no cabe en su trama (`common/streambase.cpp:724-731`), con No como respuesta por defecto (`client/streamconfigdialog.cpp:1255-1263`).
5. Lo que el scout señaló sin comprobar:
   - una longitud por debajo de 64 que el validador deja a medias (`QIntValidator` 64..16384, `client/streamconfigdialog.cpp:322-324`) se guarda sin aviso de rango (`:1100-1102`);
   - Random con mínimo mayor que máximo no se rechaza.

## Qué dice el código (scout, comprobado por Opus)

- **Port Configuration:**
  - la acción `actionPort_Configuration` está en el menú File (`client/mainwindow.cpp:141-142`, `client/portswindow.cpp:80`) y también en la activación de la lista de puertos (`client/portswindow.cpp:127-128`);
  - abre con `dialog.exec()` y, si se acepta, llama a `modifyPort(current.row(), config)` (`client/portswindow.cpp:796-825`).
- **Stream:** New Stream y Edit Stream están en el menú Streams (`client/mainwindow.cpp:144`) y en la activación de la lista de streams (`client/streamswidget.cpp:124-146`). Todas las rutas usan `scd.exec()`.
- **Textos en español:** `client/portconfigdialog.ui` tiene los textos en español desde el baseline (`0b45670`), por ejemplo "Configuración del Puerto" y "Streams Secuenciales". El resto de la GUI está en inglés, y `client/portconfigdialog.cpp:56-67` pone en inglés el texto de la casilla de reserva.
- **Control exclusivo:** queda fuera. En Windows, drone ejecuta `bindconfig.exe` para cambiar los enlaces del adaptador (`server/winpcapport.cpp:105-148`). Es un cambio de sistema, y la instalación no trae ese programa.

## Cómo se maneja la GUI

- **UIA:** Select, Invoke, Toggle, SetValue, ExpandCollapse y `WindowPattern.Close`, con el helper del scratchpad (`ost023\uia.ps1`).
- **El obstáculo:**
  - Qt ejecuta una acción de menú dentro de la propia llamada `Invoke` de UIA;
  - con un diálogo modal (`exec()`), el proceso deja de responder a UIA hasta que el diálogo se cierra (OST-012b, OST-021);
  - ninguno de los dos diálogos tiene un botón que lo abra.
- **Cómo se evita, solo con permiso del usuario:**
  - abrir el menú con ExpandCollapse de UIA y elegir la entrada con mensajes de teclado (`PostMessage` de `WM_KEYDOWN`/`WM_KEYUP`: flechas y Enter) enviados a las ventanas de `ostinato.exe`, identificadas por su proceso;
  - un mensaje así va a esa ventana y no a la que esté delante, así que no depende del foco ni puede llegar a otra aplicación (AnyDesk);
  - el diálogo se abre entonces desde el bucle de eventos normal, y UIA sigue funcionando dentro de él.
- **Sin ese permiso:** solo se prueba lo que no necesita abrir los diálogos, y la tarea queda BLOCKED en lo demás.

## Montaje (bloque 0)

- **Instalación:** `out/live-test/ost023`, con `cmake --install` desde el build de `bf1a03a`.
- **`bin/drone.ini`:** `[PortList]` con `Include=Adapter for loopback traffic capture`.
- **`bin/ostinato.ini`:** modo portable, con `User=ost023` para no mostrar el usuario del sistema al reservar.
- **Arranque:** `ostinato.exe -d`, con `QT_FORCE_STDERR_LOGGING=1` y stderr a `out/live-test/gui-ost023-1.log`. La GUI arranca su drone en `127.0.0.1:7878` con el token automático.
- **Comprobaciones antes de empezar:**
  - la lista de puertos tiene un solo puerto, el del loopback;
  - no hay streams;
  - nada transmite.

## Bloque A: Port Configuration

1. Seleccionar el puerto 0 y abrir Port Configuration. Leer los valores del diálogo (descripción, modo, reserva, estadísticas) y sus nombres accesibles.
2. Descripción "OST-023 loopback", modo Interleaved, OK. Esperado:
   - `modifyPort` en el log, con `user_description` y `transmit_mode`;
   - la ventana vuelve a activarse tras el ack (`client/portgroup.cpp:1020-1021`, `:1044`);
   - al reabrir, salen los valores nuevos.
3. Reservar (casilla de reserva) y OK. Esperado: `user_name: "ost023"` en `modifyPort` y `[ost023] ` delante del puerto en la lista.
4. Quitar la reserva y OK. Esperado: desaparece el prefijo.
5. Cambiar la descripción y pulsar Cancel. Esperado: ningún `modifyPort`.
6. Volver al modo Sequential y a la descripción vacía, OK.

## Bloque B: Stream

1. Streams → New Stream. Leer las pestañas, la selección de protocolos y los nombres accesibles.
2. Nombre "ost023-udp"; protocolos Mac, Ethernet II, IPv4, UDP y Pattern; longitud Fixed 128.
3. Pestaña Protocol Data: hay una página por protocolo.
4. Stream Control: Packets, 10 paquetes, 10 paquetes/s, después Stop.
5. Pestaña Packet View: el árbol y el volcado hexadecimal muestran la trama.
6. OK. Esperado:
   - el stream sale en la lista con su nombre y Goto "Stop";
   - la pista dice "Configuration has changed - click Apply".
7. Apply. Esperado: `addStream`, `modifyStream` y `build` con `Ack`, y la pista desaparece.
8. Edit Stream: se conservan el nombre, los 128 bytes, los 10 paquetes, los 10 paquetes/s y Stop.
9. **Validación:**
   - longitud Fixed 64 con IPv6 y TCP: no cabe con la FCS. OK debe dar el aviso con No por defecto; No deja el diálogo abierto;
   - después, Cancel. El stream no cambia.
10. **Longitud a medias:** "10" en la longitud y OK. Se anota qué pasa (aviso o no); después, No o Cancel.
11. **Random con mínimo 256 y máximo 64:** se anota si OK lo acepta; después, Cancel.
12. Borrar el stream (Streams → Delete Stream) y Apply. Esperado: `deleteStream` y `build`.

## Cierre (bloque C)

- **GUI:** se cierra con `WindowPattern.Close`, lo que para también su drone.
- **Sin restos:** ningún proceso de `ostinato.exe` ni `drone.exe`, y el puerto 7878 libre.
- **Logs:**
  - sin errores, avisos ni fallos de la GUI;
  - el token sale como `<redacted>`;
  - `TxStats` sin ningún paquete enviado.

## Criterios de aceptación

- [x] Bloques A y B hechos, o su paso BLOCKED con el motivo (B10, ver "Resultados").
- [x] Cada paso "Esperado" con su evidencia del log o de UIA.
- [x] Ningún paquete enviado ni capturado; drone solo en el loopback.
- [x] Auditoría de `qt-ui-design` con sus hallazgos clasificados y llevados al plan.
- [x] Sin restos al acabar.

## Riesgos y rollback

- **Un diálogo bloquea UIA:** se cierra la GUI con `Stop-Process` sin aplicar nada; drone se para con ella.
- **Mensajes de teclado:** solo van a ventanas del proceso `ostinato.exe`. Se usan flechas, Enter y Escape, nunca texto (los campos se rellenan con SetValue).
- **Rollback:** no cambia código. La instalación y los logs están en `out/`, fuera de git.

## Aprobaciones

- Aprobación del usuario: la prueba, "Sigue con las pruebas y continúa con la siguiente tarea" (2026-12-06). Los mensajes de teclado dirigidos: "Sí, dirigidos (Recomendado)" (2026-12-06).

## Resultados

Ejecutado el 2026-12-06, de 12:26 a 12:47, con el build de `bf1a03a` instalado en `out/live-test/ost023`, en modo portable. El log de la GUI (`-d`) es `out/live-test/gui-ost023-1.log`, con 4083 líneas, fuera de git. Los números de línea de abajo son de ese log.

### Cómo se manejó la GUI
- **Quién:** el usuario siguió la prueba en remoto, y Opus manejó la GUI.
- **Con qué:**
  - patrones de UIA;
  - mensajes de teclado dirigidos (Down, Up y Return por `PostMessage`) a ventanas de `ostinato.exe`, aprobados con "Sí, dirigidos (Recomendado)".

  Nunca se escribió texto con el teclado: los campos se rellenaron con `ValuePattern.SetValue`.
- **Cómo se abrió cada diálogo,** siempre desde el bucle de eventos, así que UIA siguió funcionando dentro:
  - Port Configuration, con Return en la lista de puertos;
  - New Stream, con el menú Streams abierto por UIA más Down y Return;
  - Edit Stream, con Return en la lista de streams.
- **Combos:** se abren con ExpandCollapse de UIA y se eligen con flechas y Return enviados al diálogo. `SelectionItem.Select` marca la entrada pero no cambia el valor.
- **Peculiaridades de UIA:**
  - `SelectionItem.Select` en una fila no fija el índice actual de la vista;
  - al cerrarse Port Configuration, la lista de puertos pierde el foco, así que hay que hacer `SetFocus` antes de Return;
  - un Invoke de OK se perdió una vez, y se repitió tras comprobar que el diálogo seguía abierto.

### Bloque 0
- Un solo puerto, "Port 0: if0" (el loopback), sin streams y sin nada transmitiendo.
- drone escuchaba en `127.0.0.1:7878` con el token automático (línea 35); el log lo muestra como `auth_token: "<redacted>"` (línea 54).

### Bloque A: Port Configuration
| Paso | Resultado | Evidencia |
|---|---|---|
| A1 | PASS. "Configuración del Puerto" con la descripción vacía, Sequential, sin reserva, y Exclusive y Stream Statistics desactivadas | UIA |
| A2 | PASS. `modifyPort` con `transmit_mode: kInterleavedTransmit` y `user_description: "OST-023 loopback"`, Ack, y `build` Ack. El puerto pasa a "Port 0: if0 (OST-023 loopback)", y al reabrir se ven los valores nuevos | líneas 291-299 y 320-329; UIA |
| A3 | PASS. `modifyPort` solo con `user_name: "ost023"`. El puerto pasa a "Port 0: if0 [ost023] (OST-023 loopback)" | líneas 409-416; UIA |
| A4 | PASS. El diálogo dice "Reserved by: me (ost023)" y "Reserve (uncheck to unreserve)". `modifyPort` con `user_name: ""`, y el prefijo desaparece | líneas 524-531; UIA |
| A5 | PASS. Cancel no envía nada: no hay `modifyPort` entre las líneas 524 y 641, y la descripción no cambia | log |
| A6 | PASS. `modifyPort` con `kSequentialTransmit`, `is_tracking_stream_stats: true` y `user_description: ""`. Stream Statistics se quedó activada hasta el cierre | líneas 641-650 |

### Bloque B: Stream
| Paso | Resultado |
|---|---|
| B1 | PASS. "Add Stream" tiene 5 pestañas (Protocol Selection, Protocol Data, Variable Fields, Stream Control y Packet View), el nombre, Enabled, la longitud Fixed 64, y Prev y Next desactivados. Protocolos por defecto: Mac, sin trama y Pattern |
| B2 | PASS. Ethernet II habilita IPv4, e IPv4 habilita UDP. Nombre "ost023-udp" y Fixed 128 |
| B3 | PASS. Protocol Data tiene una página por protocolo: Media Access Protocol, Ethernet II, Internet Protocol ver 4, User Datagram Protocol y Payload Data. Las dos MAC pasaron de Resolve a Fixed, porque con Resolve el build falla en el loopback (OST-012b) |
| B4 | PASS. Packets, 10 paquetes, 10 paquetes/s y Stop. Bits/s se recalcula a "11,840", el IPG vale 0.100000000 y Continuous queda desactivado |
| B5 | PASS. El árbol de Packet View tiene MAC, Eth II, IPv4, UDP y DATA. UIA no expone el volcado hexadecimal, solo el árbol |
| B6 | PASS. OK da primero el aviso de preflight ("We found possible problems with this stream": MAC 00:00:00:00:00:00 e IP 0.0.0.0, "Ignore?"), con No por defecto. Con Yes, el stream sale en la lista con Enabled, "ost023-udp" y Goto "Stop", y la pista dice "Configuration has changed - click Apply to activate the changes" |
| B7 | PASS. Todas con Ack: `addStream` (línea 1966); `modifyStream` (2118) con `name: "ost023-udp"`, `is_enabled: true`, `e_fl_fixed`, `frame_len: 128`, `num_packets: 10`, `packets_per_sec: 10`, `next: e_nw_stop`, las MAC en `e_mm_fixed` y los protocolos 100, 200, 301 y 401; `resolveDeviceNeighbors`; y `build` (2379). La pista no desaparece: pasa a "Configuration activated - click ￼ to transmit packets". El icono de transmitir va en línea, y UIA lo lee como el carácter U+FFFC |
| B8 | PASS. "Edit Stream [ost023-udp]" se abre en la última pestaña usada (Packet View). Conserva Fixed 128, Mac, IPv4, UDP, Pattern, Packets, 10 paquetes, 10.0000 paquetes/s y Stop |
| B9 | PASS. Con IPv6, TCP y Fixed 64, el aviso añade "One or more frames may be truncated - frame length should be at least 78", con No por defecto. No deja el diálogo abierto |
| B10 | BLOCKED por teclado. `ValuePattern.SetValue("10")` no cambia el campo, que sigue en 64: el validador (64 a 16384) no acepta ese valor intermedio. Escribirlo exige teclas de texto, que no están aprobadas. Queda sin probar si OK guarda un valor intermedio; el código no comprueba ni `isOk` ni el rango (`client/streamconfigdialog.cpp:1100-1102`) |
| B11 | Hallazgo. OK acepta Random con mínimo 256 y máximo 64. El aviso solo nombra las MAC e IP a cero: no avisa del truncado, aunque el máximo (64) es menor que 78. Con No y Cancel no sale ningún `modifyStream`, y al reabrirlo el stream sigue en Fixed 128 con IPv4 y UDP |
| B12 | PASS. Delete Stream, que no pide confirmación, vacía la lista, y la pista dice "Configuration has changed...". Con Apply, `deleteStream` (línea 3954) y `build` (4029) responden Ack, y la pista queda en "Configuration activated" |

### Bloque C
- **Cierre:** la GUI se cerró con `WindowPattern.Close`. No quedó ningún proceso `ostinato.exe` ni `drone.exe`, y nada escucha en 7878.
- **Log:**
  - no hay ningún aviso, error ni fallo;
  - el token solo sale como `<redacted>` (línea 54);
  - no hay ninguna llamada `startTransmit` ni `startCapture`.
- **Paquetes enviados:** la GUI no escribe en el log las respuestas de `getStats`. Port Statistics, leída durante la prueba, daba Sent Frames 0.

### Hallazgos de código (van al plan)
1. **División entre cero en `StreamBase::frameLen()`** (`common/streambase.cpp:229-234`). Con Increment o Decrement y `frame_len_min = frame_len_max + 1`, calcula `streamIndex % 0`.
   - Nadie valida esos campos: ni el diálogo ni drone (solo se leen en `common/streambase.cpp`).
   - drone construye los paquetes con esa misma función, así que un cliente puede tumbar drone.
   - Random ya tiene la guarda `range > 0` (`:247-249`).
   - No se probó en vivo.
2. **Mínimo mayor que máximo.** `frameSizeVariableCount()` devuelve 0 o un número negativo (`common/streambase.cpp:493`), y `preflightCheck()` no revisa ninguna trama (`:696-698`): por eso no avisa en B11. En Increment o Decrement, con el mínimo mayor que el máximo + 1, salen longitudes fuera del rango.
3. **OK guarda la longitud sin comprobarla:** `storeCurrentStream` no mira `isOk` ni el rango (`client/streamconfigdialog.cpp:1100-1102`).
4. **El mensaje de Apply no se cierra si no hay conexión** (comprobado en el código, sin reproducir). `PortGroup::when_configApply()` vuelve sin emitir `applyFinished` (`client/portgroup.cpp:593-594`), y `applyMsg_` solo se oculta con esa señal (`client/portswindow.cpp:591-594`).

## Auditoría de interfaz (`qt-ui-design`, sección 5)

**Contexto:** escritorio Windows, estilo Fusion con los temas QSS, a unos 60 cm, con teclado y ratón; textos en inglés con una parte en español. La base es lo que mostraron los diálogos en vivo, más su `.ui`.

**Critical** (WCAG 2.2 o una regla básica):
1. **Nombres accesibles repetidos** (1.3.1 y 4.1.2):
   - las cuatro piezas de la longitud (`cmbPktLenMode`, `lePktLenMin`, `lePktLen` y `lePktLenMax`) se llaman todas "Frame Length (including FCS)";
   - `lePacketsPerSec` y `leBitsPerSec` se llaman las dos "Rate".

   Un lector de pantalla no distingue el mínimo del valor ni del máximo, ni los paquetes/s de los bits/s.
2. **Campos sin nombre accesible:** los de la rejilla de MAC, en la página Media Access Protocol (B3).
3. **Icono sin texto alternativo** (1.1.1): la pista de Apply lleva el icono de transmitir como imagen en línea, y UIA la lee "click ￼ to transmit packets".

**Warning:**
4. **Port Configuration mezcla español e inglés.** Tiene textos en español desde el baseline `0b45670` ("Configuración del Puerto", "Streams Secuenciales", en `client/portconfigdialog.ui`), pero `client/portconfigdialog.cpp:56-67` y el resto de la GUI están en inglés.
5. **El aviso de preflight no se entiende de un vistazo** (`client/streamconfigdialog.cpp:1255-1263`):
   - "Ignore?" con Yes y No obliga a releer para saber cuál guarda; botones con verbo, como "Save anyway" y "Go back", lo evitan;
   - el título "Preflight Check" no pasa por `tr()`.

   Que No sea el botón por defecto está bien: previene el error.
6. **El aviso sale siempre con los valores por defecto.** Un stream nuevo trae las MAC en Resolve, que en el loopback hace fallar el build, o, si se pasan a Fixed, las MAC e IP a cero. El aviso sale siempre y pierde fuerza.
7. **Falta validación:**
   - Random, Increment y Decrement aceptan un mínimo mayor que el máximo sin avisar (B11);
   - el validador deja estados intermedios que OK guardaría sin comprobar el rango.

   Se puede validar al salir del campo y desactivar OK con el motivo junto al campo.
8. **Borrar no pide confirmación:** Delete Stream borra sin confirmar y sin deshacer. Lo atenúa que el borrado no llega a drone hasta Apply.

**Opportunity:**
9. **Edit Stream se abre en la última pestaña usada** (`lastTopLevelTabIndex`, `client/streamconfigdialog.cpp:44, 222, 1331`). Va bien para repetir un cambio, pero al editar otro stream no se ven primero el nombre y los protocolos.
10. **No se ve qué tasa manda.** Bits/s (`leBitsPerSec`) solo se recalcula con `textEdited` y no se guarda.
11. **El volcado hexadecimal de Packet View no es accesible:** UIA solo ve el árbol.

**Lista de escritorio:**
- **Animaciones:** no hay.
- **Tipografía:** la del tema, al tamaño del sistema.
- **Teclado:** se llegó a todo con el teclado (pestañas, combos y Return en las listas); fallan los nombres (puntos 1 y 2).
- **Color:** la pista no depende del color.
- **Localización:** textos fijos, con la mezcla de idiomas del punto 4.
- **IA:** no hay.

## Veredicto

PASS, con B10 BLOCKED por teclado (no hay permiso para teclas de texto) y el hallazgo de B11.

- **Port Configuration y Stream funcionan en vivo:**
  - lo que se cambia llega a drone;
  - Cancel no envía nada;
  - la validación avisa con No por defecto.
- **Hallazgos para el plan:**
  - de código: la división entre cero de `frameLen()` y los otros tres de arriba;
  - de interfaz: los 11 puntos de la auditoría.
