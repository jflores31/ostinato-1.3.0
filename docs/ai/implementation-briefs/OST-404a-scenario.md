# Brief de implementación — OST-404a: escenario versionado, unidades de tasa y duración (GEN-001, GEN-003, GEN-004)

- **Plan:** `docs/superpowers/plans/2026-12-18-ostinato-next-fase3-motores-generacion-cli.md`, «Tarea OST-404a». Este brief manda donde concreta o corrige el plan.
- **Riesgo (§34.7):** medio — la CLI lee un JSON que puede venir de fuera y con él cambia y arranca varios puertos. No cambian drone, el RPC ni la GUI, salvo un tooltip.
- **Worktree:** `.claude/worktrees/next-fase3-a8861c`, rama `JeshuF/next-fase3-a8861c`, base `c98ce15`

## Objetivo
Un documento JSON que describe qué transmite cada puerto de cada drone, con la tasa en la unidad que elija el usuario y la duración en segundos. `ostinato-cli validate` lo comprueba y `ostinato-cli run --scenario` lo ejecuta en todos sus puertos.

## Comportamiento actual (evidencia)
- `ostinato-cli run` transmite un `.ostm` en un puerto de un drone (`cli/clicommands.cpp:425`, `transmit()`). Las órdenes y sus opciones están en `runCommand()` (`:643`).
- La tasa de un stream es `packets_per_sec` o `bursts_per_sec` (`common/protocol.proto:98-99`). El campo Bits/Sec de la GUI es de línea: cuenta la trama con FCS más 20 bytes (`client/ratecalc.h:30-38`), pero ningún texto lo dice.
- No hay duración: solo recuentos, `num_packets` y `num_bursts` (`common/protocol.proto:92-93`).
- `validateStreams()` y `ValidationIssue` ya existen (`common/enginecapabilities.h:68-73`); la CLI no los usa.
- **JSON de protobuf 36.2, comprobado con un programa** (`out/ost404a/json.cpp`): escribe los protocolos como `"[OstProto.mac]"` y los vuelve a leer byte por byte; una clave desconocida es un error, también dentro de un protocolo. **Deja pasar:** un campo `required` ausente (responde OK con `IsInitialized()` a false), `"NaN"` en un `double` y una clave repetida (gana la última).
- **`goto` no tiene destino:** `StreamControl` solo tiene `next`, y con `e_nw_goto_id` drone repite la lista desde el principio (`server/abstractport.cpp:480-497`).
- **El modo intercalado no mira ni los recuentos ni `next`** (`updatePacketListInterleaved()`): transmite hasta que alguien lo para.
- `modifyPort` cambia `transmit_mode` y se niega si el puerto transmite (`server/myservice.cpp:157`).

## Comportamiento deseado

### Documento
```json
{
  "format": "ostinato-scenario",
  "version": 1,
  "ports": [
    {
      "agent": "127.0.0.1:7878",
      "port": "eth1",
      "transmit_mode": "sequential",
      "streams": [
        {
          "stream": {"stream_id": {"id": 1}, "core": {"is_enabled": true, "frame_len": 128}, "protocol": []},
          "rate": {"value": 10, "unit": "line_percent"},
          "duration_sec": 2.5
        }
      ]
    }
  ]
}
```
- `stream` es el JSON de protobuf de `OstProto::Stream`, con los nombres de campo del `.proto`.
- Son obligatorios `format`, `version`, `ports`, `agent`, `port`, `streams` y `stream`, y no puede haber listas vacías. `transmit_mode` es `sequential` si falta. `rate` y `duration_sec` son opcionales.
- `agent` es `host[:puerto]`, como `--drone`. `port` es un id si es un número y, si no, el nombre exacto, como `--port`; en el JSON es siempre un texto.
- **`is_enabled` es false si falta** (`common/protocol.proto`), y un stream desactivado no se envía. No cambies ese valor por defecto; un puerto sin ningún stream activado es un aviso `invalid_value` en `streams`, para que nadie crea que ha transmitido.
- Unidades: `pps`, `bps_l1`, `bps_l2` y `line_percent`.
- El token y los certificados no van nunca en el documento.
- **Límites:** 16 MiB por archivo (se leen como mucho 16 MiB + 1), 64 puertos y 100 000 streams por puerto.

### Tasa
L es la longitud media con FCS, en `double`: `frame_len`; `(min+max)/2` si varía, o `min` si min > max; y con IMIX, `(7·64 + 4·594 + 1518)/12`. No uses `StreamBase::frameLenAvg()`: redondea a entero y obliga a crear los protocolos de cada stream.

| Unidad | Paquetes por segundo |
|---|---|
| `pps` | el valor |
| `bps_l2` | bps / (8·L) |
| `bps_l1` | bps / (8·(L+20)) |
| `line_percent` | valor/100 · velocidad / (8·(L+20)) |

- Los 20 bytes son `kEthOverhead` (`common/packet.h:81`).
- Con `unit` de paquetes, el resultado va a `packets_per_sec`. Con ráfagas, `bursts_per_sec` = pps / `packets_per_burst`.
- Si hay `rate`, sustituye a la tasa que traiga el stream.
- El valor es finito y mayor que 0, y `line_percent` llega como mucho a 100.
- `line_percent` sin velocidad conocida (0 o ausente) es un aviso `out_of_range`.

### Duración
- `num_packets = round(pps · T)` o `num_bursts = round(ráfagas/s · T)`, con la tasa que quede después de aplicar `rate`. El resultado va de 1 a 2^32 - 1; fuera de ahí, `out_of_range`.
- T es finita y mayor que 0.
- Es un aviso `invalid_value` en un stream con `mode` continuo o con tasa 0 (velocidad máxima), porque no hay recuento que calcular.
- Es un aviso `unsupported_feature` en un puerto intercalado, que no respeta los recuentos.
- Con un stream que vuelve al principio (`e_nw_goto_id`), la duración es la de cada vuelta. Se documenta.

### `common/scenario.h`
Las estructuras y funciones del plan, con estos cambios:
- **Sin `seed`:** la añade OST-404b, que es quien la usa. Hasta entonces es una clave desconocida: aceptarla sin efecto haría creer que la ejecución se repite.
- `ScenarioStream` y las demás, iguales. `scenarioFromJson()` hace todas las comprobaciones del documento, y llama a `validateScenario()` al final. Si hay algún aviso devuelve `nullopt`.
- `scenarioStreams()` devuelve los streams listos para drone (con `rate` y `duration_sec` aplicados) y añade a `*issues` lo que no se pueda aplicar.
- Constantes `kMaxScenarioBytes`, `kMaxScenarioPorts` y `kMaxScenarioStreams`.

**Avisos.** Reutiliza `ValidationIssue`, con `kMaxValidationIssues` como tope. `field` es la ruta dentro del documento (`ports[0].streams[2].rate.value`), con índices que empiezan en 0. Los de `validateStreams()` empiezan por `stream[i].`: en el escenario pasan a `ports[p].streams[i].stream.`.

| `code` | Cuándo |
|---|---|
| `too_large` | más bytes, puertos o streams que el límite |
| `invalid_json` | no es JSON, o la raíz no es un objeto |
| `unsupported_version` | `version` mayor que 1; `reason` dice cuál se admite |
| `unknown_key` | una clave que no está en este documento; `field` la nombra |
| `missing_field` | falta un campo obligatorio, también `stream_id` dentro de `stream`, o una lista está vacía |
| `invalid_value` | un tipo que no toca, un valor no válido (también `NaN` o negativo en `packets_per_sec` y `bursts_per_sec`), `format` distinto |
| `invalid_stream` | protobuf rechaza `stream` |
| `duplicate_stream_id` | dos streams del mismo puerto con el mismo id |
| `duplicate_port` | el mismo `agent` y `port` dos veces |
| `out_of_range`, `unsupported_feature` | los de arriba y los de `validateStreams()` |

- El texto de protobuf cita posiciones («near 1:30 (offset 29)») del trozo que se le pasa, no del archivo del usuario: quítalas. Ningún texto del documento va entero en un aviso: recórtalo a 200 caracteres.
- Un `format` distinto y una `version` mayor paran la lectura: solo sale ese aviso, no los de las claves nuevas.

### CLI
```
ostinato-cli validate <escenario> [--online [conexión]]
ostinato-cli run --scenario <escenario> [--replace-streams] [--timeout s] [--report archivo.json] [conexión]
```
- **`validate`** sin `--online` no abre ninguna conexión. Con `--online` se conecta a cada `agent`, busca el puerto y comprueba la velocidad y las capacidades (`getCapabilities`, o `legacyCapabilities()` sin el bit). No cambia nada en drone. El `--drone` del plan sobra: los agentes ya están en el documento.
- **Un documento con avisos** sale con `Input` (2): `error.code` es `invalid_scenario`, y `issues` es la lista de `{code, field, reason, recommendation}`. Un archivo que no se puede abrir es `open_failed`.
- **`validate` correcto:** `ok`, `agents` (los drones que nombra el documento; añadido en la revisión), `ports` y `streams` (cuántos).
- **`run`** lleva `--scenario`, o bien `--drone`, `--port` y `--streams`; las dos formas a la vez, o ninguna completa, son `Usage`.
- **Conexión:** `--token-file`, `--tls` y `--pin` valen para todos los agentes. Deja un comentario `shortcut:` con ese límite. Una sola conexión por agente, comparando `host:puerto` ya normalizado.
- **Pasos de `run --scenario`:**
  1. Lee y valida el documento, lee el token y abre el informe, antes de conectar.
  2. Se conecta a todos los agentes y comprueba todos los puertos: existe, no transmite (`port_busy`), no tiene streams o hay `--replace-streams` (`port_has_streams`), velocidad y capacidades. Dos entradas que acaban en el mismo puerto (por id y por nombre) son `duplicate_port`. **Hasta aquí no ha cambiado nada en ningún drone.**
  3. En cada puerto: `modifyPort` solo si cambia `transmit_mode`, y después la misma secuencia de ahora (`deleteStream` … `build`). Si uno falla, no transmite ninguno.
  4. Lee los contadores de todos y los arranca en el orden del documento.
  5. Espera a que paren todos. `--timeout` es uno para el conjunto; al vencer, para los que sigan.
  6. Si algo falla con puertos ya arrancados, incluido un agente que se pierde, para los demás antes de salir.
- **Resultado:** `ports`, una lista con los mismos campos que da hoy `run` para su puerto (`port`, `transmit_mode`, `streams`, `tx_pkts`, `tx_bytes`, `tx_attempts`, `tx_failures`, `tx_seconds`, `stream_stats`) más `agent`. Un error con un puerto concreto dice cuál en `error.agent` y `error.port`.
- **Espera de los contadores:** hoy `settlePortStats()` tarda al menos 1,2 s por puerto. Con varios, espera una vez y los lee todos, no uno detrás de otro.
- **Reutiliza, no copies:** `transmit()` se parte en pasos que valen para una lista de puertos, y `run --streams` pasa a ser una lista de uno. Su JSON, sus códigos de salida y el orden de sus llamadas no cambian: los tests actuales de `tst_cli` pasan sin tocarlos.

### GUI y documentos
- `client/streamconfigdialog.ui`: `toolTip` nuevo en `rbBitsPerSec` y `leBitsPerSec`: «L1: frame + FCS + 20 bytes of preamble and inter-frame gap».
- `docs/next/SCENARIO_FORMAT.md`, en inglés: el documento, las unidades con sus fórmulas, la duración, los límites, los códigos y un ejemplo completo (el de `tests/data/scenarios/`). Enlázalo en `docs/next/README.md`.
- `README.md` y `kUsage`: las dos órdenes. `CLAUDE.md`: una línea en la estructura del proyecto.

## Alcance permitido
- **Crear:** `common/scenario.{h,cpp}`, `docs/next/SCENARIO_FORMAT.md`, `tests/tst_scenario.cpp`, `tests/data/scenarios/`.
- **Modificar:** `common/CMakeLists.txt`, `cli/clicommands.cpp`, `client/streamconfigdialog.ui`, `tests/CMakeLists.txt`, `tests/tst_cli.cpp` (solo añadir), `tests/fakedrone.h` (`modifyPort` y lo que haga falta para distinguir puertos), `docs/next/README.md`, `README.md`, `CLAUDE.md`.

## Fuera de alcance
- La semilla, las listas de longitudes y los modificadores nuevos (OST-404b).
- Escenarios en la GUI, y convertir un `.ostm` en escenario.
- `drone`, `rpc/`, `common/protocol.proto` y los fixtures de `tests/compat/`.
- Un token o un pin distinto por agente.

## Interfaces y compatibilidad
- **Protobuf y RPC:** sin cambios. **Sesiones y PCAP:** sin cambios.
- **Hacia atrás:** `run --streams` igual que ahora. Un drone 1.3.0 vale: usa `legacyCapabilities()`.

## Dependencias y licencia
Ninguna nueva. `google/protobuf/util/json_util.h` está en el `libprotobuf` que ya se enlaza. Archivos nuevos con la cabecera GPL del repo (como `client/themedlogo.h`).

## Tests
Primero los tests, y verlos fallar.

**`tst_scenario`** (con `ost_add_test()`, `LIBS ostproto ostversion`, y `OST_SCENARIO_DIR`):
- `roundTripKeepsEverything`: `scenarioToJson()` y vuelta, con un protocolo MAC de 48 bits y un `hexDump` con bytes 0x00 y 0xff;
- `exampleFilesAreValid`: los de `tests/data/scenarios/`, que son los de la documentación;
- `rejects_data`: una fila por código de la tabla, con su `code` y su `field`. Incluye `seed`, `goto_stream_id` dentro de `control`, `stream_id` ausente, `"NaN"` y negativo en `packets_per_sec`, `version` 2 con claves nuevas (un solo aviso) y un número donde va un texto, y un puerto sin streams activados;
- `limits`: 16 MiB + 1, 65 puertos y 100 001 streams;
- `issuesAreCapped`: 1000 errores dan `kMaxValidationIssues`, y un nombre de clave de 1 MiB no aparece entero;
- `rateUnits_data`: 1 Gb/s de L1 con 64 bytes da 1 488 095,24 pps, y de L2, 1 953 125; el 10 % de 1000 Mb/s con 1518 bytes da 8127,44; IMIX, intervalo impar (64 a 65) y ráfagas; `line_percent` sin velocidad, 0 y 101;
- `durationToCount_data`: 10 000 pps durante 2,5 s dan 25 000 paquetes; ráfagas; un recuento que redondea a 0; uno mayor que 2^32 - 1; modo continuo; tasa 0; puerto intercalado.

**`tst_cli`** (filas nuevas):
- `validateReportsIssuesAsJson`: sale con 2 y no abre conexión;
- `validateOnlineChecksThePort`: `line_percent` sin velocidad y un protocolo que el manifiesto no tiene; `FakeDrone::changes` queda vacío;
- `runScenarioAgainstFakeDrone`: dos `FakeDrone`, uno de ellos con dos puertos; tasas, recuentos y `modifyPort` llegan a su puerto, y el informe tiene tres entradas;
- `runScenarioChangesNothingIfAPortFails_data`: ocupado, con streams, inexistente y repetido por id y por nombre; ningún drone recibe cambios;
- `runScenarioStopsTheOthers`: un agente que se pierde durante el TX; el otro recibe `stopTransmit`;
- `runNeedsOneSource`: `--scenario` con `--streams`, y sin ninguno.

## Criterios de aceptación
- [x] Los tests nuevos se vieron fallar antes de implementar y pasan después (`durationToCount` cayó con el código vacío en vez de dar `FAIL`, y `runNeedsOneSource` ya pasaba: entonces todo era `usage`)
- [x] Los tests anteriores de `tst_cli` pasan sin cambios
- [x] ctest entero en las cinco configuraciones, sin avisos nuevos del compilador ni informes de ASan o UBSan
- [x] No se modificó ningún archivo fuera del alcance
- [x] Comandos de test exactos y resultados reales en el informe

### Comandos
El implementador, en `msvc-release`: `powershell.exe -NoProfile -ExecutionPolicy Bypass -File out/ost404a/dev.ps1 tst_scenario tst_cli tst_accessiblenames tst_streamdialog`. Las cinco configuraciones las pasa Opus en la revisión.

## Riesgos y rollback
- **Un documento de fuera arranca tráfico en puertos que el usuario no espera.** Todo se comprueba antes de cambiar nada; un puerto con streams exige `--replace-streams`; y `validate` permite mirarlo antes.
- **Partir `transmit()` rompe `run --streams`.** Lo cubren los tests que ya hay.
- **Los arranques no son simultáneos:** van uno detrás de otro, separados por una llamada RPC. Se documenta.
- **Rollback:** revertir el commit. Ningún archivo de usuario cambia de formato.

## Aprobaciones
- Revisión de Opus: hecha (`qt-cpp-review` con su linter y `ecc:security-review`, por el JSON externo). Corregido, con su test cuando cambia un resultado:
  - **el token iba a todos los agentes que nombre el documento,** que puede venir de otra persona. En el commit solo quedó advertido y con la lista `agents` de `validate`; corregido después, en un commit aparte: sin `--tls --pin`, la CLI solo manda el token a este equipo y a los agentes de `--allow-agent`, y si hay otro no se conecta a ninguno (`agent_not_allowed`, 2);
  - un JSON mal formado dice en qué byte falla;
  - la interfaz de una dirección IPv6 de enlace local (`%Eth0`) conserva sus mayúsculas: en Linux cuentan;
  - al fallar una ejecución, cada parada espera 5 s como mucho y no 20;
  - el nombre del agente se recorta en los errores.
- Desviaciones del implementador, aceptadas: `parseAgentAddress()` pasa a `common/scenario.h`; los avisos de valores salen en una segunda pasada, cuando la estructura ya es correcta; un número de 2^63 o más y un enum desconocido son avisos; `--online` comprueba también el modo de transmisión.
- Límites conocidos, documentados: un mismo drone escrito de dos formas (`localhost` y `127.0.0.1`) no se detecta como repetido, y de una clave repetida cuenta la última.
- Aprobación del usuario: no hace falta (riesgo medio, sin dependencias, descargas ni tráfico real).
