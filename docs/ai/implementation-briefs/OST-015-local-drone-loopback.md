# Brief de implementación — OST-015: el drone que arranca la GUI escucha solo en 127.0.0.1

- **Plan:** Plan Maestro, "Cierre de la Fase 1", Tarea 15 (Review Focus 9).
- **Riesgo (§34.7):** medio. Cambia el comportamiento por defecto del drone local y lo que hace drone con una dirección no válida. No hay dependencias nuevas, ni cambios de protocolo, ni tráfico: la comprobación manual solo escucha en direcciones de loopback.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `ffd8e1b`.

## Objetivo
1. El drone que arranca la GUI escucha solo en `127.0.0.1:7878`, aunque `drone.ini` diga otra cosa.
2. drone acepta `-a <dirección>`, que gana a `RpcServer/Address`.
3. `localhost` (sin distinguir mayúsculas) vale `127.0.0.1`. Cualquier otro texto que no sea una dirección IP hace que drone no arranque, con un mensaje en stderr y código de salida 1, en vez de escuchar en todas las interfaces.
4. Un drone arrancado a mano sin `-a` ni `RpcServer/Address` sigue como upstream: todas las interfaces.

## Comportamiento actual (evidencia del scout, comprobada por Opus)
- **La GUI arranca drone sin argumentos** (`client/mainwindow.cpp:102`, `localServer_->start(serverApp, QStringList())`) y se conecta a `127.0.0.1:7878` (`client/portgroup.h:38`, `:80-81`). No arranca drone con `-c` (`client/params.cpp:50`, `:67-68`).
- **La dirección de escucha** (`server/drone.cpp:61-73`):
  - se lee de `RpcServer/Address` (clave en `server/settings.h:37`);
  - vacía, `QHostAddress::Any`;
  - no válida (también `localhost`), un `qWarning` y `Any`.
- **Opciones de drone** (`server/params.cpp:45-67`):
  - `-d`, `-h`, `-p <port-number>` y `-v`, con `QCommandLineParser` en `ParseAsCompactedShortOptions`;
  - las letras desconocidas van a `processTurboOption`, que siempre devuelve `false` (`server/turbo.cpp:37-40`), así que **la `a` está libre**;
  - una opción no válida imprime el uso y sale con `exit(1)` (`:63-67`).
- **`Params`** (`server/params.h:25-40`) no tiene ningún método `const`. `appParams` está en `server/drone_main.cpp:68`.
- **`main()` de drone** (`server/drone_main.cpp:80-169`):
  - `parseCommandLine` (`:93`);
  - en Release sin `-d`, instala `NoMsgHandler`, que descarta todo salvo `QtFatalMsg` (`:98-101`, `:171-179`). Por eso un `qWarning` nuevo no se vería: el mensaje debe ir con `fprintf(stderr, ...)`, como `rpc/rpcserver.cpp:56-58`;
  - crea `appSettings` (`:106-117`; `bin/drone.ini` si existe, modo portable) antes de `drone->init()` (`:129`);
  - si `init()` devuelve `false`, sale con 1 (`:129-133`, `:168`).
- **`RpcServer::registerService`** (`rpc/rpcserver.h:43-44`, `rpc/rpcserver.cpp:40-61`) recibe la `QHostAddress` y hace `listen`.
- **El launcher `Drone.exe`** reenvía los argumentos tal cual a `bin\drone.exe` (`launcher/launcher.cpp:63-82`, `:111`), así que `Drone.exe -a ...` funciona sin cambios.
- **`tests/tst_droneparams.cpp`** ya compila `server/params.cpp`, con 4 slots (`defaults`, `logsAndPort`, `attachedPortValue`, `positionalArguments`) y `QTEST_APPLESS_MAIN`. En `tests/CMakeLists.txt:106-113` enlaza `ostversion ostpcap Qt6::Core`, sin `Qt6::Network`. Corre también en la CI de Linux.
- **Documentación que describe lo de hoy:**
  - `README.md:34`, el aviso de seguridad: "By default it listens on all interfaces, and so does the drone that `Ostinato.exe` starts ... An invalid address, also a name such as `localhost`, makes drone listen on all interfaces with only a warning in the log.";
  - `docs/next/SECURITY_MODEL.md:26`, `:29`, `:55`, `:57`, y la guía de `:61-70`.
- **Qt** (documentación de `QHostAddress`, 6.11; la 6.12 no tiene la página en el índice de qt-docs): `bool setAddress(const QString &)` devuelve `true` y fija la dirección si puede leerla; si no, `false`. Solo lee literales IPv4 e IPv6, no nombres.

## Comportamiento deseado

1. **`server/rpclisten.h` (nuevo, solo cabecera, con la cabecera GPL del repo, como `client/themedlogo.h`):**

   ```cpp
   // Address drone listens on: the -a option wins over RpcServer/Address;
   // both empty means all interfaces and "localhost" means 127.0.0.1.
   // Returns false, leaving *address unchanged, if the text chosen is
   // neither "localhost" nor an IPv4 or IPv6 address.
   inline bool rpcListenAddress(const QString &cmdLine, const QString &ini,
                                QHostAddress *address);
   ```

   - El texto elegido es `cmdLine` si no está vacío; si no, `ini`.
   - Texto vacío: `*address = QHostAddress::Any`, `true`.
   - `localhost`, sin distinguir mayúsculas (`QString::compare(..., Qt::CaseInsensitive)`): `*address = QHostAddress::LocalHost` (127.0.0.1), `true`. Es la dirección a la que se conecta la GUI (`client/portgroup.h:80`). No se resuelve ningún nombre: ni DNS ni el archivo `hosts`.
   - Si no, `QHostAddress::setAddress(texto)`. Si lee la dirección, la copia en `*address` y devuelve `true`; si no, `false` sin tocar `*address`.
   - **Un `-a` no válido no cae a la INI:** devuelve `false` aunque la INI sea válida.

2. **`server/params.h` y `server/params.cpp`:**
   - Opción `a` con valor `"address"`, junto a las demás.
   - Miembro `QString rpcServerAddress_`, vacío por defecto, y `QString rpcServerAddress() const`, que devuelve el valor de `-a` o vacío.
   - El uso pasa a `"usage: %s [-dhv] [-a <address>] [-p <port-number>]\n"`.
   - Nada más cambia: ni el resto de opciones, ni el valor devuelto (`optionNames().size() + args_.size()`), ni los `exit()`.

3. **`server/drone.cpp`, `Drone::init()` (`:59-85`):**
   - Sustituye `:61-63` y `:69-73` por una llamada a `rpcListenAddress(appParams.rpcServerAddress(), appSettings->value(kRpcServerAddress).toString(), &address)`.
   - Si devuelve `false`:
     - escribe en stderr, con `fprintf` y `fflush`, `Invalid listen address <%s> given by %s: use an IP address such as 127.0.0.1, or localhost\n`. El primer `%s` es el texto elegido y el segundo, `-a` o `RpcServer/Address`;
     - devuelve `false` (drone sale con 1).
   - Se quedan como están `qRegisterMetaType`, el `Q_ASSERT(rpcServer)`, `registerService` y el `connect`.

4. **`client/mainwindow.cpp:102`:** `localServer_->start(serverApp, {"-a", "127.0.0.1"});`, con un comentario de una línea: la GUI solo habla con su drone por el loopback (`client/portgroup.h:80`), así que nadie más debe poder alcanzarlo, y `-a` gana a `drone.ini`.

5. **`README.md:34`, el aviso de seguridad.** Reescribirlo para que diga, en inglés y con el estilo del README:
   - el drone que arranca `Ostinato.exe` escucha solo en `127.0.0.1` (`-a 127.0.0.1`) e ignora `RpcServer/Address`;
   - `Drone.exe` (o `drone.exe` a mano), para controlar el PC desde otro, escucha por defecto en todas las interfaces: cualquiera que alcance TCP 7878 puede enviar y capturar paquetes;
   - se limita con `-a <address>` o con `Address=` en `[RpcServer]` de `drone.ini`, y `-a` gana; se conserva la frase de dónde lee drone su `drone.ini`;
   - `localhost` vale `127.0.0.1`; cualquier otro texto que no sea una dirección IP, también otro nombre de equipo, hace que drone no arranque y lo diga en la consola;
   - se conservan "Do not expose the port to untrusted networks" y el enlace al modelo de seguridad.

6. **`docs/next/SECURITY_MODEL.md`:**
   - `:26`: la dirección sale de `-a` o de `RpcServer/Address`; por defecto, todas las interfaces solo para un drone arrancado a mano; una dirección no válida hace fallar el arranque. Cita `server/rpclisten.h` en lugar de `server/drone.cpp:61-73`.
   - `:29`: la GUI arranca su drone con `-a 127.0.0.1`; columna Phase: "done in OST-015".
   - `:55` y `:57` ("How drone chooses its address"): reescribir con el comportamiento nuevo y la lista de opciones `-a`, `-d`, `-h`, `-p` y `-v`, con citas `ruta:línea` del código nuevo y las marcas **[observed]** / **[documented]** como el resto del documento.
   - La guía "Listen only on the local machine" (`:61-70`): añadir que `-a 127.0.0.1` hace lo mismo sin tocar `drone.ini`, y que el drone que arranca la GUI ya lo hace.

## Alcance permitido
- `server/rpclisten.h` (nuevo)
- `server/params.h`, `server/params.cpp`
- `server/drone.cpp`
- `client/mainwindow.cpp`, solo la línea 102 y su comentario
- `tests/tst_droneparams.cpp`, `tests/CMakeLists.txt` (solo añadir `Qt6::Network` a `LIBS` de `tst_droneparams`)
- `README.md` (solo el aviso de seguridad de la línea 34)
- `docs/next/SECURITY_MODEL.md` (solo las líneas y la guía citadas)

## Fuera de alcance
- `client/mainwindow.cpp:466-515` (`reportLocalServerError` y su texto fijo de 7878): la GUI siempre pasa una dirección válida.
- El `qDebug` de un `listen` fallido en `rpc/rpcserver.cpp:47-49`, que sin `-d` no se ve: se anota como riesgo.
- `client/portgroup.*`, la opción `-p` y el puerto 7878.
- Resolver nombres de equipo: salvo `localhost`, que se trata como texto fijo, un nombre sigue siendo una dirección no válida.
- Los briefs de tareas anteriores (OST-010, OST-012), que describen lo que había entonces.
- `CLAUDE.md` y la skill `ostinato-build-windows`.

## Interfaces y compatibilidad
- **C++/Qt/API:** nuevos `rpcListenAddress()` (`server/rpclisten.h`) y `Params::rpcServerAddress() const`. `Drone::init()` mantiene su firma.
- **Protobuf:** ninguno.
- **Sesiones y PCAP:** ninguno.
- **Windows:** la GUI arranca `bin\drone.exe -a 127.0.0.1`. `Drone.exe` acepta `-a`.
- **Linux:** lo mismo con `drone`. El código no tiene nada propio de una plataforma.
- **Compatibilidad hacia atrás:**
  - El drone de la GUI deja de ser accesible desde otra máquina, aunque `drone.ini` diga `Address=0.0.0.0`. Para uso remoto: `Drone.exe`, a mano.
  - Un `drone.ini` con `Address=localhost` hacía escuchar en todas las interfaces; ahora escucha en `127.0.0.1`, que es lo que pedía.
  - Un `drone.ini` con cualquier otra dirección no válida hacía escuchar en todas las interfaces; ahora drone no arranca. Lo dice en la consola y en el README.
  - Sin `-a` ni `RpcServer/Address`, drone sigue escuchando en todas las interfaces.

## Dependencias y licencia
- **Dependencia nueva o cambiada:** ninguna. `tst_droneparams` enlaza además `Qt6::Network`, que el proyecto ya usa (`server/CMakeLists.txt:67`).
- **Aprobación:** no hace falta por dependencias. Sí por el cambio de comportamiento (ver "Aprobaciones").

## Tests
- **Unitarios** en `tests/tst_droneparams.cpp`:
  - En `defaults`, además: `params.rpcServerAddress()` vacío.
  - Slot nuevo `addressOption`:
    - `parse(params, {"drone", "-a", "127.0.0.1"}) == 1` y `rpcServerAddress() == "127.0.0.1"`;
    - `parse(params, {"drone", "-d", "-a", "::1", "-p", "7879"}) == 3`, con `rpcServerAddress() == "::1"`, logs activos y puerto 7879.
  - Slot nuevo `listenAddress`, con datos. Columnas: `cmdLine` (QString), `ini` (QString), `ok` (bool) y `expected` (QHostAddress). Antes de la llamada, `address` vale el centinela `QHostAddress("203.0.113.7")`. Si `ok` es `false`, debe seguir valiendo el centinela.

    | Fila | `cmdLine` | `ini` | `ok` | `expected` |
    |---|---|---|---|---|
    | `cmdLineWinsOverIni` | `127.0.0.1` | `0.0.0.0` | true | `127.0.0.1` |
    | `bothEmptyIsAny` | (vacío) | (vacío) | true | `QHostAddress::Any` |
    | `iniOnly` | (vacío) | `192.0.2.10` | true | `192.0.2.10` |
    | `iniIpv6Loopback` | (vacío) | `::1` | true | `::1` |
    | `cmdLineInvalid` | `bogus` | (vacío) | false | centinela |
    | `cmdLineInvalidDoesNotFallBack` | `bogus` | `127.0.0.1` | false | centinela |
    | `iniInvalid` | (vacío) | `bogus` | false | centinela |
    | `iniLocalhost` | (vacío) | `localhost` | true | `QHostAddress::LocalHost` |
    | `cmdLineLocalhostAnyCase` | `LocalHost` | `0.0.0.0` | true | `QHostAddress::LocalHost` |
    | `iniOtherHostName` | (vacío) | `myhost` | false | centinela |

- **Regresión:** los 4 slots actuales de `tst_droneparams` y los 19 de ctest.
- **Windows:** build completo y `ctest --preset msvc-release`.
- **Linux:** en WSL, `cmake --build --preset linux-release` y `ctest --preset linux-release`. Si WSL no está disponible, dilo con la salida real.
- **Comprobación manual:** la hace Opus, no tú. Sin tráfico y solo en direcciones de loopback, así que no hay aviso del firewall:
  1. Instalación limpia en `out/live-test/ost015`, con un `bin/drone.ini` que diga `[RpcServer]` `Address=127.0.0.2` y `[PortList]` `Include=Adapter for loopback traffic capture`.
  2. La GUI arranca su drone. `Get-CimInstance Win32_Process` muestra `-a 127.0.0.1` en su línea de órdenes, y `Get-NetTCPConnection -LocalPort 7878` muestra solo `127.0.0.1:7878`, no `127.0.0.2`: `-a` gana a la INI. La GUI se conecta al puerto.
  3. `bin\drone.exe -a bogus` sale con 1 y escribe `Invalid listen address <bogus> given by -a ...`.
  4. Con `Address=localhost` en `drone.ini` y sin `-a`, drone escucha solo en `127.0.0.1:7878`.
  5. Con `Address=myhost` en `drone.ini` y sin `-a`, drone sale con 1 y nombra `RpcServer/Address`.

## Criterios de aceptación
- [x] Antes de implementar, `tst_droneparams` no compila o falla por los casos nuevos (`rpclisten.h` o `rpcServerAddress` no existen). Se muestra la salida.
- [x] Los 10 casos de `listenAddress` y los de `addressOption` pasan, junto con los 4 slots de antes.
- [x] `ctest --preset msvc-release`: 19/19, con la salida real. Ningún aviso de compilación nuevo respecto a la base.
- [x] `ctest --preset linux-release` en WSL en verde, o el motivo real de que no se pudiera.
- [x] `Drone::init()` no conserva ningún camino que escuche en `Any` con una dirección no válida.
- [x] El README y `SECURITY_MODEL.md` describen el comportamiento nuevo, con citas `ruta:línea` que existen. No quedan frases sobre "falls back to Any" que ya no sean ciertas.
- [x] No se modificó ningún archivo fuera del alcance. Archivos en LF y ASCII.
- [x] Comandos de test exactos y resultados reales en el informe.

## Riesgos y rollback
- **Quien usaba el drone de la GUI desde otra máquina** pierde el acceso. Para uso remoto se arranca `Drone.exe`, con `-a` o con `RpcServer/Address`. Lo dice el README.
- **Un `drone.ini` con una dirección no válida** deja de arrancar drone, en vez de escuchar en todas las interfaces. Es lo que pide el plan (Review Focus 9): fallar cerrado.
- **Un `-a` con una dirección válida pero que no es del equipo** (por ejemplo `192.0.2.10`) hace fallar el `listen`, y drone sale con 1. El motivo (`rpc/rpcserver.cpp:47-49`) solo se ve con `-d`. Ya pasaba con `RpcServer/Address`, y se anota.
- **Si se implementara turbo de verdad,** la letra `a` quedaría ocupada.
- **Rollback:** `git revert` del commit de OST-015.

## Aprobaciones
- **Revisión de Opus, 2026-12-05, ronda 1: PASS.**
  - **Diff:** 9 archivos y `server/rpclisten.h` nuevo, todo dentro del alcance. `git diff --check` limpio; los archivos tocados, en LF (`git ls-files --eol`: `w/lf`). Lo añadido en el código y en los tests es ASCII.
  - **Rojo del implementer, antes de implementar:** `cmake --build --preset msvc-release --target tst_droneparams` falló con `tests\tst_droneparams.cpp(3): fatal error C1083: No se puede abrir el archivo incluir: 'rpclisten.h'`.
  - **Verde, ejecutado por Opus tras su corrección:**
    - build completo de Windows sin ningún `warning C`;
    - `tst_droneparams` con `Totals: 17 passed, 0 failed`: los 4 slots de antes, `addressOption` y las 10 filas de `listenAddress`;
    - `ctest --preset msvc-release` 19/19;
    - en WSL, `ctest --preset linux-release` 19/19. Los avisos de GCC salen solo en archivos que este cambio no toca (`client/xtableview.h`, `client/xlistwidget.h`, `client/streamswidget.cpp`).
  - **`qt-cpp-review`:** el linter solo marca `client/mainwindow.cpp:222` (DEP-4, `foreach`), una línea que este cambio no toca. El análisis por dominios lo hizo Opus en línea (el diff tiene unas 100 líneas): no hay ownership, hilos ni modelos afectados; el texto de la dirección va como argumento `%s` de `fprintf`, nunca como formato; no se resuelve ningún nombre.
  - **`ecc:security-review`:** sin bloqueos. Las entradas son la línea de órdenes (el usuario local) y `drone.ini` (quien pueda escribirlo, R-11); una dirección no válida hace fallar el arranque, en vez de escuchar en todas las interfaces.
  - **Corrección de Opus al cerrar:** `server/rpclisten.h` llevaba "Copyright (C) 2026 Srivats P.", que atribuye al autor de upstream un archivo que no escribió. Se quitó, como en los demás archivos nuevos (`server/txpacket.h`, `server/emulparse.h`, `rpc/rpcmsglimit.h`, `client/portstatsdomain.h`), y se ajustaron 2 líneas las citas de `SECURITY_MODEL.md`.
  - **Notas sin bloqueo:**
    - `drone -a ""` (un `-a` vacío explícito) se trata como si no hubiera `-a`: decide `drone.ini`, o todas las interfaces si no dice nada (confianza 60). La GUI nunca lo pasa.
    - `client/themedlogo.h`, que el plan daba como modelo de cabecera, no existe en el worktree.
- Aprobación del usuario: **aprobada el 2026-12-05, con un cambio.** Hacía falta porque cambia el comportamiento por defecto:
  - el drone de la GUI ya no es accesible desde otra máquina;
  - una dirección no válida hace fallar el arranque de drone.

  A la pregunta "¿Apruebas el brief tal como está, o quieres cambiar algo? Por ejemplo, aceptar `localhost` como 127.0.0.1", el usuario respondió: "Acepta el localhost". El brief ya lo incluye.

## Comprobación manual (Opus, 2026-12-05)
- **Montaje:**
  - `cmake --install out/build/msvc-release --prefix out/live-test/ost015`, una carpeta nueva (fuera de git);
  - `bin/drone.ini` con `[PortList]` `Include=Adapter for loopback traffic capture` y la `Address` de cada paso;
  - un `bin/ostinato.ini` vacío, para que la GUI no use el registro.
- **Sin tráfico:** no se creó ningún stream. drone solo escuchó en direcciones de loopback, así que no apareció ningún aviso del firewall.

| Paso | Qué se hizo | Resultado |
|---|---|---|
| 1 | `Address=127.0.0.2`; `ostinato.exe -d` arranca su drone | Línea de órdenes del drone (`Get-CimInstance Win32_Process`): `drone.exe  -a 127.0.0.1`. `Get-NetTCPConnection`: solo `127.0.0.1:7878 Listen`, nada en 127.0.0.2. Log: `Ready to send traffic! Listening on 127.0.0.1:7878 ...`, `connected`, `result: kCompatible`. Una conexión `127.0.0.1` → `127.0.0.1:7878 Established` |
| 2 | File → Exit por UIA | La GUI y su drone se cierran; nadie escucha en 7878 |
| 3 | `bin\drone.exe -a bogus` | Código de salida 1; stderr: `Invalid listen address <bogus> given by -a: use an IP address such as 127.0.0.1, or localhost`; nadie escucha en 7878 |
| 4 | `Address=localhost`, `bin\drone.exe` sin `-a` | `Listening on 127.0.0.1:7878`; solo `127.0.0.1:7878 Listen`. Ctrl+C: `Cleaning up ... done.` |
| 5 | `Address=myhost`, `bin\drone.exe` sin `-a` | Código de salida 1; stderr: `Invalid listen address <myhost> given by RpcServer/Address: ...`; nadie escucha en 7878 |

- **Veredicto: PASS** (Review Focus 9).
