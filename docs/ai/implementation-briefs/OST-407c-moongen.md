# Brief de implementación — OST-407c: adaptador MoonGen

- **Plan:** `docs/superpowers/plans/2026-12-18-ostinato-next-fase3-motores-generacion-cli.md`, tarea OST-407c (ENG-005)
- **Riesgo (§34.7):** medio — reutiliza el proceso externo y el tipo de puerto de OST-407a, ya aprobados; sin las claves nuevas de `drone.ini` no cambia nada
- **Worktree:** `.claude/worktrees/next-fase3-a8861c`, rama `JeshuF/next-fase3-a8861c`, base `10aca07`

## Objetivo
Con `Engines/MoonGen/Path` y `Engines/MoonGen/Ports` en `drone.ini`, drone ofrece esos puertos como suyos: valida los streams, genera un script Lua a partir de una plantilla fija, lo lanza con MoonGen, lo para y da sus contadores.

**Aquí no se ejecuta MoonGen.** El script sí se ejecuta de verdad en los tests, con el intérprete de Lua de `tshark` y un `libmoon` falso; el proceso se prueba con un motor falso. MoonGen y DPDK quedan para el laboratorio.

## Comportamiento actual
- `server/engines/trexscript.{h,cpp}` (`TrexScript`, `parseTrexEvent()`): la vida de un script y sus líneas. De TRex solo tiene los textos y la forma de los argumentos.
- `server/engines/trexstl.{h,cpp}` (`TrexStlBackend`): `prepare()`, `start()`, `stop()`, `state()`, `counters()`, `rates()`, `retire()`, `snapshot()` y `cleanup()` no dependen de TRex, salvo en qué trabajo se hace y qué programa se lanza. `makeJob()` empieza por elegir y ordenar los streams que se envían.
- `server/portmanager.cpp`: añade los puertos de `createTrexPorts()` y escribe el problema en stderr.
- API de MoonGen: `out/ost407c/moongen-api.md` (local), sacada de su código público.

## Comportamiento deseado

### 1. Lo común sale de TRex, sin cambiar lo que hace
Primero esto, con `tst_trexstl` y `tst_trexastf` en verde **antes** de escribir nada de MoonGen.

- `git mv` de `trexscript.{h,cpp}` a `enginescript.{h,cpp}`; `TrexScript` → `EngineScript`, `TrexEvent` → `EngineEvent`, `parseTrexEvent()` → `parseEngineEvent()`. Lo que era de TRex pasa a datos:
  ```cpp
  struct EngineScriptSpec {
      QString engine;         // "TRex": how the texts begin
      QString program;
      QString programKey;     // of drone.ini, for the text when it does not run
      QStringList arguments;  // the job file goes last, behind jobPrefix
      QString jobPrefix;      // "--job="
      QString jobName;        // "job.json"
      QByteArray linePrefix;  // the other lines are not for drone; empty: all are
      QString afterBreak;     // "the TRex server may still be transmitting"; may be empty
      int silenceTimeoutMs = 10000, stopGraceMs = 5000;
  };
  ```
  `TrexSettings` se queda en TRex, con una función que da su `EngineScriptSpec`. **El archivo del trabajo se borra al llegar `end` o `error`, no con `running`**: MoonGen lo vuelve a leer en cada worker.
- `server/engines/scriptbackend.{h,cpp}`: `class ScriptBackend : public TrafficBackend, public EngineRun`, con todo lo de `TrexStlBackend` que no es de TRex. Cada motor da lo suyo:
  ```cpp
  protected:
      // empty without a problem: there is nothing to send
      virtual QByteArray makeJob(const QList<const StreamBase*> &streams, OstProto::TransmitMode mode,
                                 QString *problem, QString *code) const = 0;
      virtual EngineScriptSpec scriptSpec() const = 0;
  ```
  y además, compartidos: `streamsToSend(streams, mode, &loop)` (el filtro, el orden y el corte de `makeJob()` de hoy), `enginePorts(settings, key)` (la lista de números de 0 a 255, distintos) y `struct ScriptPort { EnginePort *port; ScriptBackend *backend; }` en lugar de `TrexPort`.

### 2. `server/engines/moongen.{h,cpp}`
```cpp
EngineCapabilities moonGenCapabilities();
QByteArray moonGenScript(const QByteArray &luaTemplate, int device, const QList<const StreamBase*> &streams,
                         OstProto::TransmitMode mode, QString *problem, QString *code);
class MoonGenBackend final : public ScriptBackend { … };
QList<ScriptPort> createMoonGenPorts(const QSettings &, const QString &templatePath, int firstId, QString *problem);
```

**Capacidades:** `engineId` `moongen`; `tx` y `stateless` sí, **`rx` no**; `pps` y `bursts_per_sec`; `sequential` e `interleaved`; longitud `fixed`; sin modificadores; firma `guid`; protocolos, los registrados; tramas de 64 a 1518 bytes con FCS (los buffers por defecto de libmoon son de 2048).

**Qué rechaza, con un error que lo dice y el número del stream:**
- lo que ya rechaza `validateStreams()` con ese manifiesto;
- **todo stream cuyas tramas no sean todas iguales** (`frameVariableCount() > 1` o `isFrameVariable()`): modificadores, direcciones que cambian, payload aleatorio o scripts de usuario. `unsupported_feature`;
- más de 1000 streams, o más de 64 en modo intercalado (cada uno ocupa un núcleo). `out_of_range`;
- más de 2^53 paquetes en un stream. `out_of_range`.

**Ajustes** (`server/settings.h`): `Engines/MoonGen/Path`, ruta absoluta de un archivo, y `Engines/MoonGen/Ports`, números de puerto de DPDK. Sin ninguna de las dos no hay puertos ni aviso. Un valor malo: ningún puerto, y el motivo en stderr, como TRex (`No MoonGen ports: …`). Los puertos se llaman `moongen:0`, `moongen:1`… y van detrás de los de TRex.

**Uno a la vez.** Un proceso de DPDK toma todas las tarjetas del equipo. `start()` de un puerto mientras otro puerto MoonGen arranca o envía da error: `MoonGen: another port is transmitting, and only one can`. Vale para todo el proceso de drone y no puede leer el objeto del otro puerto sin su candado: guardar un `std::weak_ptr` al último `EngineScript`, cuyos métodos `const` sí son seguros entre hilos.

**Se lanza** `MoonGen <script>` sin shell y sin más argumentos, con la carpeta temporal del trabajo como directorio actual.

### 3. `server/engines/moongen/ost_moongen.lua.in`
Una plantilla fija. drone solo escribe en cuatro marcas, que aparecen una vez cada una: `@DEVICE@`, `@INTERLEAVED@`, `@LOOP@` y `@STREAMS@`. **Solo números, `true` o `false` y tramas en hexadecimal; nunca un texto del usuario.** Una fila por stream:
```lua
	{ burst = 1, rate = 1000, bursts = 10, frame = "001122" },
```
`burst`: paquetes que salen juntos; `rate`: ráfagas por segundo, 0 es a tope; `bursts`: cuántas, 0 es hasta Stop. Un stream de paquetes es `burst = 1`; uno de ráfagas lleva su `burstSize()`, `burstRate()` y `numBursts()`. En modo intercalado, `bursts = 0`.

- **Workers:** en modo secuencial, uno que recorre todos los streams, y vuelve al primero si `LOOP`. En intercalado, **uno por stream**, cada uno con su cola. La función del worker es global y corre dentro de `pcall`: devuelve `true, paquetes` o `false, texto`, porque libmoon no dice al master por qué falló un worker.
- **Ritmo, por software:** en cada vuelta toca haber enviado `(floor((ahora - inicio) * rate) + 1) * burst` paquetes; se envía lo que falta, de 63 en 63 como mucho. El stream siguiente empieza en `inicio + bursts / rate`, o ahora si eso ya pasó: así una lista que se repite conserva la separación entre el último paquete de una vuelta y el primero de la siguiente. No se usa `setRate()`, que solo sirve en algunas tarjetas.
- **Envío con `trySend()`, nunca con `send()`:** `send()` da vueltas sin fin si la tarjeta no acepta, y no se podría parar.
- **Parar:** el master mira stdin sin bloquear (`poll` con FFI; drone nunca escribe, así que cualquier aviso es que se cerró) y llama a `libmoon.stop()`. Si drone muere, stdin se cierra también. Con stdin ya cerrado antes de empezar, error y ningún paquete.
- **Orden:** `device.config`, `dev:wait(5)` (sin enlace, error), lectura inicial de contadores, stdin, workers, `running`, y cada segundo `stats`.
- **Al acabar los workers** espera como mucho 1 s a que la tarjeta cuente lo que se le dio, y da `end`.
- **Un worker que falla** acaba el envío con `error` en cuanto se nota, no al final.
- **Líneas:** `OSTSTATS {json}`, con los eventos y los seis contadores de TRex; `obytes` sin FCS (`getTxStats()` lo incluye), `oerrors` de `getStats()`, y los tres de recepción a 0. `io.stdout:flush()` tras cada una. Todo `master()` va en `pcall` y un fallo sale como `error`, sin los colores ANSI de `log:fatal`.
- Solo Lua que entiendan LuaJIT, Lua 5.2 y Lua 5.5 (los intérpretes de los tests).
- Se copia junto a drone y se instala como `ost_trex_run.py` (`server/CMakeLists.txt`, `CMakeLists.txt`).

### 4. Documentos
- `docs/next/ENGINE_ADAPTERS.md`: sección "MoonGen" con ajustes, quién puede escribir esos archivos (`Path` elige un programa que drone ejecuta, casi siempre como root), qué envía y qué rechaza, límites, contadores, uno a la vez, **que no cuenta lo recibido**, y qué comprobar en el laboratorio. "A new engine" pasa a decir `ScriptBackend`.
- `docs/next/SECURITY_MODEL.md` (filas de `drone.ini` y de procesos externos), `docs/next/ARCHITECTURE.md` (párrafo 3d), `docs/next/README.md` y `README.md` (una frase).

**Para el laboratorio:** `luajit -bl` del script; que el `poll` declarado con FFI funciona en libmoon; si arranca en los 10 s que da drone, con la inicialización de DPDK y el enlace; si la tarjeta rellena tramas cortas; la exactitud del ritmo; qué cuenta cada driver en `obytes`; y qué dice MoonGen sin root, sin hugepages o con otro proceso de DPDK.

## Alcance permitido
- **Nuevos:** `server/engines/scriptbackend.{h,cpp}`, `server/engines/trexsettings.h` (`TrexSettings`, que usan los dos modos de TRex), `server/engines/moongen.{h,cpp}`, `server/engines/moongen/ost_moongen.lua.in`, `tests/tst_moongen.cpp`, `tests/data/moongen/`.
- **Renombrados:** `server/engines/trexscript.{h,cpp}` → `enginescript.{h,cpp}`.
- **Modificados:** `server/engines/trexstl.{h,cpp}`, `server/engines/trexastf.{h,cpp}`, `server/settings.h`, `server/portmanager.cpp`, `server/CMakeLists.txt`, `CMakeLists.txt` (solo la instalación de la plantilla), `tests/CMakeLists.txt`, `tests/fakeengine.cpp`, `tests/tst_trexstl.cpp`, `tests/tst_trexastf.cpp`, y los documentos del apartado 4.

## Fuera de alcance
- RPC, protobuf, `MyService`, GUI, CLI, escenarios y `server/externaljob.*`.
- Recepción, latencia, timestamps, modificadores, control de tasa por hardware, y elegir núcleos o tarjetas (`dpdk-conf.lua` es de quien instala MoonGen).
- El árbol de procesos: MoonGen es un solo proceso con hilos; matar un grupo es de OST-408.

## Interfaces y compatibilidad
- C++/Qt/API: las de arriba. Ninguna es pública.
- Protobuf, sesiones y PCAP: sin cambios.
- Windows: compila y se prueba igual; el motor real solo existe en Linux.
- Compatibilidad hacia atrás: los puertos TRex hacen lo mismo que hoy, con los mismos textos.

## Dependencias y licencia
- Ninguna nueva. MoonGen (MIT) no se copia ni se descarga; la plantilla y el `libmoon` falso son código propio.
- `tshark` ya lo usan otros tests; donde no está, `QSKIP`.

## Tests
Primero en rojo.

| Test (`tst_moongen`) | Qué fija |
|---|---|
| `scriptMatchesReference_data` | el script completo de cinco casos (`tests/data/moongen/scripts/`: un stream de paquetes, varios, ráfagas con "goto first", intercalado y a tope), regenerable con `OST_MOONGEN_WRITE_REFERENCES=1` |
| `scriptHasOnlyTemplateAndNumbers` | con un nombre de stream y un payload que contienen Lua (`"]] os.exit() --`), quitando las cuatro marcas el resto es la plantilla, byte a byte, y cada fila cumple una expresión regular de números y hexadecimal |
| `rejects_data` | cada regla del apartado 2 en sus dos bordes; MAC, IP y payload que cambian; un modificador; un script de usuario variable |
| `nothingToSend` | sin streams habilitados: `Completed` y ningún proceso |
| `parseStats_data` | líneas con y sin prefijo, JSON roto, negativos, sobre 2^53, `end` y `error` |
| `luaSends_data` | el script en el Lua de `tshark` con el `libmoon` falso y un reloj simulado: cuántas tramas, en qué orden, con qué bytes y en qué instante; paquetes, ráfagas, varios streams, "goto first" con un solo paquete (no puede ir a tope), intercalado y a tope |
| `luaStops_data` | stdin cerrado antes de empezar (ningún paquete), a mitad de secuencial y de intercalado, y con una tarjeta que no acepta nada: acaba con `end` y `stopped`, y no sale nada después |
| `luaFails_data` | sin enlace, puerto que no existe, un worker que falla y sin núcleos libres: una sola línea `error` con el motivo, sin códigos ANSI y con JSON válido aunque el texto lleve comillas |
| `luaCounts` | contadores que no empiezan en 0, bytes sin FCS, y paquetes que la tarjeta cuenta tarde |
| `runs`, `stopWhileRunning`, `stopWhileStarting`, `failures_data` | el backend con el motor falso (`fakeengine` con un `.lua` como argumento, según `FAKE_MOONGEN_MODE`): estados, contadores, líneas de ruido, proceso que no arranca, que calla, que acaba sin `end` o que hay que matar |
| `onlyOneAtATime` | el segundo puerto da error mientras el primero arranca y mientras envía, y puede enviar cuando acaba |
| `portsFromSettings` y `badSettings_data` | puertos, nombres y numeración; cada valor malo nombra su clave; sin claves, nada |

- **Regresión:** `tst_trexstl` (117), `tst_trexastf` (71), `tst_myservice` y `tst_externaljob`, con los mismos resultados que antes.
- **Laboratorio:** no en esta tarea.

## Criterios de aceptación
- [x] Los tests anteriores, en rojo antes y en verde después, sin `QSKIP` en este PC ni en WSL
- [x] Los tests de TRex dan los mismos resultados y los mismos textos después de separar lo común; de ellos solo cambian los nombres
- [x] Sin claves `Engines/MoonGen/…` drone no tiene puertos nuevos ni avisos
- [x] La plantilla se copia junto a drone y se instala
- [x] ctest entero en las cinco configuraciones, con ASan y UBSan sin avisos
- [x] Ningún proceso queda vivo al acabar los tests
- [x] No se modificó ningún archivo fuera del alcance
- [x] Comandos de test exactos y resultados reales en el informe

## Informe
- **Rojo:** 55 fallos de 67 en `tst_moongen` con el generador y la plantilla vacíos; 27 de 97 con el backend vacío; 2 por los ajustes de la plantilla y 1 en la revisión. `powershell.exe -NoProfile -ExecutionPolicy Bypass -File out/ost407a/dev.ps1 <tests>` en msvc-release y `out/ost407a/dev.sh <tests>` en linux-release.
- **Verde:** ctest 61/61 en msvc-release, msvc-debug, linux-release, linux-clang-release y linux-asan, con 0 informes de ASan y UBSan. `tst_moongen` 98, sin `QSKIP`. `tst_trexstl` 117 y `tst_trexastf` 71, los mismos que antes de separar lo común.
- **Roturas a propósito:** ocho, y todas hacen fallar algún test. Una (sin el tope de paquetes de un stream) no lo hacía al principio: de ahí la fila `a card slower than the rate`.
- **Instalación:** `cmake --install` en una carpeta nueva lleva los scripts de los dos motores, iguales a los del repositorio.
- **Sin test automático:** el bucle de `server/portmanager.cpp` y su aviso en stderr, porque drone no se arrancó con puertos MoonGen.

### Cambios de la revisión
- Un `poll` cortado por una señal ya no cuenta como stdin cerrado, y la duración del `end` no incluye la espera a los contadores de la tarjeta.
- Una plantilla vacía es un error: antes parecía «nada que enviar».
- `cmake --install` solo hace la distribución de Windows: en Linux los scripts están junto a drone en la carpeta de compilación. Queda dicho en `ENGINE_ADAPTERS.md`.

## Riesgos y rollback
- **Separar lo común rompe TRex.** Va primero, con sus tests en verde antes de seguir.
- **El `libmoon` falso no es el de verdad.** Se escribe desde las notas de la API, y todo lo que depende de MoonGen está en la lista del laboratorio.
- **Rollback:** revertir el commit. No cambia ningún formato.

## Aprobaciones
- Revisión de Opus: hecha (`qt-cpp-review` con su linter, y `ecc:security-review`, en línea); cinco arreglos pequeños
- Aprobación del usuario: no hace falta (riesgo medio, sin dependencias, descargas, `sudo`, red real, push ni release). El plan de la fase, aprobado por el usuario, la incluye.
