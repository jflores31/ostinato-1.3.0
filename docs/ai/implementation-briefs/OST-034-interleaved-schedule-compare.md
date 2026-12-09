# Brief de implementación — OST-034: comparación del horario de Interleaved

- **Plan:** "Ostinato Next Plan Maestro", "Mejoras pendientes", punto D55 (revisión de OST-033).
- **Riesgo (§34.7):** medio.
  - Cambia qué paquetes construye drone en modo Interleaved cuando la lista dura más de 1 s: aparecen los que faltaban.
  - Toca una línea de código y su test. No toca el `.proto`, el RPC ni la GUI.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `15c7c49` (ya en el PR #1).

## Objetivo
`forEachInterleavedPacket()` (`server/packetlistcount.h`) trata un stream como "todavía no" solo si su hora programada es posterior a la del paso. Para eso compara el par (segundos, nanosegundos) de forma lexicográfica.

## Decisiones del usuario (2026-12-09)
- Pidió la tarea: "Hacer D55".
- **Prueba en vivo:** "Sí, sin tráfico (Recomendado)". Sesión generada en Interleaved con dos streams a 10 y 3 paquetes/s, solo build, sin Start y solo UIA. Antes del arreglo se esperan 100 y 3 paquetes; después, 100 y 30.
- **Push:** "Sí, al PR #1 (Recomendado)", cuando pase la revisión.

## Corrección del plan y del brief de OST-033
D55 decía que un paquete podía salir "hasta 1 s tarde". Es peor: el stream se queda **parado el resto de la lista** si ningún paso posterior tiene tantos nanosegundos como su hora programada.

Opus lo simuló con una réplica del helper y los valores que calcula `updatePacketListInterleaved()` (modo paquetes):

| Tasas (paquetes/s) | Lista | Hoy | Lexicográfica | Tasa × duración |
|---|---|---|---|---|
| 10 y 3 | 10 s | 100 y 3 | 100 y 30 | 100 y 30 |
| 10 y 7 | 10 s | 100 y 7 | 100 y 70 | 100 y 70 |
| 7 y 3 | 14,29 s | 7 y 3 | 99 y 43 | 100 y 42,86 |
| 10 y 1 | 10 s | 100 y 10 | 100 y 10 | 100 y 10 |
| 100 y 3 | 1 s | 100 y 3 | 100 y 3 | 100 y 3 |
| 10 y 10 | 10 s | 100 y 100 | 100 y 100 | 100 y 100 |

**Cuándo pasa:** la lista tiene que durar más de 1 s, es decir, el stream más rápido va a menos de 100 paquetes/s o alguno a menos de 1 paquete/s (`duration` es al menos `minGap*100`). Además, la separación de un stream no es múltiplo de `minGap`.

**Ejemplo, con 3 paquetes/s:** el paquete 3 está programado a 0,999999999 s, pero con pasos de 0,1 s ningún paso tiene 999 999 999 ns, así que no vuelve a salir hasta el final de la lista.

## Comportamiento actual (evidencia del scout, verificada por Opus en `15c7c49`)
- **La comparación**, en `server/packetlistcount.h:179`: `if ((schedSec.at(i) > sec) || (schedNsec.at(i) > nsec)) continue;`, con el comentario de `:178`.
  - La condición de salida del bucle (`:206`) sí es lexicográfica.
  - Es la misma comparación que había antes de OST-033 (`server/abstractport.cpp:729` y `:806` en `8f9490c`).
- **Llamadores:** `server/abstractport.cpp`, `updatePacketListInterleaved()`:
  - el paso que cuenta (`:700-731`) y el que construye (`:751-783`);
  - `minGap` y `duration` se calculan en `:614-631` y `:672-681` (`if (duration < minGap*100)`), y `durSec`/`durNsec` en `:685-686`.
- **Hora de cada paquete:** cada paquete lleva la hora del paso (`server/abstractport.cpp:776`; `appendToPacketList` en `server/pcaptxthread.cpp:175-183`). Los retardos de la TX salen de las diferencias entre esas horas (`server/pcaptxthread.cpp:616-623`).
- **Tests:** los cinco tests de Interleaved (`tests/tst_packetlistcount.cpp:289-417`) usan `durSec` 0, así que ninguno cubre una lista de más de 1 s.
- **Ninguna otra comparación de pares de tiempo** del árbol es así:
  - `server/timespecops.h:18-20`, `server/timevalops.h:23-25` y la marca T-Tag (`server/abstractport.cpp:708-710`) comparan de forma lexicográfica;
  - el resto son acarreos o diferencias.

## Comportamiento deseado
- **En `server/packetlistcount.h:179`**, un stream está "todavía no" solo si:
  - `schedSec > sec`, o
  - `schedSec == sec` y `schedNsec > nsec`.

  La expresión va en el mismo sitio, sin funciones nuevas.
- **Nada más cambia:**
  - el orden de los streams en cada paso;
  - los acarreos, el paso y la condición de salida;
  - la hora de rejilla de cada paquete.
- **El comentario del helper** (`:148-158`) dice que un stream envía su ráfaga en el primer paso cuya hora es igual o posterior a la programada.

## Alcance permitido
- `server/packetlistcount.h`: la comparación de `:179` y el comentario.
- `tests/tst_packetlistcount.cpp`.
- La sección "Informe del implementer" de este brief.

## Fuera de alcance
- `server/abstractport.cpp`: no hace falta cambiarlo.
- El modo secuencial.
- Que los paquetes vayan en la rejilla de `minGap`: es el diseño de upstream (FIXME de `server/abstractport.cpp:550-552`), y limita la precisión de la tasa a la de la rejilla.
- D38, G35, G36, G43 y E42.
- La GUI, el `.proto`, el RPC, `README.md` y `docs/next`.
- El About (`client/mainwindow.cpp:439`, `:449`, `client/about.ui`): no se toca nunca.

## Interfaces y compatibilidad
- Sin cambios de firma.
- Sin cambios en el cable ni en los archivos.

## Dependencias y licencia
Ninguna nueva.

## Tests (TDD: primero en rojo)
En `tests/tst_packetlistcount.cpp`, con los `Visit` y `perPacket()` de hoy:
- **`interleavedDueAcrossSecond`:**
  - un stream `perPacket(700'000'000)`, con `minGap` 500 000 000, `durSec` 3 y `durNsec` 0, y un visitante que añade todo;
  - visitas esperadas, como `(index, sec, nsec)`: `(0,0,0)`, `(1,1,0)`, `(2,1,500000000)`, `(3,2,500000000)`;
  - `burstSec.burstNsec`, en el mismo orden: 0,0, 0,7, 1,4 y 2,1;
  - devuelve `true`.
- **`interleavedRatesOverTenSeconds`**, con dos streams como los de la prueba en vivo:
  - `perPacket(100'000'000)` y `perPacket(333'333'333)`, con `minGap` 100 000 000, `durSec` 10 y `durNsec` 0;
  - el stream 0 tiene 100 visitas y el stream 1, 30;
  - las cinco primeras del stream 1 son `(0,0)`, `(0,400000000)`, `(0,700000000)`, `(1,0)` y `(1,400000000)`, y la última es `(9,700000000)`;
  - la visita del índice 3 tiene `burstSec.burstNsec` igual a 0,999999999.
- Los cinco tests de Interleaved que ya existen pasan sin cambios.

### Rojo esperado
- `interleavedDueAcrossSecond`: 1 visita en vez de 4.
- `interleavedRatesOverTenSeconds`: el stream 1 da 3 visitas en vez de 30.
- El informe copia la salida real.

## Criterios de aceptación
- [ ] El rojo real de arriba, en el informe.
- [ ] **Windows:** build sin avisos nuevos y `ctest --preset msvc-release` con 35/35. Opus repite el build y `ctest` en WSL (`linux-release`).
- [ ] **Linter:** `python <qt_review_lint.py>` sobre los dos archivos, sin hallazgos nuevos en las líneas tocadas.
- [ ] `git diff --check` limpio. Solo cambian los archivos del alcance; nada del About.
- [ ] El informe trae los comandos exactos y su salida real.

## Riesgos y rollback
- **En esos casos, la lista lleva más paquetes:** los que faltaban. El tope de memoria de OST-032 sigue aplicándose.
- **Rollback:** `git revert` del commit de la tarea.

## Aprobaciones
- Revisión de Opus: PASS en una ronda (2026-12-09).
- Usuario: riesgo medio, sin dependencias ni red. Prueba en vivo aprobada ("Sí, sin tráfico (Recomendado)"); la hace Opus. Push al PR #1 aprobado ("Sí, al PR #1 (Recomendado)").

## Informe del implementer
- **Archivos:** `server/packetlistcount.h` (comparación y comentario), `tests/tst_packetlistcount.cpp` (dos tests y sus declaraciones), este informe.
- **Desviaciones del brief:** ninguna.
- **Decisiones mínimas:**
  - La comparación queda en el mismo sitio: `(schedSec > sec) || ((schedSec == sec) && (schedNsec > nsec))`.
  - El comentario de la línea de "todavía no" también dice "seconds first".
  - Los tests declaran `interleavedDueAcrossSecond` e `interleavedRatesOverTenSeconds` tras `interleavedZeroMinGap`.
- **Rojo real:**
  - Comandos: `cmake --build --preset msvc-release --target tst_packetlistcount`, luego `.\out\build\msvc-release\tst_packetlistcount.exe -o 'out\ost034-plc.txt,txt'`.
  - `FAIL!  : TestPacketListCount::interleavedDueAcrossSecond() Compared values are not the same` con `Actual (visits.size()): 1`, `Expected (4): 4`.
  - `FAIL!  : TestPacketListCount::interleavedRatesOverTenSeconds() Compared values are not the same` con `Actual (slow.size()): 3`, `Expected (30): 30`.
  - `Totals: 34 passed, 2 failed, 0 skipped, 0 blacklisted, 12ms`.
- **Verde:**
  - Mismo build y ejecución tras el cambio: `Totals: 36 passed, 0 failed, 0 skipped, 0 blacklisted, 14ms`.
  - Build completo (`cmake --build --preset msvc-release`): solo los avisos previos `nativefileformat.cpp(497)` y `(531)` C4068.
  - `ctest --preset msvc-release`: `100% tests passed, 0 tests failed out of 35`.
- **Linter:** `qt_review_lint.py` sobre los dos archivos: sin salida (sin hallazgos).
- **Búsquedas:** `git diff --check` limpio (código 0). `git status --short`: `M server/packetlistcount.h`, `M tests/tst_packetlistcount.cpp` y el brief sin seguimiento; nada del About.
- **No ejecutado / riesgos:** WSL (`linux-release`) no se ejecutó, lo hace Opus. La prueba en vivo la hace Opus. Sin commit ni push.

## Revisión de Opus (2026-12-09)
**Veredicto: PASS** en una ronda.

### Diff
- **`server/packetlistcount.h`:**
  - "todavía no" pasa a ser `(schedSec > sec) || ((schedSec == sec) && (schedNsec > nsec))`, en el mismo sitio;
  - no cambian el orden de los streams, los acarreos, el paso ni la condición de salida;
  - los dos comentarios dicen ya lo que hace el código.
- **`tests/tst_packetlistcount.cpp`:** los dos tests del brief, con los valores esperados que Opus calculó a mano y con la simulación. Los cinco tests de Interleaved que ya existían no cambian.

### Comandos (salida real)
- **Windows**, tras `touch` de `server/abstractport.cpp` y `tests/tst_packetlistcount.cpp`:
  - `cmake --build --preset msvc-release`: rc 0, `[6/7] Linking CXX executable tst_packetlistcount.exe`, sin avisos;
  - `ctest --preset msvc-release`: `100% tests passed, 0 tests failed out of 35`;
  - `tst_packetlistcount.exe`: `Totals: 36 passed, 0 failed, 0 skipped, 0 blacklisted`.
- **WSL** (`linux-release`):
  - build rc 0 (2 unidades), `all warnings/errors: 0`;
  - `ctest`: 35/35; `tst_packetlistcount`: `Totals: 36 passed, 0 failed`.
- **Linter** sobre los dos archivos: sin hallazgos.
- `git diff --check`: limpio.

### qt-cpp-review
- No hay hallazgos.
- Es una expresión booleana sobre `quint64`, sin hilos, memoria ni API nuevos.

## Prueba en vivo (2026-12-09)
**Condiciones:**
- Aprobada por el usuario ("Sí, sin tráfico (Recomendado)").
- `drone.exe -d -a 127.0.0.1` con `bin/drone.ini` `[PortList] Include=Adapter for loopback traffic capture`: escucha solo en `127.0.0.1:7878`, rechaza los 9 adaptadores que no son el loopback y usa solo `\Device\NPF_Loopback`.
- La GUI abrió con `-c` una sesión generada: el puerto de loopback en Interleaved, con dos streams Mac/Eth2/Payload de 64 bytes, a 10 y a 3 paquetes/s.
- Solo hubo Apply (build), sin Start ni tráfico. La GUI se cerró con UIA (`WindowPattern.Close`), sin teclas.

| | Antes (build de OST-033) | Después (OST-034) |
|---|---|---|
| Conjunto | `Interleaved single PacketSet of size 103` (lista de 10 s) | `Interleaved single PacketSet of size 130` |
| Paquetes (`q(0)`/`q(1)`) | 100 / 3 | 100 / 30 |
| Horas del stream de 3 paquetes/s | 0,0, 0,4 y 0,7 s; nada más en 9,3 s | 0,0, 0,4, 0,7, 1,0, 1,4, 1,7… 9,4 y 9,7 s |
| Cierre del conjunto | `repeatSize_ = 103` | `repeatSize_ = 130` |
| `PacketListAttrib` | 0 | 0 |

- La GUI solo dio los avisos de upstream de antes ("current is either invalid or not a port", "invalid range in dataChanged()").
- **Resultado: PASS.**
