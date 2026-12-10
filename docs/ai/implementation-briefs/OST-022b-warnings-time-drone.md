# Brief de implementación — OST-022b: avisos del compilador, tipos de tiempo, opciones de drone y README

- **Plan:** Ostinato Next Plan Maestro, Tarea 22 ("Correcciones pequeñas"), puntos D14, D15, D16 y E20 de "Mejoras pendientes". La otra mitad de la Tarea 22 es OST-022a (cliente).
- **Riesgo (§34.7):** medio. Toca el bucle de TX de drone (tipo del retardo entre secuencias), el arranque de drone (dirección de escucha) y una clase base de los proxies de estadísticas.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`; base: `8a546e7` (OST-022a y su fila del log).

## Objetivo

1. **D14:** quitar los avisos del compilador que ya existían, sin cambiar el comportamiento.
2. **D15:** una sola `gTicksFreq` para todo drone, y el retardo entre secuencias de paquetes (`usecDelay_`) en 64 bits también en Windows.
3. **D16:** `drone -a ""` es un error (hoy equivale a no dar `-a`), y si drone no puede escuchar lo dice en stderr con el motivo, también sin `-d`.
4. **E20:** el README avisa de que con drone en `-d` una operación grande puede pasar del `CallTimeout`.

## Comportamiento actual (evidencia del scout, comprobada por Opus)

- **D14, avisos:**
  - `client/columnfilterproxymodel.h:52` y `:83` llaman a `invalidateColumnsFilter()`, que Qt 6.12 marca para quedar obsoleta en 6.13: "use beginFilterChange() and endFilterChange(Direction::Rows) instead". La documentación de `endFilterChange` (desde 6.10) pide `Direction::Columns` para los filtros de columnas; `beginFilterChange()` existe desde 6.9 y se llama antes de cambiar el parámetro del filtro. Los cubre `tests/tst_proxyfilters.cpp`.
  - `%d` con un `qsizetype` (GCC): `server/pcaptxthread.cpp:297` (`qDebug("packetSequenceList_.size = %d", packetSequenceList_.size())`) y `rpc/pbrpcchannel.cpp:214` (`qDebug("pendingCallList size = %d", pendingCallList.size())`; lo vio la revisión de OST-022a).
  - `ByteSize()` de protobuf, obsoleta (`PROTOBUF_DEPRECATED_MSG("Please use ByteSizeLong() instead")`, y es `internal::ToIntSize(ByteSizeLong())`): `rpc/rpcconn.cpp:179` y `:259`, y `rpc/pbrpcchannel.cpp:238`.
  - `client/streamconfigdialog.cpp:853-858` (MSVC C4805): `int ret; ret = skipProtocols(level-1); Q_ASSERT(ret == true);`, y `skipProtocols` devuelve `bool` (`client/streamconfigdialog.h:121`).
  - `server/portmanager.cpp:40-44` (MSVC C4273): vuelve a declarar `ConvertInterfaceGuidToLuid` y `ConvertInterfaceLuidToAlias` sin `dllimport`, con el comentario "since they are not defined in ipHlpApi.h". El SDK ya las declara (el aviso lo demuestra, y `server/winhostdevice.cpp:42` las llama sin declararlas). `MyGetProcAddress` (`:46-47`) solo necesita su tipo (`decltype(&function)`).
- **D15, tiempos:**
  - `server/timestamp.h:72`: `static quint64 gTicksFreq;`, una copia por unidad de traducción. Solo la asigna el constructor de `PcapTxThread` (`server/pcaptxthread.cpp:39-41`) y solo la leen `server/pcaptxthread.cpp` (misma unidad) y los tests. Hoy no falla, pero cualquier otro `.cpp` que use `udiffTimeStamp` leería un 0.
  - `server/packetsequence.h:91`: `long usecDelay_;` (32 bits en Windows). Se asigna en `server/pcaptxthread.cpp:122-123` (`repeatDelaySec * long(1e6) + repeatDelayNsec/1000`, en `long`) y `:150-152` (`diff.tv_usec` más `diff.tv_sec*1e6`, un `double` truncado a `long`). Un retardo entre repeticiones de más de 2147 s se desborda (`docs/next/FINDINGS-1.3.0.md:41`). Se usa en `:307` (`%ld`) y `:419` (`qint64 usecs = seq->usecDelay_ + overHead;`).
- **D16, drone:**
  - `server/params.cpp:84-85` guarda el valor de `-a` sin más; `server/rpclisten.h:31` toma la INI si el valor de la línea de órdenes está vacío. Por eso `-a ""` se comporta como si no se diera `-a`: escucha donde diga `RpcServer/Address` o en todas las interfaces.
  - `server/drone.cpp:112-116`: si `registerService` falla, el `qCritical` está comentado y solo `rpc/rpcserver.cpp:47-49` lo registra con `qDebug`, que sin `-d` no se ve (`server/drone_main.cpp:104-107`). drone sale con código 1 sin decir nada. `RpcServer` deriva de `QTcpServer` y tiene `errorString()`.
  - Tests: `tests/tst_droneparams.cpp` (`addressOption`, `listenAddress` con 10 filas).
- **E20:** `README.md:39` explica `CallTimeout` (30 s, 0 lo desactiva), pero no que con drone en `-d` una sesión de 10 000 streams tarda más de 30 s (hallazgo de OST-016).

## Comportamiento deseado

1. **D14:**
   - `setColumnFilter`: `beginFilterChange()` antes de cambiar `columnFilter_` y `endFilterChange(QSortFilterProxyModel::Direction::Columns)` después; `onSourceHeaderDataChanged`: las dos llamadas seguidas. Mismo resultado que hoy.
   - `%lld` con `qlonglong(...)` en `server/pcaptxthread.cpp:297` y en `rpc/pbrpcchannel.cpp:214`.
   - `ByteSizeLong()` en los tres sitios, con la conversión explícita al tipo que use cada sitio y el mismo resultado que hoy.
   - `bool ret` y `Q_ASSERT(ret)` en `client/streamconfigdialog.cpp`.
   - Fuera las dos declaraciones y su comentario de `server/portmanager.cpp`.
2. **D15:**
   - `inline quint64 gTicksFreq = 0;` (variable inline de C++17: una sola para todo el programa).
   - `usecDelay_` pasa a `qint64`, y sus asignaciones se calculan en 64 bits con dos helpers puros nuevos de `server/timestamp.h` (ver "Interfaces"). El `qDebug` de `:307` pasa a `%lld` con `qlonglong`.
3. **D16:**
   - `Params` distingue "no se dio `-a`" de "se dio `-a` vacío". Con `-a ""`, `rpcListenAddress` devuelve false y drone sale con el mensaje de dirección no válida que ya existe ("Invalid listen address <> given by -a ..."), sin usar la INI.
   - Si `registerService` falla, `Drone::init` escribe en stderr (como los demás errores de arranque, con `fflush`) la dirección, el puerto y `rpcServer->errorString()`, y devuelve false.
4. **E20:** una frase en el punto "Unresponsive drone" del README: con drone en `-d` (log de depuración) las operaciones grandes, como aplicar una sesión de 10 000 streams, pueden tardar más de 30 s; para depurar, subir `CallTimeout` o ponerlo a 0.

## Alcance permitido

- `client/columnfilterproxymodel.h`, `client/streamconfigdialog.cpp` (solo `:853-858`).
- `rpc/rpcconn.cpp` (solo las llamadas a `ByteSize()`) y `rpc/pbrpcchannel.cpp` (solo `:214` y la llamada a `ByteSize()`).
- `server/pcaptxthread.cpp` (`:122-123`, `:150-152`, `:297`, `:307`), `server/packetsequence.h` (tipo de `usecDelay_`), `server/timestamp.h`, `server/portmanager.cpp` (`:40-44`).
- `server/params.cpp`, `server/params.h`, `server/rpclisten.h`, `server/drone.cpp` (`Drone::init`).
- `README.md` (el punto de `CallTimeout`).
- `tests/tst_timestamp.cpp` y `tests/tst_droneparams.cpp`.
- Este brief no lo toca el implementer.

## Fuera de alcance

- `ndiffTimeStamp` (rama `USE_NSEC_TIMESTAMP`) y el resto de `pcaptxthread.cpp`.
- `int len = blob->size()` de `rpc/rpcconn.cpp:148` (capturas de más de 2 GiB): se anota para otra tarea.
- Avisos que no estén en la lista de D14.
- Los puntos de OST-022a.

## Interfaces y compatibilidad

- `server/timestamp.h`, fuera de los bloques de plataforma (válidos en todas):

  ```cpp
  // Microseconds in 64 bits of a delay given in seconds and nanoseconds, or
  // as a struct timeval (a long is 32 bits on Windows: past 2147 s it
  // overflowed)
  inline qint64 usecFromSecNsec(qint64 sec, qint64 nsec);
  inline qint64 usecFromTimeval(const struct timeval &tv);
  ```

  `usecFromSecNsec` = `sec * 1000000 + nsec / 1000`; `usecFromTimeval` = `qint64(tv.tv_sec) * 1000000 + tv.tv_usec`.
- `server/params.h`: `std::optional<QString> rpcServerAddress() const;` — `std::nullopt` si no se dio `-a`; el valor (que puede estar vacío) si se dio.
- `server/rpclisten.h`: `bool rpcListenAddress(const std::optional<QString> &cmdLine, const QString &ini, QHostAddress *address);` — si `cmdLine` tiene valor, solo vale él (vacío o no válido: false, sin tocar `*address`); si no, la INI como hoy (vacía: `QHostAddress::Any`).
- El mensaje de dirección no válida de `server/drone.cpp:67-70` decide "-a" o "RpcServer/Address" según si se dio `-a`, no según si está vacío.
- Mensaje nuevo, en inglés como los demás: `Unable to listen on <address> port <port>: <errorString>`.
- Sin cambios de protocolo, de settings ni de formatos.

## Dependencias y licencia

Ninguna nueva.

## Tests

### Unitarios

- **`tests/tst_timestamp.cpp`**, caso nuevo `delayAbove2147s`:
  - `usecFromSecNsec(3000, 500000000) == 3000500000`;
  - `usecFromSecNsec(0, 999) == 0`;
  - `usecFromTimeval({3000, 250}) == 3000000250`.
- **`tests/tst_droneparams.cpp`:**
  - `defaults`: `rpcServerAddress()` sin valor;
  - `addressOption`: con el valor esperado;
  - caso nuevo `emptyAddressOption`: `{"drone", "-a", ""}` da un valor presente y vacío;
  - `listenAddress`: una columna nueva `bool cmdLineGiven` (las filas que hoy pasan `QString()` como línea de órdenes, sin valor) y dos filas nuevas: `cmdLineEmptyGiven` (dada vacía, INI `127.0.0.1` → false, dirección sin tocar) y `cmdLineEmptyGivenNoIni` (dada vacía, INI vacía → false).

### Sin test unitario

- Los avisos de D14 se comprueban en los logs de build: ninguno de los seis aparece (`ByteSize`, `invalidateColumnsFilter` y `%d` en GCC/WSL; C4805 y C4273 en MSVC).
- `gTicksFreq` inline y el mensaje de `registerService`: revisión del diff y la comprobación manual.

### Regresión y comandos

- Todos los tests siguen en verde en Windows y WSL, incluidos `tst_proxyfilters`, `tst_pbrpcchannel` y `tst_rpcserver`.
- Windows: `cmake --build --preset msvc-release` y `ctest --preset msvc-release`. Linux (WSL): `cmake --build --preset linux-release` y `ctest --preset linux-release`.
- Sin avisos nuevos.

### Comprobación manual (la hace Opus; necesita la aprobación del usuario)

drone de una instalación portable en `out/live-test/ost022b`, con `bin/drone.ini` limitado al adaptador de loopback. Sin GUI y sin tráfico.
1. `drone -a ""`: sale con código distinto de 0 y el mensaje de dirección no válida, que nombra `-a`.
2. Con un `TcpListener` de PowerShell ocupando `127.0.0.1:<puerto>`, `drone -a 127.0.0.1 -p <puerto>`: sale con código distinto de 0 y el mensaje `Unable to listen on 127.0.0.1 port <puerto>: ...`.
3. `drone -a 127.0.0.1 -p <puerto libre>` arranca y escucha (se para enseguida).

**Al acabar:** ningún proceso colgado y el puerto libre.

## Criterios de aceptación

- [ ] Los seis avisos de D14 ya no aparecen en los builds de Windows y WSL, y no hay avisos nuevos.
- [ ] `gTicksFreq` es una sola variable y `usecDelay_` es de 64 bits, con los helpers probados.
- [ ] `drone -a ""` sale con error sin usar la INI; un fallo de `listen` se explica en stderr sin `-d`.
- [ ] El README avisa del `CallTimeout` con drone en `-d`.
- [ ] Todos los tests pasan en Windows y en WSL.
- [ ] No se modificó ningún archivo fuera del alcance.
- [ ] El informe trae los comandos exactos, la salida roja antes de implementar y la verde después.

## Riesgos y rollback

- **`beginFilterChange`/`endFilterChange`:** mismo efecto que `invalidateColumnsFilter`; lo vigila `tst_proxyfilters`.
- **`-a ""` pasa a ser un error:** alguien que lo usara para decir "sin dirección" tendrá que quitar la opción; se considera un uso erróneo.
- **Rollback:** revertir el commit de OST-022b.

## Resultados

**Implementer (Sonnet), una ronda:**
- **Rojo** (`cmake --build --preset msvc-release --target tst_timestamp tst_droneparams`):
  - `tests\tst_droneparams.cpp(45): error C2039: "has_value": no es un miembro de "QString"`;
  - `tests\tst_droneparams.cpp(150): error C2664: 'bool rpcListenAddress(const QString &,const QString &,QHostAddress *)': el argumento 1 no puede convertirse de 'const std::optional<QString>' a 'const QString &'`;
  - `tests\tst_timestamp.cpp(201): error C3861: 'usecFromSecNsec': no se encontró el identificador`.
- **Verde:** `ctest --preset msvc-release` 27/27 y, en WSL, `ctest --preset linux-release` 27/27.
- **Decisiones propias:**
  - `int(x->ByteSizeLong())`, porque `len` es `int` en los tres sitios; da el mismo valor que `ByteSize()`;
  - el mensaje nuevo muestra `address.toString()`, que para `Any` sería `::`;
  - `params.cpp` no cambia al leer la opción: `isSet` ya asignaba el valor, y ahora lo guarda en el `std::optional`.

**Revisión de Opus: PASS**
- **Diff leído entero:**
  - 13 archivos del alcance más el README; `git diff --check` limpio; sin datos personales;
  - `usecDelay_` ya llegaba a un `qint64` en `server/pcaptxthread.cpp:418`, y su copia de `:184-185` es entre miembros del mismo tipo;
  - `gTicksFreq` solo la asigna `server/pcaptxthread.cpp:41` y la leen `timestamp.h` y `pcaptxthread.cpp:760`;
  - `rpcServerAddress()` y `rpcListenAddress()` no tienen más llamadores que `server/drone.cpp` y los tests.
- **Ejecutado por Opus:**
  - se tocó la fecha de los 7 archivos de los avisos para forzar su recompilación;
  - build de Windows sin ningún `warning` (recompilados `rpcconn.cpp`, `pbrpcchannel.cpp`, `drone.cpp`, `pcaptxthread.cpp`, `portmanager.cpp` y `streamconfigdialog.cpp`): C4805 y C4273 ya no salen;
  - `ctest --preset msvc-release` 27/27, con `tst_timestamp` 20 passed (1 skipped, el de Linux), `tst_droneparams` 20 passed y `tst_proxyfilters` 7 passed; `delayAbove2147s`, `emptyAddressOption`, `cmdLineEmptyGiven` y `cmdLineEmptyGivenNoIni` en PASS;
  - WSL: build de 36 pasos y `ctest --preset linux-release` 27/27. Ningún aviso en los archivos del alcance, así que `ByteSize`, `invalidateColumnsFilter` y los dos `%d` ya no salen. Los que quedan son anteriores y de otros archivos: `client/streamswidget.cpp:171`, `:215` y `:303`, `client/xtableview.h:88`, `:91`, `:106` y `:134`, y `client/xlistwidget.h:39`. `server/linuxport.cpp` no se recompiló.
- **qt-cpp-review:** en las líneas nuevas el linter solo da `server/params.h:43` PAT-2, un `std::optional` construido por defecto. Esa regla apunta a un falso aviso de GCC que no aparece en este build: se acepta como nit. Los demás avisos (DEP-4, DEP-7 y ERR-6) ya existían.
- **Seguridad:** `-a ""` ya no hace escuchar en la dirección de la INI ni en todas las interfaces. El mensaje nuevo solo da la dirección, el puerto y el `errorString()` del sistema.

**Comprobación manual de drone (2026-12-06), sin GUI y sin tráfico**
- **Montaje:** instalación portable en `out/live-test/ost022b`, con `bin/drone.ini` en `Include=Adapter for loopback traffic capture`; sin `-d`.

1. `drone -a ""`: código de salida 1 y en stderr `Invalid listen address <> given by -a: use an IP address such as 127.0.0.1, or localhost`. **PASS.**
2. Con un `TcpListener` en `127.0.0.1:17901`, `drone -a 127.0.0.1 -p 17901`: código de salida 1 y en stderr `Unable to listen on 127.0.0.1 port 17901: The bound address is already in use`. **PASS.**
3. `drone -a 127.0.0.1 -p 17902`: escribe `Ready to send traffic! Listening on 127.0.0.1:17902 ...` y escucha solo en `127.0.0.1:17902`; se paró enseguida. **PASS.**
- **Cierre:** ningún proceso de drone y ningún listener en 17901 ni 17902; `drone.ini` sigue solo con `PortList`.

## Aprobaciones

- Revisión de Opus: **PASS** (2026-12-06).
- Aprobación del usuario: la tarea, "Sigue con las correcciones" (2026-12-06). La comprobación manual: "Sí, sin tráfico (Recomendado)" (2026-12-06). Sin dependencias, descargas, `sudo`, push ni release.
