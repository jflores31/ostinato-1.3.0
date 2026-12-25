# Brief de implementación — OST-500c: tasas exactas en un puerto Interleaved

- **Plan:** `docs/superpowers/plans/2026-12-24-ostinato-next-fase4-api-seguridad-protocolos-gui.md`, tarea OST-500c (D6)
- **Riesgo (§34.7):** medio — cambia lo que envía un puerto, solo si se pide
- **Worktree:** `.claude/worktrees/next-fase4-dd22ba`, rama `JeshuF/next-fase4-dd22ba`, base: el commit de OST-500b

## Objetivo
Con la opción puesta en un puerto, cada stream sale a 1 % o menos de la tasa pedida. Sin ella, los mismos paquetes en el mismo orden que hoy.

## Comportamiento actual (evidencia)
- `interleavedPlan()` (`server/packetlistcount.h`): la vuelta es el hueco más largo, al menos 100 pasos, y se repite. 1000, 7 y 5 pps dan una vuelta de 200 ms con 2 paquetes del segundo: 10 pps, un 42,9 % de más. `docs/next/SCENARIO_FORMAT.md:179` lo explica.
- La usan `AbstractPort::updatePacketListInterleaved()` y `interleavedScheduleReport()` (`server/schedulereport.h`).
- La configuración del puerto se aplica en `AbstractPort::canModify()` y `modify()`; en la GUI, en `Port::updatePortConfig()` y `Port::modifiablePortConfig()` (`client/port.cpp`) y `PortConfigDialog`; en la CLI, en `checkTarget`/`setUp()` (`cli/clicommands.cpp`) y `readPort()` (`common/scenario.cpp`).

**Comprobado con un modelo** (`exact.py`, local): la cuenta en forma cerrada de abajo coincide con el recorrido paso a paso en 400 casos al azar, y en 20 000 combinaciones de 1 a 8 streams de 0,1 pps a 8 Mpps siempre hay un `k` de 1 a 100 que deja todos a 1 % o menos (mediana 3, 90 % hasta 14).

## Comportamiento deseado

### 1. El horario (`server/packetlistcount.h`)
```cpp
inline InterleavedPlan interleavedPlan(const QList<InterleavedRate> &rates, bool exactRates = false);
// Largest deviation, in %, of what a turn of the plan sends from the rates; 0 with no stream that has a rate
inline double interleavedDeviationPct(const QList<InterleavedRate> &rates, const InterleavedPlan &plan);
```
- Con `exactRates`, la vuelta es `k` veces el hueco más largo (mínimo 1000 ns), con el menor `k` de 1 a 100 que deja todos los streams a 1 % o menos. **Si ninguno llega** (por encima de unos 100 Mpps el hueco se redondea a ns enteros, y eso ya cuesta más del 1 %), el `k` con menor desviación: es lo mejor que se puede hacer, y el informe dice cuánto queda.
- La cuenta de paquetes de una vuelta `D` es cerrada, sin recorrerla: con `L = (D-1)/paso*paso` el último paso, `m = n1 > 0 ? n1-1 : 0`, son `L/gap1 + 1` si `m*gap1 >= L`, y si no `m + (L - m*gap1)/gap2 + 1`. Los productos no desbordan (hueco máximo 1e18, 100 vueltas son 1e20: si `k*hueco` no cabe en `quint64`, ese `k` no vale). Sin dividir por 0: `gap2` 0 cuenta como «a tope» (tasas de más de 1e9).
- Streams a tope (tasa 0) y los que no envían nada (`burstSize` 0) no cuentan para la desviación. Si no hay ninguno con tasa, `exactRates` no cambia nada.
- Una vuelta más larga da una lista más larga. Si no cabe, el error de memoria o de pasos de hoy (OST-500a): nunca vuelve al horario viejo en silencio.

### 2. El ajuste
- `common/protocol.proto`, `Port`: `optional bool exact_interleaved_rates = 13;  // off by default: the schedule of 1.3.0`.
- `pcapCapabilities()` añade `exact_interleaved_rates` a `features` (en orden alfabético). `legacyCapabilities()` no cambia, y los motores externos no la anuncian.
- `AbstractPort`: como `transmit_mode`, se niega con el puerto enviando y ensucia la lista solo si cambia.
- Ningún cliente se lo pide a un puerto que no la anuncia: se perdería sin avisar.

### 3. La CLI y el escenario
- Clave `exact_rates` (bool) del puerto. Con `transmit_mode` que no sea `interleaved`, `invalid_value` («only an interleaved port has it»).
- `run --scenario`: con un drone que no la anuncia, `unsupported_feature` en `ports[i].exact_rates`, antes de tocar nada. Sin la clave, el puerto queda con la opción **apagada** si envía en ese modo, para que el resultado no dependa de lo que hubiera; a un drone que no la anuncia no se le manda el campo.
- `schedule` usa la misma opción y añade `"exact_rates"` a cada puerto.
- `ports` enseña `exact_interleaved_rates` solo si el puerto la anuncia.
- `run --drone --port --streams` deja la opción como esté, igual que el modo.

### 4. La GUI
- `PortConfigDialog`: una casilla `Exact rates` bajo `Interleaved Streams`, activa solo con ese modo y si el puerto la anuncia. Tooltip: `Sends each stream within 1% of its rate, with a longer packet list. Without it, streams of very different rates can be far from theirs.` Si el puerto no la anuncia: `This drone does not have it.`
- Debajo, una línea con la desviación de hoy de los streams del puerto: `Largest deviation from the rates: 42.9%`, y si pasa del 1 % sin la opción, ` - Exact rates corrects it`. Se vuelve a calcular al marcarla. Sin streams con tasa, no se ve. Usa `interleavedDeviationPct()`: sin recorrer la vuelta, la GUI no espera.
- Texto normal, sin color como único aviso, con `accessibleName` y en el orden de tabulación.
- `Port::modifiablePortConfig()` la incluye: una sesión la guarda y la repone. Al abrir una sesión en un drone que no la anuncia, se quita del cambio y se escribe un aviso en el registro.

## Alcance permitido
`server/{packetlistcount.h,schedulereport.h,abstractport.cpp}`, `common/{protocol.proto,enginecapabilities.cpp,scenario.h,scenario.cpp}`, `cli/clicommands.cpp`, `client/{port.h,port.cpp,portgroup.cpp,portswindow.cpp,portconfigdialog.h,portconfigdialog.cpp,portconfigdialog.ui,CMakeLists.txt}`, `tests/CMakeLists.txt`, `tests/fakedrone.h` y `tests/{tst_packetlistcount,tst_schedulereport,tst_enginecapabilities,tst_scenario,tst_cli,tst_myservice,tst_portgroup,tst_portconfigdialog}.cpp` (el último, nuevo).

## Fuera de alcance
- `docs/`, `README.md`, `CLAUDE.md` y `.claude/`: los escribe Opus.
- El `FIXME` de `interleavedPlan()` sobre `np1` y `nb1`: el horario de siempre no cambia. Encenderla por defecto. Fixtures de `tests/compat/`.

## Interfaces y compatibilidad
- Un campo nuevo y opcional: la 1.3.0 y python-ostinato lo ignoran. Una sesión sin él se guarda igual que hoy, byte por byte.
- `order_hash` y todos los números de `schedule` sin la opción, idénticos.

## Tests (escritos y vistos fallar antes)
- `tst_packetlistcount`: `defaultPlanUnchanged` (las filas de `interleavedPlanAsToday`, sin tocarlas); `exactPlanCountsAsTheWalk` (200 casos con semilla fija: la cuenta cerrada contra `forEachInterleavedPacket()`); `exactPlan_data`: 1000/7/5 (vuelta de 1 s, desviación 0), 1009/503/7, 1000/0,1, ráfagas de 5 con pps, 148 809 523 pps (no llega al 1 %, y elige el mejor), 1e-9 pps (no desborda), solo a tope, un stream vacío.
- `tst_schedulereport`: `exactRates_data` (1000/7/5 → 1000, 7 y 5 pps; tasas al azar con semilla fija, todas a ≤ 1 %) y las filas de hoy sin cambios.
- `tst_enginecapabilities`: la anuncia pcap y no la 1.3.0.
- `tst_scenario`: `exact_rates` en secuencial y de otro tipo.
- `tst_cli`: `oldDroneRefusesExactRates` (código de salida y ningún cambio en el drone), `exactRatesReachTheDrone`, `scenarioWithoutTheKeyTurnsItOff`, y `schedule` con la opción.
- `tst_myservice`, con `BenchPort`: con la opción, 1000/7/5 da 1012 paquetes en una vuelta de 1 s; se niega con el puerto enviando; repetir el mismo valor no ensucia la lista.
- `tst_portconfigdialog`: activa solo con interleaved y con la función; el texto de la desviación con y sin ella; lo que se manda es solo el cambio.
- `tst_portgroup`: `sessionOnAnOldDroneDropsExactRates`.

## Criterios de aceptación
- [ ] Todos los tests de arriba, vistos en rojo y luego en verde. `tst_compatfixtures` sin tocar y en verde.
- [ ] ctest completo en `msvc-release` y `linux-asan`, 0 informes de ASan y UBSan. Opus pasa las otras tres y mira el diálogo en los seis temas.
- [ ] Sin avisos nuevos del compilador. Ningún archivo fuera del alcance.
- [ ] El informe da los comandos exactos y su salida real.

Los guiones son los de OST-500a.

## Riesgos y rollback
- Hasta 100 veces más memoria que la lista de hoy: por eso está apagada y el límite de memoria manda.
- Rollback: `git revert`. Una sesión guardada con el campo se abre igual en la versión anterior, que lo ignora.

## Aprobaciones
- Revisión de Opus: aprobada
- Aprobación del usuario: aprobada con el plan (D6): «apruebo el plan con tus recomendaciones», 2026-12-24. La prueba en vivo por el loopback necesita su permiso aparte.
