# Brief de implementación — OST-507b: registro de lo que pasa en drone

- **Plan:** `docs/superpowers/plans/2026-12-24-ostinato-next-fase4-api-seguridad-protocolos-gui.md`, tarea OST-507b (SEC-005; ADR-0003, mejora 10); [ADR-0006](../../next/ADR-0006-controller.md), decisión 9
- **Riesgo (§34.7):** alto — con el registro encendido, un fallo suyo impide enviar, y una entrada que falte engaña a quien investiga
- **Worktree:** `.claude/worktrees/next-fase4-dd22ba`, rama `JeshuF/next-fase4-dd22ba`, base: el commit de OST-507a

## Objetivo
1. Quien administra drone enciende un registro con una clave en `drone.ini`. Dice quién envió, desde dónde, por qué puerto y motor, qué streams, a qué destinos, cuándo empezó y acabó, y cómo.
2. Con el registro encendido no sale tráfico que no conste: si no se puede escribir, no se envía. Parar siempre se puede.
3. `ostinato-cli audit verify` dice si alguien cambió, quitó o repitió una línea.
4. Sin la clave, drone no cambia nada.

## Comportamiento actual (evidencia)
- No hay registro. Con reservas, drone escribe una línea en stderr por cada una que caduca o le quitan a su dueño (`stopBroken()`, `server/myservice.cpp`); un token erróneo no deja rastro (`server/versioncheck.h`, `checkClientVersion()`).
- **Nadie avisa de que un envío acabó solo:** no hay señal; se ve al preguntar `TrafficBackend::state()`, que con el cerrojo de lectura no cambia nada (`server/pcapbackend.cpp:179`). El temporizador de 1 s de `Drone` (`everySecond()` tras OST-507a) puede hacerlo.
- Un envío se para en cuatro sitios: `stopTransmit()`, `stopBroken()` (reserva y duración), `stopTransmitOnAllPorts()` (el último cliente se va) y `~MyService()`, que borra los puertos. Se arranca en uno, `startTransmit()`, que deja en paz un puerto que ya envía. `waitForEngines()` puede pararlo también, si el motor no arranca a tiempo.
- Cada conexión tiene su hilo (`rpc/rpcserver.cpp:63`), así que dos llamadas de `MyService` corren a la vez y solo las separa el cerrojo de cada puerto. Un cliente sin token puede reconectar sin límite (lo acota OST-507c).
- La dirección del cliente está en `PbRpcController::peer()`; el nombre del dueño de una reserva, en `LeaseTable::holder()`, ya limpio y de 64 caracteres como mucho. El `lease_id` y el token no salen en ningún texto.
- Las tramas se ven una a una justo antes de `appendToPacketList()` (OST-507a, `checkTarget()`). La lista puede venir de la llamada `build`, sin que `startTransmit()` la vuelva a construir.
- `common/` está en `ostproto`, que enlazan drone y `ostinato-cli`. `QCryptographicHash` ya se usa (`rpc/rpctoken.h`), y `QLockFile` con `setStaleLockTime(0)`, también (`server/jobstore.cpp`).

## Comportamiento deseado

### 1. El archivo (`common/auditlog.{h,cpp}`)
```cpp
class AuditLog {
public:
    explicit AuditLog(qint64 maxFileSize = 16 * 1024 * 1024,
                      qint64 minFreeSpace = 500 * 1024 * 1024,
                      std::function<qint64()> nowMs = {});   // monotonic, for the limit per minute
    bool open(const QString &folder, QString *error);
    // false: it was not written, and why
    bool append(const QString &event, const QJsonObject &fields, QString *error = nullptr);
    // For what a client can repeat without sending: 60 a minute of each event
    void appendLimited(const QString &event, const QJsonObject &fields);
    void everySecond();     // writes how many were left out
    struct Check { bool ok = false; int files = 0; qint64 entries = 0; QByteArray lastHash;
                   bool contains = false; QString badFile; qint64 badLine = 0; QString problem;
                   qint64 cutBytes = 0; };
    static Check verify(const QString &folder, const QByteArray &wantedHash = {});
};
```
- **Una entrada, una línea** de JSON en UTF-8: `seq` (1, 2, 3...), `time` (UTC con milisegundos), `event`, sus campos y `prev`, el SHA-256 en hexadecimal de los bytes de la línea anterior sin su salto (64 ceros en la primera). El orden lo da `seq`: un reloj que salta no lo rompe.
- **Archivos** `audit-000001.jsonl`, `audit-000002.jsonl`... Se pasa al siguiente cuando el actual llega a 16 MiB. La cadena y `seq` siguen de uno a otro. drone no borra ninguno.
- **Permisos:** en Linux, la carpeta y los archivos que crea drone, solo para su usuario (0700 y 0600). En Windows heredan los de la carpeta de encima, y `SAFETY.md` lo dice.
- **Una carpeta, un drone:** `QLockFile` en `audit.lock`, con `setStaleLockTime(0)`. El segundo drone no arranca y dice por qué. Probado con Qt 6.12.1 en Windows y Linux: el cerrojo de un drone muerto, o de antes de reiniciar el PC, se recupera solo. No se recupera uno vacío o con ceros (corte de luz en mal momento), ni el del mismo pid en el mismo arranque (un contenedor que se reinicia): el error nombra el archivo y dice que se borre si ningún otro drone usa la carpeta.
- **Cada entrada abre el archivo, que tiene que existir y medir lo que drone dejó.** Si alguien lo borró, lo movió o lo tocó, no se escribe, y por tanto no se envía. Con el archivo siempre abierto, en Linux se seguiría escribiendo en uno ya borrado. Se arregla devolviendo el archivo a su sitio o arrancando drone otra vez, y `audit verify` dirá qué falta. Son pocas entradas: una por arranque y otra por parada.
- **Un archivo ocupado se reintenta** unos 300 ms antes de darlo por fallido: en Windows, otro programa puede tenerlo abierto sin compartir la escritura (Excel, una copia de seguridad). Solo se espera en el primer fallo: mientras siga ocupado, los siguientes fallan enseguida, para no frenar las paradas. `SAFETY.md` dice que se copie el archivo antes de abrirlo.
- **El disco no se llena:** con menos de 500 MB libres (`QStorageInfo`) no se escribe ningún `start` ni nada de `appendLimited()`, y por tanto no se envía. `stop` y `closed` se escriben siempre que quepan: hay uno por cada `start` como mucho. Si el sistema no sabe decir cuánto queda, decide la escritura.
- **Al abrir** se lee solo la última línea, para seguir la cadena. Una línea a medias al final (corte de luz, disco lleno) se quita, y `opened` dice cuántos bytes en `cut_bytes`. Una última línea completa que no se entiende impide arrancar, con el comando de `audit verify` en el texto.
- **Un fallo al escribir** deja el archivo como estaba (`resize()`), o no se escribe más hasta que se pueda. La siguiente entrada que sí se escribe lleva `lost`, cuántas faltan. En stderr, una línea al empezar a fallar y otra al volver, no una por intento.
- **Llega al sistema en cada entrada** (sin búfer de Qt), así que sobrevive a una caída de drone. No se fuerza al disco (`fsync`): un corte de luz puede llevarse las últimas, y `SAFETY.md` lo dice.
- **Límites:** `opened`, `start`, `stop` y `closed` se escriben siempre, con `append()`. Todos los demás van con `appendLimited()`, también las reservas, que un cliente puede pedir y soltar sin fin: 60 entradas por minuto de cada evento; las que sobran se cuentan y salen en una sola, con `skipped`. Los textos, 300 caracteres. Una línea de más de 64 KiB no es del registro.

### 2. Qué se apunta
| `event` | Cuándo | Campos |
|---|---|---|
| `opened`, `closed` | drone arranca y se cierra bien | `version`; `cut_bytes` si quitó algo |
| `start` | **antes** de arrancar un puerto | `port`, `port_name`, `engine`, `client` (dirección y puerto), `owner` si tiene la reserva, `mode` (`sequential` o `interleaved`), `streams` (cuántos activados), `streams_sha256`, `first_target`, `targets` (cuántos distintos), `more_targets`, `non_ip` y `unreadable` (cuántas tramas distintas) |
| `stop` | ese envío acabó | `port`, `result`, `client` si lo paró alguien, `error` si falló |
| `refused` | un `startTransmit` negado, por lo que sea | `port`, `client`, `reason` |
| `lease`, `lease_released`, `lease_expired`, `lease_taken` | reservas | `ports`, `owner`, `client`; el plazo en `lease` |
| `auth_failed` | token erróneo o sin token | `client` |
| `capture_start`, `capture_read` | un cliente empieza una captura, o la descarga | `port`, `client`; `owner` si otro tiene la reserva |

- **`result` de `stop`:** `completed` (acabó solo), `stopped` (un cliente), `failed`, `limit` (`Safety/MaxDuration`), `lease_expired`, `lease_taken`, `last_client` y `drone_exit`.
- **Dos cambios sobre el plan:** `limit_stop` pasa a ser un `stop` con `"result": "limit"`, para que cada envío tenga un `start` y un `stop`, siempre los mismos; y se añaden `opened`, `closed` y `lease_released`, sin los que un `start` suelto o una reserva que desaparece no se sabrían leer.
- **`streams_sha256`:** el de un `StreamConfigList` con los streams activados, en el orden de envío y serializado de forma determinista. Dos envíos iguales dan el mismo con la misma versión de drone; entre versiones, no se promete.
- **Los destinos** se apuntan al construir la lista, con la misma lectura de tramas que OST-507a: el exterior de cada trama distinta, hasta 10 000 (`more_targets` si hay más). Un puerto de un motor externo, o que no es Ethernet, da `null`: drone no ve o no sabe leer sus tramas.
- **`unreadable`** cuenta las tramas que `checkTarget()` da como `Truncated` (5 etiquetas VLAN, una versión de IP que no coincide con el EtherType). Sin `Safety/AllowedTargets` esas tramas salen, así que `start` tiene que decir que hay destinos que no conoce.
- **Nunca** un token, un `lease_id` ni el contenido de una trama. Los textos de la red van como cadenas JSON: no pueden fingir otra línea.
- **No se apunta** cada renovación de una reserva, cada lectura, ni un cambio negado que no es un arranque. Tampoco lo que mandan los dispositivos emulados (ARP, NDP, ping): no es un envío de streams, igual que en OST-507a. `SAFETY.md` lo dice.
- **Las capturas** se apuntan porque cualquier cliente puede descargar la que hizo otro (`MyService::getCaptureBuffer()`), y eso es leer tráfico ajeno. Van por `appendLimited()` y no se impiden si no se pueden escribir. `capture_start` solo cuando la captura no estaba ya en marcha. Nunca su contenido ni su tamaño. Parar una captura no se apunta.
- **`closed` falta** cuando drone no se cierra por las buenas. En Windows pasa siempre con el drone que arranca la GUI, porque lo mata al salir (`client/mainwindow.cpp:227`). No es señal de nada raro.

### 3. Dónde se escribe (`server/myservice.cpp`)
- `MyService::setAuditLog(std::unique_ptr<AuditLog>)`, antes de escuchar. Sin él, ninguna función nueva hace nada.
- **`start`, con el cerrojo de escritura del puerto,** tras `prepare()` y antes de `backend->start()`. Si no se escribe, el puerto no arranca: `Port 1: the audit log cannot be written (<motivo>): nothing is sent`. El motivo que llega al cliente no lleva rutas, como `agentJson()`; la ruta, solo en stderr. Si después el arranque falla, `stop` con `failed`.
- **`stop`:** cada puerto guarda si tiene un `start` sin cerrar. Una sola función lo cierra cuando `state()` ya no es `Preparing`, `Running` ni `Stopping`. La llaman, con su motivo, los sitios que paran, `everySecond()` para lo que acabó solo (hasta 1 s tarde) y `startTransmit()` antes de otro `start`. Antes de parar se mira si ya había acabado: no se le atribuye a quien llegó tarde.
- **Parar no depende del registro:** si `stop` no se puede escribir, el puerto se para igual, y la entrada cuenta en `lost`.
- `~MyService()`, con registro, para los puertos (`drone_exit`) y escribe `closed`.
- **Cerrojos:** el del puerto primero y el del registro después, que es suyo y no llama a nadie.

### 4. `drone.ini`
- `Audit/Folder`: absoluta, o relativa a la carpeta de `drone.ini`, como el certificado. Se crea si no existe.
- Vacía, una clave desconocida del grupo `Audit/`, o una carpeta donde no se puede escribir: drone no arranca y lo dice. La lectura estricta del grupo es la de `Safety/` (OST-507a), compartida.

### 5. `ostinato-cli audit verify <carpeta> [--contains <sha256>]`
- No conecta a ningún drone y se puede usar con drone en marcha: una línea a medias al final no es un fallo, y va en `warnings`.
- Bien: `{"command":"audit","ok":true,"files":2,"entries":1234,"last_hash":"..."}`, salida 0.
- Mal, salida 2: `audit_broken` (con el archivo, la línea y qué le pasa), `hash_not_found` (la cadena está bien, pero ese hash no está: se rehízo o se cortó) y `open_failed` (sin carpeta, o sin ningún registro en ella).
- La cadena tiene que empezar en `seq` 1: si alguien apartó los primeros archivos, hay que juntarlos para comprobarla.

### 6. Lo que la cadena no hace (`SAFETY.md`, con estas palabras)
Descubre daños y ediciones sueltas. Quien puede escribir en la carpeta puede rehacerla entera o cortarle el final, y una clave no lo arregla, porque tendría que poder leerla el mismo usuario. Lo que sirve es guardar fuera el `last_hash`: `--contains` dice después si esa entrada sigue ahí. Ni los documentos ni el commit dicen "a prueba de manipulación". El registro tiene direcciones y nombres de personas: quien lo guarda decide cuánto tiempo.

## Alcance permitido
- Crear `common/auditlog.{h,cpp}`, `tests/tst_auditlog.cpp`.
- `common/CMakeLists.txt`, `server/{settings.h,drone.cpp,myservice.h,myservice.cpp,abstractport.h,abstractport.cpp,safetypolicy.h,safetypolicy.cpp,leasetable.h,leasetable.cpp,CMakeLists.txt}`, `cli/clicommands.cpp`.
- `tests/{CMakeLists.txt,benchport.h,tst_myservice.cpp,tst_droneparams.cpp,tst_cli.cpp,tst_leasetable.cpp}`.
- Opus: `docs/next/{SAFETY,SECURITY_MODEL,ARCHITECTURE,ADR-0003-rpc-token}.md`, `README.md`, `CLAUDE.md`, el registro de la orquestación.

## Reparto y detalle de la parte B2
La parte A (el archivo y `audit verify`) y la B1 (`opened`, `closed`, `start`, `stop`, destinos) están hechas y revisadas. Queda la B2, en `server/myservice.*` y `server/leasetable.*`, toda con `appendLimited()`:
1. **`refused`** en `startTransmit()`: `port`, `client`, `reason`. Puerto que no existe, reserva de otro o perdida (en cualquiera de las dos vueltas, una sola vez) y `prepare()` que falla. `reason` es el texto que recibe el cliente, sin `Port N: ` ni salto de línea. No se apunta cuando el motivo es el propio registro (ya cuenta en `lost`), ni cuando falla `backend->start()`, que ya deja `start` y `stop`.
2. **`lease`** al conceder una reserva nueva, no al renovarla: `ports`, `owner`, `client`, `ttl_ms`. `LeaseTable::Grant` gana `owner`, ya limpio.
3. **`lease_released`**: `ports`, `owner`, `client`. `LeaseTable::release()` gana un `Broken *released = nullptr`. La que se suelta sola por `port_busy` no se apunta: nunca se concedió.
4. **`lease_expired`** y **`lease_taken`** en `stopping()`, antes de parar nada: `ports`, `owner`, y `client` en la segunda. El nombre del evento es el mismo `result` que ya recibe.
5. **`auth_failed`** en `checkVersion()` cuando la respuesta lleva `auth_failed`: `client`. Una versión que no vale no es un acceso fallido.
6. **`capture_start`** en `startCapture()`, solo si la captura no estaba en marcha, y **`capture_read`** en `getCaptureBuffer()`: `port`, `client`, y `owner` si el puerto está reservado por otro.
7. **Dos arreglos de la revisión de la B1:** `logStop()` con un `error` cierra siempre, aunque el motor siga en `Preparing` (si no, un arranque que falla deja un `start` sin `stop`); y en `Drone::init()`, `audit` se declara donde se usa.

Todo se lee antes de `done->Run()`, que borra el controller.

## Fuera de alcance
- La pausa tras un token erróneo y el tope de conexiones (OST-507c), y el registro del Controller (4B), que usará esta misma clase.
- Enseñar o descargar el registro por RPC, y verlo en la GUI. Para sacarlo, se copian los archivos.
- Borrar o comprimir archivos viejos.
- Una clave o una firma (ADR-0006, decisión 9).

## Interfaces y compatibilidad
- **Protobuf, RPC y sesiones:** ninguna diferencia.
- **Hacia atrás:** sin `Audit/Folder`, drone hace lo de hoy y no crea ningún archivo.
- **Disco lleno con el registro encendido:** no se envía nada hasta que haya sitio. Es lo que se pide, y `SAFETY.md` lo avisa.

## Dependencias y licencia
- Ninguna nueva.

## Tests (primero, y en rojo)
- `tst_auditlog`: `chainDetects_data` (byte cambiado, línea quitada en medio y al principio, línea repetida, dos cambiadas de sitio, archivo de en medio que falta), `chainSpansFiles`, `chainGoesOnAfterReopening`, `rewrittenChainLosesTheSavedHash`, `cutTailIsKnown` (cada corte de la última línea, y una cola de ceros), `controlCharactersEscaped`, `failedWriteLeavesNoHalfLine`, `touchedFileIsNotWritten_data` (borrado, movido, más corto y más largo), `busyFileIsRetried` (Windows), `littleSpaceRefusesStartNotStop`, `lostEntriesAreCounted`, `limitedEventsAreCounted`, `secondDroneIsRefused`, `damagedLockNamesTheFile`, `twoThreadsOneChain`, `onlyTheOwnerReads` (Linux).
  - El fallo al escribir se provoca sin permisos ni disco lleno, igual en las dos plataformas: un tamaño máximo pequeño y una carpeta con el nombre del archivo siguiente.
- `tst_myservice`: `startAndStopAreLogged_data` (los ocho `result`), `startSaysWhatIsSent` (cliente, dueño, hash y destinos, también con la lista hecha antes por `build`, y una fila con tramas ilegibles), `unwritableLogRefusesStart` (el puerto no llega a enviar, y el texto no lleva la ruta), `stopWorksWithoutTheLog`, `lateStopIsNotTheCause`, `failedStartIsClosed`, `runningPortIsNotLoggedTwice`, `refusalsAreLogged`, `leasesAreLogged`, `capturesAreLogged` (quién empieza y quién descarga, dos clientes distintos; con el registro roto, la captura sigue), `tokenAndLeaseIdNeverWritten`, `noLogChangesNothing`.
- `tst_droneparams`: `badAuditFolderStopsTheStart_data` (vacía, clave desconocida, un archivo en lugar de la carpeta), `relativeFolderIsNextToTheIni`.
- `tst_cli`: `auditVerify_data` (bien, rota, hash que está y que no, sin carpeta, vacía, a medias al final, argumentos malos).

## Criterios de aceptación
- [ ] Los tests nuevos, vistos en rojo con su mensaje antes del arreglo
- [ ] `ctest` completo en `msvc-release`, `msvc-debug`, `linux-release`, `linux-clang-release` y `linux-asan`
- [ ] Fixtures de la 1.3.0 idénticos byte a byte
- [ ] Ningún archivo fuera del alcance, y `git diff --check` limpio
- [ ] `qt-cpp-review` y `ecc:security-review` de Opus

## Riesgos y rollback
- **Un disco lento** retiene el cerrojo del puerto que arranca mientras se escribe su línea. Solo ese puerto, y solo al arrancar o parar.
- **Quien prueba tokens sin parar** escribe como mucho 60 líneas por minuto, unos 25 MB al día. OST-507c le pone una pausa.
- **Un cliente con permiso que arranca y para sin fin** gasta disco: sus entradas no se limitan, porque cada envío tiene que constar. Con 500 MB libres drone deja de enviar, y el resto del PC sigue con sitio.
- **drone muere de golpe** (corte, `kill -9`): queda un `start` sin `stop`, y la entrada siguiente es `opened`. `SAFETY.md` dice cómo leerlo.
- **Vuelta atrás:** quitar `Audit/Folder` de `drone.ini`, o revertir el commit. Los archivos se quedan donde están.

## Aprobaciones
- Revisión de Opus: aprobada
- Aprobación del usuario: «Apruebo el plan», 2026-12-24 (riesgo alto; incluye que drone no envíe si no puede escribir el registro)
- Añadido después, por la revisión de la sesión principal: `unreadable`, los 500 MB libres, el reintento, el motivo sin rutas y qué eventos se limitan. Las capturas, aprobadas por el usuario: «Sí, apúntalas», 2026-12-24

## Corrección: qué cliente gasta el límite, y quién paró un puerto

La pidió la revisión automática de seguridad del commit `e655713` (2026-12-24). La sesión principal revisó después el commit y añadió el tope total y el mapa acotado. Comprobado leyendo el código, sin reproducir. Gravedad baja: hace falta un cliente que drone acepte.

1. **Real: un cliente puede esconder lo suyo tras el límite de 60 por minuto.** `appendLimited()` cuenta por evento, no por cliente (`common/auditlog.cpp`). Quien descarga 60 veces su propia captura hace que la descarga siguiente, la de un puerto ajeno, salga solo como un número en `skipped`, sin decir de quién ni de qué puerto. También gasta el límite de los demás.
   - La cuenta pasa a ser por evento, dirección del cliente (sin el puerto, con `peerKey()`: si no, un /64 de IPv6 da direcciones sin fin) y si el puerto era de la reserva de otro (`owner` en una captura).
   - `skipped` lleva la dirección en `client`.
   - 32 cuentas por evento como mucho; lo que no cabe comparte una más. Ese es también el tope total: 33 × 60 = 1980 líneas por minuto de cada evento, vengan de donde vengan. Una cuenta cuyo minuto pasó, y con lo suyo ya dicho en `skipped`, deja su sitio.
   - `auth_failed` se queda como está, una sola cuenta: lo puede provocar quien no tiene el token, y con muchas direcciones llenaría el disco.
2. **Real, pero solo el motivo: un `stop` puede salir como `completed` cuando lo paró un cliente.** `stopTransmit()` y `stopAll()` piden la parada en una vuelta y la completan en otra, y sueltan el puerto entre las dos. Si el envío acaba solo y otro cliente arranca uno nuevo en ese hueco, la segunda vuelta para el nuevo sin apuntar quién. Se arregla repitiendo `logStopCause()` antes de `stop()` en la segunda vuelta: si ya hay motivo, no lo cambia.
3. **No es real: que ese hueco pierda un `stop`.** Ningún motor dice `Stopping` fuera de su propio `stop()`: mientras se para, `state()` sigue en `Running` y `startTransmit()` lo deja como está, o en `Preparing` y `prepare()` lo rechaza. `logStop()` cierra todos los demás estados antes de cada arranque.

**Cómo:**
- `appendLimited(event, fields, from = {})`: `from` es la dirección ya reducida; `AuditLog` no la interpreta ni depende de `rpc/`. La cuenta es evento + `from` + el puerto, si `fields` lleva `owner`: con un sí o no, un cliente podía reservar un puerto con otra conexión suya y gastar con él la cuenta de los ajenos (lo vio el implementer). Sin `from`, la cuenta compartida del evento, que es también adonde va lo que no cabe; su `skipped` no lleva `client`.
- Una sola vuelta, la misma en `everySecond()` y al empezar `appendLimited()`: cada cuenta cuyo minuto pasó dice lo suyo en `skipped` y se borra. Si un `skipped` no se puede escribir, la vuelta acaba ahí y esa cuenta se queda: no se intenta escribir 33 veces en un disco lleno.
- `logEvent()` saca `from` del texto del cliente (`1.2.3.4:50001`, `[::1]:50001`) con `peerKey()`. `auth_failed` pone su `client` a mano y no lo pasa: así cae en la compartida.

**Tests, en rojo antes:** `oneClientDoesNotSpendTheLimitOfAnother`, `ownReadsDoNotHideTheReadOfALeasedPort`, `newPortIsNotANewClient` (una dirección con un puerto distinto en cada conexión no pasa de 60), `manyAddressesStayUnderTheTotal`, `failedLoginsShareOneCount` (muchas direcciones, 60 en total) y `skippedSaysWho` (`tst_auditlog`), `stopOfANewTransmitSaysWho` (`tst_myservice`).

**Alcance:** `common/auditlog.{h,cpp}`, `server/myservice.cpp`, sus dos tests, y `docs/next/SAFETY.md` (Opus). Commit aparte, después de OST-507c, que trae `peerKey()`.

## Mejora: lo que un límite rechaza al preparar la lista (F-43)

La destapó la prueba en vivo del cierre de 4A (2026-12-25). Aprobada por el usuario el mismo día: «lo que recomiendo», a la pregunta de si drone apunta también los envíos que un límite rechaza al preparar la lista. Amplía lo aprobado arriba, que decía que un cambio negado que no es un arranque no se apunta.

**El hueco:** `refused` solo sale de `startTransmit()`. La GUI y `ostinato-cli` piden antes `build`, `Safety/MaxRate`, `MaxPacketRate` y `AllowedTargets` rechazan ahí, y la CLI ni llega a pedir el arranque. Quien intenta un destino prohibido por el camino normal no deja más rastro que su reserva.

**Cómo:** en `MyService::build()`, bajo el cerrojo del puerto que ya tiene, `logRefused()` con `safetyProblem()` si no está vacío.
- Solo los límites. No la falta de memoria, un MAC sin resolver ni una reserva de otro: no dicen que alguien intentó algo que `drone.ini` prohíbe.
- El mismo límite de 60 por minuto y dirección, que ya pone `logRefused()`.
- Un arranque después del `build` rechazado deja otra entrada: son dos intentos.
- Los puertos de motores externos no cambian: su `build` siempre va bien, y rechaza el arranque, que ya se apunta.

**Test, en rojo antes:** `refusedBuildIsLogged` (`tst_myservice`): por tasa y por destino, una entrada con cliente y motivo, el mismo que recibe el cliente; por memoria y por reserva, ninguna. Con el registro apagado no cambia nada: `buildDoesNotHideTheRefusal`, que ya estaba.

**Alcance:** `server/myservice.cpp`, `tests/tst_myservice.cpp`, `docs/next/{SAFETY,FINDINGS-1.3.0}.md`.
