# Brief de implementación — OST-506: SDK de Python para la API REST

- **Plan:** `docs/superpowers/plans/2026-12-24-ostinato-next-fase4-api-seguridad-protocolos-gui.md`, OST-506 (AUT-002, Master Plan §31.4)
- **Riesgo (§34.7):** medio — código nuevo aparte, que no cambia ningún programa; maneja la clave de la API
- **Worktree:** `.claude/worktrees/next-fase4-dd22ba`, rama `JeshuF/next-fase4b-controller`, base `ed29d1d`

## Objetivo
Un programa de Python 3.10 o posterior, sin instalar nada más, conecta con el Controller, lista drones y puertos, reserva un puerto, construye y comprueba un escenario, lo ejecuta, sigue sus contadores, lo para y lee el informe. `ctest` lo prueba contra el `ostinato-controller` compilado.

## Lo que hay hoy (evidencia)
- La API entera está en `apiRoutes()` (`controller/httpapi.cpp:344-459`) y en `controller/openapi.json`, que un test compara con las rutas (`routesMatchOpenApi`). Todo error con cuerpo es `{"error": {"code", "message", "issues", "job"?}}`.
- Sin cuerpo JSON: 204; y 400, 411, 413, 414, 429 y 431 cuando contestan Qt o `watch()` antes de llegar a la ruta.
- `Retry-After`: en 429 `check_later` y en algunos `too_many_leases`. `too_many_jobs` no lo lleva.
- `Idempotency-Key`: solo en `POST /jobs`, `^[A-Za-z0-9._-]{1,128}$`. Repetido con lo mismo, 200 y el mismo trabajo (`jobmanager.cpp:644-674`).
- `start` de un trabajo que corre: 202; de uno que acabó, 409 `job_finished` (`jobmanager.cpp:782-785`). Por eso **repetir un `start` a ciegas no es inocuo**: si el primero llegó y el trabajo era corto, el segundo es un error. `stop` siempre contesta 202 y se puede repetir.
- `start` con una reserva propia a medio renovar: 409 `lease_not_ready`, «try again in a moment» (`leasemanager.cpp:646-650`).
- Repetir `POST …/leases` con la misma clave renueva la misma reserva. Nadie la renueva por el cliente. `DELETE` con un trabajo usándola: 409 `lease_in_use`; al acabar el trabajo vuelve a su dueño y caduca sola.
- `FakeDrone` (`tests/fakedrone.h`) ya escucha en `127.0.0.1` con `start()`; necesita `OST_TLS_DIR`, `linkstubs.cpp` y `server/leasetable.cpp` (`tests/CMakeLists.txt:562-570`).
- `find_package(Python3 COMPONENTS Interpreter)` ya está en `tests/CMakeLists.txt:676`. Python: 3.14.7 en este PC, 3.12.3 en WSL y 3.14.11 en la CI de Windows; en la de Linux, el de Ubuntu 24.04 (3.12), que un paso ya usa.
- El certificado de `tests/tls` vale para `127.0.0.1` y Python 3.14 lo acepta como `ca_file`, también con su validación estricta (medido).

## Cambios frente al plan
1. **Los campos se describen en `models.py`** (`TypedDict`), que es lo que un test puede comparar con `openapi.json`. Las respuestas siguen siendo los `dict` de la API: ningún objeto que mantener.
2. **`request()` es público:** da acceso con los mismos errores a las rutas que el SDK no envuelve (añadir drones, borrar trabajos, `artifacts`).
3. **No hay negociación de versión** (§31.4): la versión de la API va en la dirección, `/api/v1`, y solo hay una.

## Comportamiento deseado

### `ostinato_next/client.py`
```python
class Client:
    def __init__(self, url, key, *, ca_file=None, timeout=30): ...
    def agents(self) -> list[Agent]
    def ports(self, agent_id) -> list[Port]
    def validate(self, scenario, *, timeout_sec=None, replace_streams=False, override_limits=False) -> list[str]   # warnings
    def reserve(self, port_id, *, ttl_sec=60, timeout=30) -> Reservation      # gestor de contexto
    def create_job(self, scenario, *, timeout_sec=None, replace_streams=False, override_limits=False, idempotency_key=None) -> Job
    def start(self, job_id) -> Job
    def job(self, job_id) -> Job
    def wait(self, job_id, *, timeout=None, poll=1.0) -> Job
    def stop(self, job_id) -> Job
    def stats(self, job_id) -> dict
    def report(self, job_id) -> dict
    def request(self, method, path, *, query=None, body=None, headers=None, repeatable=None) -> dict | None
```
- `url` es `http[s]://host[:puerto]`, sin ruta, usuario ni consulta; el SDK pone `/api/v1`. `path` empieza por `/` y va detrás de `/api/v1`. Los ids se codifican con `quote(id, safe=":")`.
- `scenario`: un `dict` (se serializa con `allow_nan=False`) o `bytes`/`str` con el documento tal cual.
- `wait()` pregunta por el trabajo hasta `completed`, `failed`, `cancelled` o `lost` y lo devuelve: **un trabajo que falla no es una excepción**, lo dice su `state`. Si pasa `timeout`, `TimeoutError`; el trabajo sigue.
- `reserve()`: pide la reserva, espera a `active`, y la renueva en un hilo `daemon` cada `ttl_sec / 3` mientras dura el `with`; al salir la suelta. Si drone no la da (`failed`), `ConflictError` con el código y el mensaje de la reserva. `Reservation.lease` es la última respuesta. Si se pierde a mitad, `Reservation.error` lo dice y al salir del `with` se lanza, salvo que ya salga otra excepción. Al soltar no son errores un 404 ni un 409 `lease_in_use`. **Si la espera a `active` acaba mal** (`timeout`, un error, Ctrl+C), Python no llama a `__exit__`: la reserva pedida se suelta antes de relanzar la excepción, y un fallo al soltarla no tapa la primera. Si el programa muere, la reserva caduca sola: por eso el hilo es `daemon`.

### Seguridad de la clave
- Va solo en `Authorization`. `repr()` y `str()` del cliente dan la dirección y nada más. Ningún mensaje de error la lleva.
- La clave se valida al crear el cliente (`^[A-Za-z0-9_-]+$`, quitando espacios y saltos de los extremos): con un salto de línea dentro, `http.client` la escribiría en su excepción. El `ValueError` nuestro no la repite.
- **`http://` solo a `localhost`, `127.0.0.0/8` o `::1`:** a cualquier otra dirección, `ValueError` antes de conectar. Sin buscar nombres en DNS.
- **No sigue ninguna redirección**, ni al mismo servidor: la API no tiene. Un 3xx es `OstinatoError`.
- **No usa los proxies del sistema** (`http_proxy`, registro de Windows): con `http://` se llevarían la clave en claro.
- TLS siempre comprobado, con las autoridades del sistema o con `ca_file`. No hay opción para no comprobar.
- Una respuesta de más de 4 MiB no se lee entera: `OstinatoError`.
- Un cuerpo de más de 1 MiB no se manda: `OstinatoError` 413. El Controller cortaría la conexión y su 413 podría no llegar.

### `ostinato_next/errors.py`
`OstinatoError(Exception)` con `status`, `code`, `message`, `issues`, `job` y `retry_after`; hijas: `AuthError` (401), `ForbiddenError` (403), `NotFoundError` (404), `ConflictError` (409), `ValidationError` (422), `RateLimitedError` (429) y `ConnectionFailed` (sin respuesta: conexión, tiempo, TLS o respuesta que no es HTTP). Los demás estados, `OstinatoError`. Sin cuerpo JSON, `code` es `""` y el mensaje dice el estado.

### Reintentos
- Tres intentos como mucho, con 0,5 y 1 s de espera.
- **Tras un `ConnectionFailed`, solo lo que se puede repetir:** los `GET`, `validate`, `stop`, pedir o soltar una reserva, y `create_job`, que siempre lleva `Idempotency-Key` (la del que llama, o un `uuid4`). **`start`, no:** que el que llama mire `job(id)`. Un fallo de TLS no se reintenta.
- Con cualquier llamada, un 429 con `Retry-After` de 10 s como mucho, o sin cuerpo (tope de conexiones o de peticiones): no se ha hecho nada todavía.
- `start` y pedir una reserva: también 409 `lease_not_ready`.
- `request()`: `repeatable` sin decir es `True` solo con `GET`.

### `ostinato_next/scenario.py`
```python
def udp_stream(*, dst_mac, src_mac, dst_ip, src_ip, dst_port, src_port, frame_len=128, rate=100, unit="pps", duration_sec=1) -> dict
def port(agent, name, *streams, **more) -> dict      # numera stream_id desde 1; more: transmit_mode, stream_stats...
def scenario(*ports, seed=None) -> dict
```
Un stream de Ethernet, IPv4 y UDP y el documento que lo lleva, según `docs/next/SCENARIO_FORMAT.md`. Nada más: otros protocolos se escriben como dice ese documento. Las comprobaciones las hace el Controller; aquí solo se traducen las MAC y las IP a números (`ipaddress`), con `ValueError` si no lo son.

### `ostinato_next/models.py`
`TypedDict` (`total=False`) `Agent`, `Port`, `Lease` y `Job`, con los campos de sus esquemas de `openapi.json`.

### Ejemplos
`examples/list_ports.py` y `examples/run_scenario.py <escenario.json> [--report archivo.json]`. Leen la dirección y la clave de `OSTINATO_URL` y `OSTINATO_KEY`: **la clave nunca en la línea de órdenes**, que ven los demás programas. `run_scenario.py` valida, crea, arranca, enseña los contadores, y espera; sale con 0 solo si acabó `completed`. **Desde justo antes de `start`, cualquier salida que no sea un trabajo acabado manda `stop`:** Ctrl+C, y también un `ConnectionFailed` de `start`, que puede haber llegado.

## Alcance permitido
- Crear `sdk/python/{pyproject.toml,README.md}`, `sdk/python/ostinato_next/{__init__,client,errors,models,scenario}.py`, `sdk/python/examples/{list_ports,run_scenario}.py`, `sdk/python/tests/test_sdk.py` (y `helpers.py` si hace falta), `tests/fakedronetool.cpp`
- Modificar `tests/CMakeLists.txt`

## Fuera de alcance
- El Controller, `openapi.json`, `tests/fakedrone.h`, la CI (el Python ya está en las dos), y todo `docs/`, `README.md` y `CLAUDE.md`, que son de Opus
- Eventos en vivo (la biblioteca estándar no trae WebSocket), `asyncio`, publicar en PyPI, e incluir el SDK en la distribución de Windows
- Cualquier paquete de Python que no sea de la biblioteca estándar, también en los tests

## Interfaces y compatibilidad
- Python 3.10 o posterior, Windows y Linux; una sola fuente
- `pyproject.toml`: `ostinato-next`, versión `0.1.0`, `requires-python = ">=3.10"`, `GPL-3.0-or-later`, sin dependencias. `setuptools` solo lo usa `pip` si alguien lo instala: aquí nada lo descarga

## Dependencias y licencia
- Ninguna nueva. Los archivos `.py` llevan una línea `# SPDX-License-Identifier: GPL-3.0-or-later`

## Tests
`tst_sdk_python` en `ctest`: `python -B -W error -m unittest discover`, con `OSTINATO_CONTROLLER` y `OSTINATO_FAKEDRONE` en el entorno, 300 s, Qt en el `PATH` como los demás. Sin Python 3.10, el configure avisa y no lo registra. Si faltan las variables, falla: nunca se salta.

`fakedronetool [--endless]`: arranca un `FakeDrone` en `127.0.0.1`, escribe su dirección en una línea y termina al cerrarse su entrada estándar. El puerto 2 está reservado por otro (`holders`); con `--endless`, el envío no acaba solo (`txPolls = -1`).

| Test | Qué fija |
|---|---|
| `test_examples` | los dos ejemplos, como procesos, acaban bien y el informe es JSON; `run_scenario` con un trabajo que no pasa sale con otro código |
| `test_whole_run` | `udp_stream` → `validate` → `create_job` → `start` → `wait` → `report`, con `stats` mientras envía |
| `test_stop_an_endless_job` | `stop` y `wait` dan `cancelled`; `wait` con `timeout` da `TimeoutError` y el trabajo sigue |
| `test_example_stops_what_it_started` | el intermediario se traga la respuesta de `start`: `run_scenario.py` sale con error y el trabajo, que no acaba solo, queda `cancelled` |
| `test_reserve` | dentro del `with` otra clave recibe `ConflictError` `port_reserved` y un trabajo propio corre; al salir no queda reserva |
| `test_reserve_renews` | con `ttl_sec=5` sigue `active` a los 7 s |
| `test_reserve_lets_go_if_it_does_not_get_it` | con un drone que tarda, `timeout` corto: `TimeoutError`, y la reserva no queda en `GET /leases` |
| `test_reserve_refused` | el puerto 2: `ConflictError` `port_leased` |
| `test_retry_creates_one_job` | un intermediario en `127.0.0.1` se traga la primera respuesta de `POST /jobs`: hay un solo trabajo |
| `test_start_is_not_repeated` | lo mismo con `start`: `ConnectionFailed`, y una sola petición |
| `test_typed_errors` | cada clase con el Controller de verdad (401, 403, 404, 409, 422 con `issues`) y con un servidor de mentira (429 con y sin `Retry-After`, 413 sin cuerpo, 500 con HTML, 5 MiB, corte a mitad) |
| `test_key_not_shown` | ni en `repr`, ni en `str`, ni en el rastro completo de cada error, ni con un salto de línea en la clave |
| `test_redirect_does_not_leak_key` | 302 a otro servidor y al mismo: ninguno recibe otra petición |
| `test_system_proxy_is_not_used` | con `http_proxy` puesto a un servidor de mentira, no le llega nada |
| `test_no_clear_text_beyond_this_computer` | `http://192.0.2.1` y `http://example.test`: `ValueError` sin conectar |
| `test_tls` | con `ca_file` funciona; sin él, `ConnectionFailed` y un solo intento |
| `test_calls_match_openapi` | cada método y ruta que usa el SDK, con sus parámetros, está en `controller/openapi.json` |
| `test_models_match_openapi` | los campos de `models.py`, en las dos direcciones, y los estados finales de `wait()` |

- Todo en `127.0.0.1`. Ningún test arranca el Controller con otra dirección.
- La tanda entera, en menos de un minuto.

## Criterios de aceptación
- [x] Los tests de arriba, y los 75 en las cinco configuraciones sin avisos
- [x] Ningún `import` fuera de la biblioteca estándar
- [x] Funciona con Python 3.10: nada de sintaxis ni de módulos posteriores (comprobado leyendo y con `ast`; aquí solo hay 3.14 y 3.12)
- [x] No se modificó ningún archivo fuera del alcance
- [x] Comandos de test exactos y resultados reales en el informe

## Riesgos y rollback
- El hilo que renueva una reserva mantiene el puerto aunque el programa principal se quede colgado. Es lo que hace cualquier cliente que renueva solo; `ttl_sec` no lo limita. Lo dirá el `README.md` del SDK.
- Un `ConnectionFailed` en `start` deja la duda de si arrancó: la documentación dice que se mire `job(id)`.
- Volver atrás: `git revert` del commit. No toca ningún programa.

## Cambios en la revisión (Opus, con test en rojo primero)
- Reservar otra vez un puerto recién soltado fallaba con `lease_not_ready`: ahora se reintenta.
- Un escenario de más de 1 MiB daba «conexión cortada» tras tres intentos: ahora, 413 sin mandar nada.
- Una redirección con una dirección rota lanzaba un `ValueError` de Python: ahora, `OstinatoError`.
- `port()` escribía `streams` vacío y el Controller lo rechazaba junto a `astf`: ahora no lo escribe.
- Tipos de retorno en `Client`, que faltaban.

## Aprobaciones
- Revisión de Opus: aprobada el 2026-12-31
- Aprobación del usuario: no hace falta (riesgo medio, sin dependencias, descargas ni red real)
