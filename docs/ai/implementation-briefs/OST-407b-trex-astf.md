# Brief de implementación — OST-407b: adaptador TRex ASTF

- **Plan:** `docs/superpowers/plans/2026-12-18-ostinato-next-fase3-motores-generacion-cli.md`, tarea OST-407b (ENG-004)
- **Riesgo (§34.7):** medio — reutiliza el proceso externo de OST-407a, ya aprobado, y nada de drone lo llama todavía
- **Worktree:** `.claude/worktrees/next-fase3-a8861c`, rama `JeshuF/next-fase3-a8861c`, base: el commit que corrige los dos hallazgos de seguridad de OST-407a

## Objetivo
Un perfil de cliente y servidor TCP con estado (redes, conexiones por segundo, duración, bytes de petición y de respuesta, puerto) se valida, se lanza con el modo ASTF de TRex, se para y da sus contadores de conexiones.

**Aquí no se ejecuta TRex.** Todo se prueba con un cliente falso; la prueba real queda para el laboratorio.

## Comportamiento actual
- `server/engines/trexstl.cpp`: `TrexStlBackend::Run`, `onLine()`, `requestStop()`, `stop()`, `failure()`, `state()` e `isStarting()` llevan la vida del script. Nada de eso depende de los streams, salvo los seis contadores.
- `server/engines/trexstl.cpp`, `parseTrexEvent()`: lee las líneas `running`, `stats`, `end` y `error`.
- `server/engines/trex/ost_trex_run.py`: solo sabe hacer STL, y `--port` es obligatorio.
- `tests/data/trex/fake/trex/stl/api.py`: el cliente falso.
- API de TRex: `out/ost407b/astf-api.md` (local), sacada del código público de `trex-core`.

## Comportamiento deseado

### 1. `server/engines/trexscript.{h,cpp}`: lo que comparten los dos modos
Sale de `trexstl.cpp`, sin cambiar lo que hace. Un objeto por transmisión.

```cpp
struct TrexSettings { /* el TrexStlSettings de hoy, renombrado */ };

struct TrexEvent {
    enum Kind { Running, Stats, End, Error };
    Kind kind = Running;
    QList<quint64> counters;    // Stats and End, in the order of the names
    double seconds = 0;
    QString message;            // Error; of End, what went wrong inside, or empty
};
std::optional<TrexEvent> parseTrexEvent(const QByteArray &line, const QStringList &counterNames);

class TrexScript {
public:
    TrexScript(const TrexSettings &settings, const QStringList &counterNames);
    QString start(const QByteArray &job, const QStringList &arguments); // empty, or why not
    void requestStop();
    void waitForEnd();
    bool stopRequested() const;
    bool isStarting() const;
    JobState state() const;             // Preparing, Running, Completed or Failed
    QString failure() const;
    QString message() const;            // of the End line
    QList<quint64> counters() const;    // never go down
    double seconds() const;
};
```
- `TrexStlBackend` lo usa en lugar de `Run`. **Sus tests no cambian de resultado**; solo se adaptan los que llaman a `parseTrexEvent()` y el nombre `TrexStlSettings`.
- El mensaje de `End` es el miembro opcional `message` de esa línea: si está, tiene que ser un texto, y se corta a 500 caracteres.

### 2. `server/engines/trexastf.{h,cpp}`
```cpp
struct AstfProfile {
    QString clientNet, serverNet;       // "16.0.0.0/24"
    double connectionsPerSec = 0, durationSec = 0;
    quint32 requestBytes = 0, responseBytes = 0;
    quint16 serverPort = 80;
};
QList<ValidationIssue> validateAstf(const AstfProfile &profile);
QJsonObject trexAstfJob(const AstfProfile &profile);    // of a valid profile

struct AstfStats {
    quint64 attempted = 0, established = 0, closed = 0, errors = 0;
    double seconds = 0;
};

class TrexAstfRun {     // one run; from one thread
public:
    explicit TrexAstfRun(const TrexSettings &settings);
    BackendResult start(const AstfProfile &profile);
    bool isStarting() const;
    void requestStop();
    BackendResult stop();
    JobState state() const;
    AstfStats stats() const;
    QString failure() const;            // the script or TRex broke
    QString connectionErrors() const;   // of a run that ended; empty: none
};
```

| Miembro | Regla (`out_of_range` si no se cumple) |
|---|---|
| `clientNet`, `serverNet` | IPv4 en CIDR, de /8 a /32, sin bits de host; primer octeto de 1 a 223 y distinto de 127; las dos redes no se solapan |
| `connectionsPerSec` | finito, de 0.5 (el mínimo que documenta TRex) a 10 000 000 |
| `durationSec` | finito, mayor que 0 y hasta 86 400 |
| `requestBytes`, `responseBytes` | de 1 a 1 GiB |
| `serverPort` | de 1 a 65535 |

- `validateAstf()` da **todos** los problemas, uno por miembro, y cada razón dice el valor recibido, cortado a 64 caracteres.
- El trabajo es un archivo de datos, nunca código: `{"astf": {"client_range": ["16.0.0.0", "16.0.0.255"], "server_range": [...], "cps": 100, "duration": 10, "close_timeout": 10, "request_bytes": 100, "response_bytes": 1000, "port": 80}}`. Las direcciones se escriben desde el número validado, no desde el texto recibido.
- **`connectionErrors()`**: si TRex contó errores, o si el envío acabó solo y se establecieron menos conexiones de las intentadas, dice cuántas: `5 of 100 connections were not established (client tcps_conndrops 5)`. No es un fallo del motor: `state()` es `Completed`. En una prueba de un firewall, que no entren conexiones puede ser lo esperado.

### 3. `ost_trex_run.py`
- Con `"astf"` en el trabajo corre `run_astf()`; `--port` deja de ser obligatorio, y sin él un trabajo STL es un error.
- `ASTFClient(username='ostinato-drone', server=…)`, `connect()`, `acquire(force=False)`, **comprobar que `get_all_ports()` da exactamente 2 puertos**, `clear_profile()`, `load_profile(…)`, `clear_stats()`, `start(mult=1, duration=…)`.
  - ASTF toma todos los puertos del servidor. Con más de una pareja, TRex suma 1.0.0.0 a las direcciones en cada una, y saldría tráfico fuera de las redes pedidas. Con otro número de puertos, error que lo dice.
- Cliente: `send(b'q', size=request, fill=b'q')` y `recv(response)`. Servidor: `recv(request)` y `send(b'r', size=response, fill=b'r')`.
- Cada segundo, `stats` con `attempted` (`tcps_connattempt`), `established` (`tcps_connects`) y `closed` (`tcps_closed`) del cliente, `errors` y `seconds`. Se leen con `get_traffic_stats(skip_zero=False)`.
- `errors` es la suma de los contadores que `is_traffic_stats_error()` da por erróneos, en los dos lados, y `message` de la línea `end` los nombra: `client tcps_conndrops 5, server err_no_syn 2`.
- Acaba cuando no hay tráfico activo. Si pasan `close_timeout` segundos desde el final de la duración y aún quedan conexiones abiertas, las corta con `stop()` y lo dice en `message`.
- Cerrar stdin para el tráfico, como en STL, y también antes de `start()`.
- El texto de un error es `error.brief()` si existe: `str()` de `ASTFError` lleva un volcado de Python con rutas.
- Lo que sirva a los dos modos (esperar, avisar, desconectar) se comparte; no se copia.

### 4. `docs/next/ENGINE_ADAPTERS.md`
Sección "TRex ASTF": qué hace, las reglas de la tabla, los contadores, que **ningún cliente puede lanzarlo todavía** (hará falta la API de trabajos de AUT-005, Fase 4), que no está enlazado en drone, y qué comprobar en el laboratorio: `connect()` contra un servidor en modo STL, el mínimo de direcciones de cliente, el máximo de bytes, y que las estadísticas estén listas en el primer segundo.

### 5. Dos mejoras de uso de OST-407a
Las encontró la sesión principal al revisar `117e632`.
- **Una mala configuración se ve.** Un drone Release sin `-d` descarta los `qWarning()` (`NoMsgHandler`, `server/drone_main.cpp`), así que hoy un error en `Engines/TRex/…` deja sin puertos y sin motivo. `createTrexPorts()` devuelve el problema (`QString *problem`) en lugar de avisar, y `PortManager` lo escribe en stderr con `fprintf()`, como `server/drone.cpp` con `RpcServer/Token`. `ENGINE_ADAPTERS.md` deja de decir "in the log of drone": la configuración sale en stderr, y lo que pasa durante un envío, solo con `drone -d`.
- **Tasas por segundo.** Hoy son 0 y en la GUI parece que el puerto no envía. `TrexScript` guarda las dos últimas líneas `stats` y da paquetes y bytes por segundo entre ellas (la primera se compara con 0 en el segundo 0). `EngineRun` gana `virtual EngineCounters rates() const` y `EnginePort` los pone en `txPps`, `txBps`, `rxPps` y `rxBps`. Son 0 cuando el puerto no envía, y nunca negativos, infinitos ni NaN aunque dos líneas lleven el mismo `seconds`.

## Alcance permitido
- **Nuevos:** `server/engines/trexscript.{h,cpp}`, `server/engines/trexastf.{h,cpp}`, `tests/tst_trexastf.cpp`, `tests/data/trex/fake/trex/astf/{__init__,api}.py`, `tests/data/trex/jobs/astf.json`.
- **Modificados:** `server/engines/trexstl.{h,cpp}`, `server/engines/engineport.{h,cpp}`, `server/engines/trex/ost_trex_run.py`, `server/portmanager.cpp` (solo el aviso en stderr), `server/CMakeLists.txt` (solo `trexscript.cpp`), `tests/CMakeLists.txt`, `tests/tst_trexstl.cpp`, `tests/data/trex/fake/trex/stl/api.py`, `docs/next/ENGINE_ADAPTERS.md`.

## Fuera de alcance
- RPC, protobuf, `MyService`, GUI, CLI, escenarios y `drone.ini`.
- UDP, IPv6, TLS, HTTP, varios perfiles a la vez, latencia, varias parejas de puertos.
- `server/externaljob.*`.

## Interfaces y compatibilidad
- C++/Qt/API: las de arriba. Ninguna es pública.
- Protobuf: sin cambios.
- Sesiones y PCAP: sin cambios.
- Windows y Linux: igual en los dos; el motor real solo existe en Linux.
- Compatibilidad hacia atrás: los puertos TRex STL hacen lo mismo que en OST-407a, y además dan sus tasas.

## Dependencias y licencia
- Ninguna nueva. El cliente de TRex no se copia ni se descarga; el falso es código propio.

## Tests
Primero en rojo. Con cliente falso, `QSKIP` si no hay Python (no cuenta como pasado).

| Test (`tst_trexastf`) | Qué fija |
|---|---|
| `jobMatchesReference` | el trabajo es `jobs/astf.json`, regenerable con `OST_TREX_WRITE_REFERENCES=1` |
| `jobHasNoUserText` | con `" 16.0.0.0/24"`, `"016.0.0.0/24"` o texto añadido: o se rechaza o el trabajo lleva la dirección normalizada |
| `outOfRange_data` | cada regla de la tabla, en sus dos bordes; NaN e infinito; redes que se solapan, también una dentro de otra |
| `allProblemsAtOnce` | un perfil vacío da un problema por miembro |
| `scriptCalls` | las llamadas al cliente falso, en orden y con sus argumentos |
| `runs` | del arranque a `Completed`, con sus contadores |
| `connectionsThatFail` | 5 de 100 fallan: `Completed`, `failure()` vacío y `connectionErrors()` dice cuántas y qué contador |
| `stopWhileRunning` y `stopWhileStarting` | para, llama a `stop()` de TRex y no queda ningún proceso |
| `flowsThatNeverClose` | con `close_timeout` corto, las corta y lo dice |
| `wrongNumberOfPorts_data` | 1 y 4 puertos: error, y `start()` de TRex nunca se llama |
| `errorTextIsShort` | un `ASTFError` cuyo `str()` lleva un volcado: el texto es solo su mensaje |
| `neverRunsAnInvalidProfile` | `start()` da error y no lanza ningún proceso |
| `tst_trexstl`: `relativePathRefused` | comprueba el texto de `problem` en lugar del aviso |
| `tst_trexstl`: `ratesWhileTransmitting` y `ratesOfTwoLines_data` | las tasas entre dos lecturas, 0 al acabar, y sin dividir por 0 |

- **Regresión:** `tst_trexstl` entero y `tst_myservice`.
- **Laboratorio:** no en esta tarea.

## Criterios de aceptación
- [x] Los tests anteriores, en rojo antes y en verde después, sin `QSKIP` en este PC ni en WSL
- [x] `tst_trexstl` da los mismos resultados que antes de separar `TrexScript`, salvo las dos mejoras del apartado 5
- [x] drone no enlaza `trexastf.cpp`
- [x] ctest entero en las cinco configuraciones, con ASan y UBSan sin avisos
- [x] Ningún proceso queda vivo al acabar los tests
- [x] No se modificó ningún archivo fuera del alcance, salvo `docs/next/README.md` (la línea del índice)
- [x] Comandos de test exactos y resultados reales en el informe

## Informe
- **Rojo:** 18 fallos en `tst_trexstl` para el apartado 5, 51 en `tst_trexastf`, y 1 más en la revisión. `powershell.exe -NoProfile -ExecutionPolicy Bypass -File out/ost407a/dev.ps1 <tests>` en msvc-release y `out/ost407a/dev.sh <tests>` en linux-release.
- **Verde:** ctest 60/60 en msvc-release, msvc-debug, linux-release, linux-clang-release y linux-asan, con 0 informes de ASan y UBSan. `tst_trexastf` 71 y `tst_trexstl` 117, sin `QSKIP`.
- **Sin test automático:** el aviso en stderr de `server/portmanager.cpp`, porque drone no se arrancó con puertos TRex; el texto que escribe sí lo tiene (`relativePathRefused`).

### Cambios de la revisión
- `connectionErrors()` decía "0 of 100 connections were not established" cuando se establecieron todas y TRex contó otros errores: ahora da solo los contadores (fila `errors, all established`).
- `<cstdio>` estaba dentro del bloque de Windows de `server/portmanager.cpp`, y el aviso no vaciaba stderr.
- `ENGINE_ADAPTERS.md` dice un límite de OST-407a que faltaba: un puerto TRex solo cuenta lo recibido mientras él mismo envía, así que no sirve para medir la pérdida entre dos puertos.

## Riesgos y rollback
- **Un cambio de `TrexScript` rompe los puertos STL.** Se separa primero, con los tests de STL en verde antes de escribir ASTF.
- **Lo que TRex haga de verdad.** Va en la lista del laboratorio; nada lo da por comprobado.
- **Rollback:** revertir el commit. No cambia ningún formato.

## Aprobaciones
- Revisión de Opus: hecha (`qt-cpp-review` con su linter, y `ecc:security-review`, en línea); tres arreglos pequeños
- Aprobación del usuario: no hace falta (riesgo medio, sin dependencias, descargas, `sudo`, red real, push ni release). El plan de la fase, aprobado por el usuario, la incluye.
