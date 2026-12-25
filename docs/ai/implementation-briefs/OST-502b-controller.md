# Brief de implementación — OST-502b: `ostinato-controller`, servidor, claves y papeles

- **Plan:** `docs/superpowers/plans/2026-12-24-ostinato-next-fase4-api-seguridad-protocolos-gui.md`, tarea OST-502b; [ADR-0006](../../next/ADR-0006-controller.md), decisiones 1, 3, 5, 7 y 9; AUT-007, SEC-003
- **Riesgo (§34.7):** crítico — es el primer servidor web del proyecto, y decide quién podrá enviar tráfico
- **Worktree:** `.claude/worktrees/next-fase4-dd22ba`, rama `JeshuF/next-fase4b-controller`, base: el commit de OST-502a

## Objetivo
Un programa nuevo y opcional, `ostinato-controller`, que:
1. escucha una API REST en `127.0.0.1` y, fuera de ahí, solo con TLS;
2. deja entrar solo con una clave, y cada clave tiene un papel;
3. no deja que una conexión lenta, muda o a medias ocupe su sitio para siempre, y pone tope a lo que llega de fuera del PC. No reparte los sitios entre los programas de un mismo PC.

Todavía no habla con ningún drone ni envía nada: eso es OST-503 y OST-504a. La GUI, la CLI y drone no cambian.

## Lo que hay hoy (evidencia)
- Qt instalado trae `Qt6Sql` y `qsqlite`, pero no `Qt6HttpServer` ni `Qt6WebSockets`. El primero necesita el segundo.
- `loadRpcTlsCertificate()` (`rpc/rpctls.h`), `AuditLog` (`common/auditlog.h`) y las reglas de arranque de `Safety/` (`server/safetypolicy.cpp:60`: clave desconocida o archivo ilegible, no arranca) sirven tal cual.
- `drone.ini` se busca junto al programa y, si no está, en la carpeta del usuario (`server/drone_main.cpp:115`).
- **Qt HTTP Server** (documentación de 6.12): sin límite de conexiones, ni por dirección, ni de peticiones, mientras no se pongan; cuerpo de 32 MiB por defecto; plazo de 15 s solo para una conexión **inactiva**. «Qt HTTP Server is not hardened against network-based attacks».

## La descarga (necesita tu permiso)
Dos módulos oficiales de Qt 6.12.1, de `download.qt.io`, la misma versión y la misma compilación que lo instalado (GPLv3):

| Sistema | Qt HTTP Server | Qt WebSockets |
|---|---|---|
| Windows | 255 KB | 317 KB |
| Linux (WSL y CI) | 115 KB | 110 KB |

1. Se bajan los cuatro archivos a una carpeta nueva y se comparan con el SHA-1 que Qt publica al lado, leído por HTTPS de `download.qt.io` mismo y no del espejo al que redirija el archivo. Su SHA-256 queda fijado en `.github/scripts/install-qt.ps1` e `install-qt-linux.sh`, como los demás.
2. Antes de extraer se comprueba que no pisan ningún archivo de `C:\Qt\6.12.1\msvc2022_64` ni de `~/Qt/6.12.1/gcc_64`. La lista de lo que se va a añadir se guarda en `out/fase4/` **antes** de extraer: para deshacerlo basta con borrar esos archivos.
3. Sin `sudo`, y sin instalar nada más.

## Comportamiento deseado

### 1. El programa
- `ostinato-controller serve`, `key create --role <viewer|operator|admin> --label <texto> [--days N]`, `key list`, `key revoke <id>`, `--help`, `--version`. Todas aceptan `--config <controller.ini>`.
- Las órdenes `key` escriben un documento JSON en la salida, como `ostinato-cli`, con sus mismos códigos (0 bien, 1 uso, 2 entrada).
- `serve` escribe en stderr dónde escucha. Sin ninguna clave creada arranca, y lo avisa.
- **En Linux no corre como root**, ninguna de las órdenes (SEC-003): lo que creara `key create` tampoco lo podría leer luego el usuario normal.

### 2. `controller.ini`
Junto al programa; si no está, en la carpeta de ajustes del usuario, como `drone.ini`.

| Clave | Por defecto | |
|---|---|---|
| `Server/Address` | `127.0.0.1` | una dirección IP; con una que no sea local y sin certificado, **no arranca** |
| `Server/Port` | `7880` | |
| `Server/TlsCertificate` | — | PKCS#12, con las reglas de drone (RSA de 2048 o más) |
| `Storage/Folder` | la carpeta de datos **local** del usuario (`AppLocalDataLocation`, que Windows no copia a otros equipos) | la base de datos y el registro |

Una clave desconocida, un valor que no vale o un archivo que no se puede leer: no arranca, y dice cuál. Es un archivo nuevo: vale para todas las secciones.

### 3. Claves y papeles
- `ostk_` y 32 bytes al azar del sistema en base64url. Se enseña una sola vez, en `key create`.
- La base de datos guarda su SHA-256, un id corto que no es secreto, papel, etiqueta (64 caracteres), creación, caducidad (90 días si no se dice; de 1 a 3650) y anulación.
- Papeles: `viewer` lee, `operator` además ejecuta, `admin` además administra. Cada uno puede lo del anterior.
- Se busca en la base de datos en cada petición: anular una clave vale desde la siguiente.
- Solo en `Authorization: Bearer`. En la URL no se mira. Dos cabeceras `Authorization`: 401.
- Clave que falta, mal escrita, desconocida, caducada o anulada: **la misma respuesta 401**, sin decir cuál de las cinco. El motivo, al registro.

### 4. Las rutas
```cpp
enum class Access { Public, Viewer, Operator, Admin };
struct ApiRequest { QStringList ids; QByteArray body; QUrlQuery query; ApiKey key; };
struct ApiReply { int status = 200; QJsonObject body; };
struct Route {      // no default: a route without an access does not compile
    Route(QByteArray method, QString pattern, Access access, qint64 maxBody,
          std::function<ApiReply(const ApiRequest &)> handler);
};
```
- **Una sola tabla y un solo sitio que reparte**: subclase de `QAbstractHttpServer`. Orden: ruta (404) → método (405 con `Allow`) → clave (401) → papel (403) → tamaño (413) → la función. Ninguna función comprueba permisos.
- En esta tarea, dos rutas: `GET /api/v1/health` (`Public`, solo `{"ok":true}`: ni versión ni nombre) y `GET /api/v1/openapi.json` (`Viewer`).
- La ruta se parte por `/` y luego se decodifica cada trozo, una vez. Un trozo con algo que no sea `A-Z a-z 0-9 . _ : -`, o que sea `.` o `..`: 404.
- Un solo formato de error: `{"error":{"code","message","issues"}}`. Los que responde Qt antes de llegar aquí (413, 414, 429, 431) no lo llevan: `CONTROLLER.md` lo dice.
- Toda respuesta: `Cache-Control: no-store` y `X-Content-Type-Options: nosniff`. Sin CORS y sin HTTP/2.
- Un error interno responde 500 sin detalles; el detalle, a stderr.

### 5. Límites
- 64 conexiones; cuerpo de 4 MiB, cabeceras de 16 KiB, URL de 8 KiB.
- **Por dirección, 16 conexiones y 50 peticiones por segundo, solo si escucha fuera de una dirección local.** En `127.0.0.1` y `::1` todos los programas del PC comparten dirección, y también todo lo que llega por un proxy instalado en él: ahí esos límites dejarían fuera a los demás en vez de protegerlos. Un programa del PC que abra los 64 sitios sí deja fuera a los otros; `CONTROLLER.md` lo dice.
- **Lo peor que puede hacer reservar alguien sin clave:** 64 × 4 MiB = 256 MiB, porque Qt recibe el cuerpo antes de que se pueda mirar la clave.
- **Peticiones a cuentagotas.** Lo primero que se hace en esta tarea es el test. Si Qt no las corta, lo hace el Controller: el servidor TCP que se le enlaza pone a cada conexión un plazo de 30 s que empieza con el primer byte de una petición y acaba cuando llega a la tabla de rutas o se escribe una respuesta. Lo que tarde una función no cuenta.
- También por test: la conexión que entra y no manda nada, y la que se queda a medias del saludo TLS.
- Muchas direcciones a la vez pueden llenar los 64 sitios. `CONTROLLER.md` lo dice, y recomienda un proxy delante, **en el mismo PC** y con el Controller en `127.0.0.1`: así nadie puede llegar sin pasar por él.

### 6. Datos y registro
- `controller.db` (SQLite) y las carpetas del registro, legibles solo por su usuario: el Controller crea `Storage/Folder` con permisos propios (`QDir::mkdir()` los pone también en Windows), y la base de datos, antes de que la abra SQLite. Desde OST-503 guarda los tokens de los drones en claro.
- Si la carpeta ya existía: en Linux, si otros la pueden leer, no arranca. En Windows, si no la creó él, lo avisa en stderr y sigue: sus permisos son los que tuviera.
- `meta` guarda la versión del esquema. Una más nueva: no la abre. Hasta la primera release el esquema es la versión 1, aunque OST-503 y OST-504a le añadan tablas.
- Registro **siempre encendido**, con `AuditLog`: `serve` en `audit/` (`opened` y `closed`, `auth_failed` con el motivo, la dirección y el id si la clave existe). Si no se puede abrir, no arranca.
- `auth_failed` va siempre con `appendLimited()` y sin dirección en la cuenta, como en drone: 60 por minuto entre todos, y cuántos se han saltado. Un programa con una clave caducada insiste sin fin, y este registro no se borra solo.
- `key create` y `key revoke` apuntan en `audit-keys/`, porque `serve` tiene cogido el suyo. **Primero se apunta y después se hace:** si no se puede apuntar, no se crea la clave. `ostinato-cli audit verify` comprueba las dos.
- Ninguna clave, ni su SHA-256, en el registro, en stderr o en una respuesta.

## Dos cambios frente al plan aprobado, para que los decidas
1. **Sin la espera de 1 a 60 s tras una clave errónea** (`AuthPause`). En drone hace falta porque el token lo elige una persona. Estas claves son 32 bytes al azar: no se adivinan. Y la espera haría daño: en `127.0.0.1` todos los programas comparten dirección, así que uno con una clave caducada dejaría fuera a los demás. Queda el registro, con su tope por minuto.
2. **Los límites por dirección no se aplican cuando solo escucha en el propio PC** (apartado 5). El ADR pedía un ajuste para quitarlos detrás de un proxy; así no hace falta, ni se puede dejar mal puesto. Un proxy en otro equipo cuenta como una sola dirección, y se queda en 16 conexiones: por eso va en el mismo PC.

## Ajustes durante la implementación
Después de la aprobación, tras medir Qt y revisar lo escrito. Ninguno quita un límite ni un test:
- **Medido:** Qt solo no corta nunca una petición a cuentagotas (seguían abiertas a los 45 s, con TLS y sin él). La muda la cierra a los 21 s, y la que se queda a medias del saludo TLS, a los 5.
- El plazo del saludo se fija con `QSslServer::setHandshakeTimeout()`, en 5 s.
- Los saludos en curso no cuentan para las 64 conexiones de Qt: tienen su propio tope, del mismo tamaño y, fuera de local, también por dirección.
- Una conexión con más de 1 MiB de respuestas sin leer se cierra: Qt no la frena.
- **Los 256 MiB del apartado 5 eran un cálculo mío y no son ciertos.** Medido: Qt guarda unos 12 MB por cada cuerpo de 4 MiB sin terminar, así que serían unos 800 MB con 64 conexiones, durante 30 s como mucho. Por eso el tope del cuerpo es el mayor que admita una ruta, hasta 4 MiB. Las dos de hoy no admiten ninguno: medido, 0,1 MB por conexión. **El brief de OST-504a tiene que decidir cuánto ocupa la primera que lo admita.**
- **Ningún test arranca el programa con una dirección que pueda escuchar fuera del PC.** `0.0.0.0` y `::` se prueban leyendo los ajustes. Al romper a propósito la comprobación, el programa escuchó unos segundos en ellas, sin TLS y sin claves.
- **No se aceptan cuerpos a trozos** (`Transfer-Encoding`): 411. Qt no limita cuántos trozos (4 MiB en trozos de un byte ocupaban hasta 90 MB por conexión), y lo que viene tras el último lo toma por otra petición, lo que detrás de un proxy descoloca las respuestas.
- En Windows la carpeta se crea con una lista de permisos propia, solo con el usuario: con `QDir::mkdir()`, Todos conserva la lectura de atributos.
- **Un cliente que deja de leer con menos de 1 MiB pendiente** no hacía correr nuestro plazo: lo cortaba Qt, en su repaso de cada 5 s. Lo halló la sesión principal al revisar el commit. Ahora el plazo se arma siempre después de contestar.
- Lo que se lee por adelantado de una conexión tiene tope: peticiones encadenadas se acumulaban en memoria.
- El registro usa los sucesos `opened` y `closed` de drone en vez de `controller_start` y `controller_stop`: con `closed`, `AuditLog` escribe antes las cuentas pendientes.

## Alcance permitido
- Crear: `controller/{CMakeLists.txt,main.cpp,settings.h,settings.cpp,store.h,store.cpp,apikeys.h,apikeys.cpp,httpapi.h,httpapi.cpp,openapi.json,controller.qrc,ostinato-controller.rc}`, `tests/tst_controller.cpp`
- `CMakeLists.txt` (componentes `HttpServer` y `Sql`, subdirectorio, instalación; de los controladores SQL, solo `qsqlite`), `tests/CMakeLists.txt`, `packaging/make_sbom.py` si no reconoce los DLL nuevos
- `common/auditlog.cpp:189`, solo el texto: «another drone uses the folder» pasa a «another program uses the folder», porque ahora también lo abre el Controller (añadido después de la aprobación; no cambia nada más)
- **Opus, no el implementer:** `.github/scripts/{install-qt.ps1,install-qt-linux.sh}`, la descarga, `docs/next/{CONTROLLER,DEPENDENCIES,SECURITY_MODEL,SAFETY,ARCHITECTURE}.md`, `README.md`, `CLAUDE.md`, el registro de tareas

## Fuera de alcance
- Agentes, trabajos, eventos y SDK (OST-503 a 506).
- Claves por la API: solo por la línea de órdenes.
- Servicio de Windows, unidad de systemd y lanzador en la raíz de la distribución.
- Que la CI instale el Controller en una carpeta: es del cierre de 4B.

## Interfaces y compatibilidad
- Protobuf, RPC, sesiones, GUI, CLI y drone: sin cambios.
- La distribución de Windows crece con `ostinato-controller.exe`, `Qt6HttpServer.dll`, `Qt6WebSockets.dll`, `Qt6Sql.dll` y `sqldrivers/qsqlite.dll`.

## Dependencias y licencia
- `Qt6::HttpServer` 6.12.1 (GPLv3) y `Qt6::WebSockets` 6.12.1 (GPLv3 o LGPLv3): compatibles con la GPLv3 de Ostinato. `Qt6::Sql`, ya instalado; SQLite, dominio público.
- Aprobación: D3, aprobada con el plan; la descarga, el 2026-12-25. Hecha ese día: los cuatro archivos coinciden con el SHA-1 de `download.qt.io` y no pisaron ninguno de los que había (listas en `out/fase4/qt-modules-{windows,linux}.txt`).

## Tests (primero, y en rojo)
`tst_controller`:
- **Entrada:** `roleMatrix_data` (papel × acceso, más sin clave, mal escrita, desconocida, caducada, anulada, en la URL y dos cabeceras), `refusalsLookTheSame`, `revokedKeyStopsAtOnce`.
- **Rutas:** `everyRouteHasARole`, `routesMatchOpenApi` (en los dos sentidos), `unknownRouteAndMethod_data`, `oddPathIs404_data` (`..`, `%2e%2e`, `%2f`, NUL, UTF-8 roto).
- **Límites:** `dripFedRequestIsCut_data` (cabeceras, cuerpo; con TLS y sin él), `slowButHonestUploadPasses`, `silentConnectionIsClosed_data`, `bodyOverLimit413`, `floodGets429`, `connectionsPerAddress`, `localHasOnlyTheTotal` (más de 16 conexiones y de 50 peticiones por segundo, sin un 429).
- **Arranque:** `settings_data` (desconocida, mal valor, archivo roto), `remoteWithoutTlsRefusesToStart_data` (`0.0.0.0`, `::` y una dirección de red no arrancan; `127.0.0.1` y `::1` sí), `rootRefused`, `tlsServes`.
- **Datos:** `keyNeverStoredOrLogged` (se busca en todos los archivos de la carpeta y en la salida), `wrongKeysDoNotFillTheLog` (500 seguidas: 60 entradas y la cuenta de las demás), `newerSchemaNotOpened`, `openFolderRefused` (Linux), `keyCommandsLogFirst`, `keyWorksWhileServing`.
- `databaseFileIsPrivate`, en los dos sistemas y sin saltarse: carpeta, base de datos y registro. En Linux, 0700 y 0600. En Windows se lee la lista de permisos: ninguna entrada nombra a Todos, Usuarios ni Usuarios autentificados, en una carpeta creada fuera del perfil.
- Y `cmake --install` en una carpeta nueva, con `make_sbom.py`.

## Criterios de aceptación
- [ ] Los tests nuevos, vistos en rojo con su mensaje
- [ ] ctest completo en las cinco configuraciones, 0 avisos, 0 informes de ASan/UBSan
- [ ] El programa instalado arranca sin Qt en el `PATH`, crea una clave y responde
- [ ] Ningún archivo fuera del alcance
- [ ] `qt-cpp-review` y `ecc:security-review`

## Riesgos y rollback
- **Fallos del propio Qt HTTP Server.** Es un módulo joven. Por eso solo escucha en local por defecto, y el proxy para lo demás.
- **La CI** tiene que bajar los dos módulos: su caché de Qt se renueva sola si depende de los scripts; se comprueba.
- **Rollback:** revertir el commit y borrar los archivos de la lista de la descarga. Nadie depende del programa.

## Aprobaciones
- Revisión de Opus: aprobada
- Aprobación del usuario: **aprobado** el 2026-12-25 («Si apruebo»): el brief, sus dos cambios y la descarga
- Revisado también por la sesión principal, que lo recomienda. Sus cinco observaciones están incorporadas: tope del registro, límites en local, proxy, permisos en Windows y direcciones del test.
