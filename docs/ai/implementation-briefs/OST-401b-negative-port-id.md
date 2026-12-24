# Brief de implementación — OST-401b: ids de puerto negativos en drone

- **Plan:** tarea añadida a la Fase 3, entre OST-401 y OST-402; commit propio
- **Riesgo (§34.7):** medio: el cambio son dos condiciones, pero corrige un acceso fuera de límites que cualquier cliente del RPC puede provocar
- **Worktree:** `.claude/worktrees/next-fase3-a8861c`, rama `JeshuF/next-fase3-a8861c`, base: el commit de OST-401

## Objetivo
Un id de puerto de 0x80000000 o más en `getPortConfig` o `modifyPort` se trata como puerto no válido y no lee memoria ajena.

## Comportamiento actual (evidencia)
- `PortId.id` es `uint32` (`common/protocol.proto`) y `MyService` lo guarda en un `int`: 0xFFFFFFFF pasa a -1, y 0x80000000 a -2147483648.
- `server/myservice.cpp:106` (`getPortConfig`) y `:141` (`modifyPort`) solo comprueban `id < portInfo.size()`. Un valor negativo pasa e indexa `portLock[id]` y `portInfo[id]`: en Release lee fuera de la lista y en Debug salta el assert de `QList`.
- Los demás métodos usan `(portId < 0) || (portId >= portInfo.size())`, y `getDeviceMacAddress()` y `getNeighborMacAddress()` comprueban los dos límites. `streamAtIndex()` solo recibe índices del propio drone.
- Un id positivo que no existe ya se trata bien: `getPortConfig` lo omite y `modifyPort` responde «Port N modify: invalid port».

## Comportamiento deseado
- `getPortConfig` omite el puerto con id negativo y devuelve los demás.
- `modifyPort` responde `kRpcError` con «invalid port», modifica los demás puertos de la petición y solo los nombra a ellos en la notificación.
- El caso válido no cambia.

## Alcance permitido
- **Modificar:** `server/myservice.cpp` (solo las dos condiciones, con el mismo estilo que el resto: `(id >= 0) && (id < portInfo.size())`) y `tests/CMakeLists.txt`.
- **Crear:** `tests/tst_myservice.cpp`.

## Fuera de alcance
- Cualquier otro cambio en `server/`, `common/`, `rpc/`, `client/` o `cli/`. Si algo lo impide, para y dilo.
- Cambiar `id` a `quint32` o refactorizar las comprobaciones de los demás métodos.

## Interfaces y compatibilidad
- C++/Qt/API, Protobuf, sesiones y PCAP: sin cambios.
- Windows y Linux: el mismo código.
- Compatibilidad hacia atrás: la GUI y la CLI solo piden ids que drone les dio.

## Dependencias y licencia
- Ninguna nueva.

## Tests
`tst_myservice` compila `server/myservice.cpp` y llama a sus métodos directamente, sin red ni adaptadores:
- El test define `PortManager` (`instance()`, constructor y destructor) con dos `BenchPort` (`tests/benchport.h`, ids 0 y 1) en vez de compilar `portmanager.cpp`, que abre los adaptadores con pcap. También define `drone` y `Drone::rpcService()`, que solo usan los ganchos de las MAC.
- Las fuentes de `server/` y las definiciones son las de `tst_txbench` (`tests/CMakeLists.txt`), más `myservice.cpp`, sin `linkstubs.cpp`: `myservice.cpp` ya define los ganchos. `portmanager.h` incluye `<pcap.h>`: enlaza `ostpcap`. El test no hace ninguna llamada a pcap.
- Si las fuentes comunes se pueden compartir con `tst_txbench` en una variable de CMake sin más cambios, hazlo; si no, repite la lista.

| Test | Comprueba |
|---|---|
| `getPortConfigSkipsInvalidPorts`, por filas: 0xFFFFFFFF, 0x80000000, 0x7FFFFFFF y 2 | con la petición {0, id no válido, 1}, la respuesta trae solo los puertos 0 y 1 |
| `modifyPortRefusesInvalidPorts`, las mismas filas | `kRpcError`, las notas contienen «invalid port», el puerto 0 de la misma petición sí se modifica, y la notificación solo lleva el 0 |
| `modifyPortAcceptsValidPorts` | `kRpcSuccess` y notificación con los dos puertos |

- **Primero en rojo:** con el código de hoy, las filas 0xFFFFFFFF y 0x80000000 tienen que fallar (un cierre del proceso cuenta como fallo). Guarda la salida en `out/ost401b/red.log`. Si alguna pasa por casualidad en Release (la lectura fuera de límites no siempre cae), demuéstralo en `linux-asan` o `msvc-debug`.
- Windows y Linux: las cinco configuraciones.

## Criterios de aceptación
- [x] Las filas de id negativo se vieron fallar antes del arreglo y pasan después
- [x] 48 de 48 tests en las cinco configuraciones, sin avisos nuevos del compilador ni informes de ASan o UBSan
- [x] No se modificó ningún archivo fuera del alcance
- [x] Comandos de test exactos y resultados reales en el informe

### Comandos
Las dos tandas a la vez, en segundo plano, y ctest sin `-j`:
```
CMAKE_BUILD_PARALLEL_LEVEL=6 powershell.exe -NoProfile -ExecutionPolicy Bypass -File out/ost400/verify-win.ps1 > out/ost401b/windows.log 2>&1
MSYS_NO_PATHCONV=1 wsl.exe -e env CMAKE_BUILD_PARALLEL_LEVEL=6 bash <worktree en /mnt/d>/out/ost400/verify-linux.sh > out/ost401b/linux.log 2>&1
```
Lee los resultados en el log, no en el código de salida.

## Riesgos y rollback
- **Riesgo:** un id válido rechazado por error. Lo cubre `modifyPortAcceptsValidPorts`.
- **Rollback:** revertir el commit.

## Aprobaciones
- Revisión de Opus: hecha, PASS (`docs/ai/REVIEW_CHECKLIST.md`, `qt-cpp-review` y `ecc:security-review`)
- Aprobación del usuario: aprobada («Sí, tras OST-401»). No incluye pruebas en vivo, push ni PR.
