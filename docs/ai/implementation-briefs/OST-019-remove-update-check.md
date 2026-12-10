# Brief de implementación — OST-019: quitar la consulta de versión nueva de drone

- **Plan:** Ostinato Next Plan Maestro, Fase 1, Tarea 19 (punto A1 de "Mejoras pendientes").
- **Riesgo (§34.7):** bajo. Solo quita código: ninguna entrada nueva, ninguna dependencia, ningún cambio de protocolo.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `92a3cb8`.
- **Decisión del usuario (2026-12-06):** "Quitarla (Recomendado)". Se descartan desactivarla por defecto y mantenerla endurecida.

## Objetivo
drone deja de consultar a upstream si hay una versión nueva. No abre ninguna conexión de salida al arrancar. Se borran `Updater` y el código muerto de la GUI que lo atendía.

## Comportamiento actual (evidencia del scout, comprobada por Opus)
- **La consulta:** `server/drone.cpp:40` crea un `Updater` sin padre en cada arranque. `:51-53` conecta `newVersionAvailable` a `Drone::onNewVersion` y llama a `checkForNewVersion()`.
- **La petición:** `common/updater.cpp:53` pide `http://update.ostinato.org/update/pad.xml`, en HTTP en claro.
  - `:56` envía un User-Agent con el sistema operativo (`QSysInfo::prettyProductName()`), el nombre de la aplicación, la versión y la de Qt (`:121-135`).
  - No hay timeout.
  - La respuesta se lee entera cuando termina (`finished`, `:58-59`) y se pasa a `QXmlStreamReader` sin límite de tamaño (`:81-87`).
  - Si la petición no termina nunca, el `Updater` no se libera (`deleteLater` solo está en `parseXml`, `:97`).
- **La comparación:** `isVersionNewer()` (`:100-119`) trata como 0 los componentes que no son números. Sus "tests" son `Q_ASSERT` en el constructor (`:33-43`).
- **El aviso:** `Drone::onNewVersion` (`server/drone.cpp:125-129`, declarado en `server/drone.h:38`) es un `qWarning` que manda a "http://ostinato.org". En Release, sin `-d`, no se ve.
- **Visto en vivo:** en la prueba a mano de OST-018 (drone con `-d`), el log tenía `Updater: user-agent: Mozilla/5.0 (<SO>) Drone/1.3.0 (Qt/6.12.1)` y `Updater: latest version = 2.1.0`. Upstream anuncia una versión que no corresponde a este fork, y cada arranque hizo una petición a Internet.
- **GUI, código muerto:**
  - `MainWindow::onNewVersion` y `MainWindow::onLatestVersion` (`client/mainwindow.cpp:519-565`, declarados en `client/mainwindow.h:74-75`) no los conecta nada: ningún `Updater` en `client/`;
  - solo ellos usan `kLastUpdateCheck` (`client/settings.h:95`) y `QDate` (`client/mainwindow.cpp:43`, `:521-522`).
- **Build:** `updater.h`/`updater.cpp` están en la biblioteca `ostproto` (`common/CMakeLists.txt:55`, `:92`). Ningún test los usa.
- **Documentación:** `README.md`, `docs/next/SECURITY_MODEL.md`, `FINDINGS-1.3.0.md`, `ARCHITECTURE.md` y `DEPENDENCIES.md` no mencionan la consulta. La menciona el brief de OST-012 (`:109-114`, `:220`), que no se toca.

## Comportamiento deseado
- `Drone::Drone` ya no crea `Updater`. Desaparecen el slot `Drone::onNewVersion` (definición y declaración) y el `#include "../common/updater.h"`.
- Se borran del disco `common/updater.h` y `common/updater.cpp` y sus dos líneas en `common/CMakeLists.txt`. El implementer no toca el índice de git: Opus registra el borrado con `git rm` al hacer el commit.
- En la GUI desaparecen:
  - `MainWindow::onNewVersion` y `MainWindow::onLatestVersion`;
  - `kLastUpdateCheck`;
  - los `#include` que dejen de usarse (comprobado con grep: `<QDate>` sí; `jumpurl.h`, `version.h` y `<QMessageBox>` se siguen usando en otras partes).
- `docs/next/SECURITY_MODEL.md` tiene una fila nueva en la tabla de entradas externas. Dice que drone no hace ninguna conexión de salida propia, porque la consulta de versión de upstream (HTTP en claro, sin límite) se quitó en OST-019, y cita la ausencia: no hay `Updater` en `server/`. La fila sigue el formato de las demás.
- Nada más cambia de comportamiento.

## Alcance permitido
- `server/drone.cpp`, `server/drone.h`.
- `common/updater.h` y `common/updater.cpp` (borrar), `common/CMakeLists.txt` (solo las dos líneas).
- `client/mainwindow.cpp`, `client/mainwindow.h` y `client/settings.h`: solo lo anterior.
- `docs/next/SECURITY_MODEL.md`: la fila nueva y, si alguna cita a `server/drone.cpp` se desplaza por el cambio, esa cita.

## Fuera de alcance
- La acción "Check for Updates..." del menú Ayuda (`client/mainwindow.cpp:419-424`, `client/mainwindow.ui:62`, `:146-148`). Solo muestra un texto fijo, sin red, y viene de la personalización anterior. No se toca.
- `Qt6::Network` en `ostproto` (`common/CMakeLists.txt:128`): se queda.
- Los enlaces `jumpUrl` que abre el usuario (ayuda, donar, arquitectura): no son conexiones automáticas.
- El brief de OST-012 y los demás briefs, salvo lo que Opus corrige en el de OST-018.
- Avisar de las releases de este fork en GitHub: sería otra tarea, si se quiere.

## Interfaces y compatibilidad
- **C++/Qt/API:** desaparecen la clase `Updater` y los slots citados. No tienen más usuarios (grep de `Updater|onNewVersion|onLatestVersion|kLastUpdateCheck` en `client server common tests`).
- **Protobuf, sesiones y PCAP:** sin cambios.
- **Windows y Linux:** sin código específico de plataforma.
- **Compatibilidad hacia atrás:** si la clave `LastUse/UpdateCheck` queda en los ajustes de un usuario, se ignora.

## Dependencias y licencia
- Ninguna dependencia nueva ni cambiada.

## Tests
- **Unitarios:** ninguno nuevo. Se quita código, y la ausencia de una clase no se prueba con Qt Test.
- **Rojo de referencia,** ya capturado: el log de drone con `-d` de OST-018 contiene las líneas `Updater:` citadas arriba. Comprobación estática antes del cambio: `git grep -n -E "Updater|update\.ostinato\.org|kLastUpdateCheck|onNewVersion|onLatestVersion" -- client server common tests` da coincidencias. Después no debe dar ninguna.
- **Regresión:**
  - `cmake --build --preset msvc-release` y `ctest --preset msvc-release` en verde (23 tests);
  - en WSL, `cmake --build --preset linux-release` y `ctest --preset linux-release` en verde;
  - sin avisos nuevos.
- **Comprobación a mano (la hace Opus, sin tráfico):**
  - instalación en `out/live-test/ost019`;
  - drone con `-a 127.0.0.1 -d`, `QT_FORCE_STDERR_LOGGING=1` y `PortList` de solo loopback, durante unos 15 s;
  - el log no tiene ninguna línea `Updater`;
  - `Get-NetTCPConnection -OwningProcess <pid>` muestra solo el listener `127.0.0.1:7878`;
  - si el cambio no funcionara, drone haría la misma petición que hasta ahora.

## Criterios de aceptación
- [ ] El `git grep` anterior no da ninguna coincidencia en `client server common tests`.
- [ ] `common/updater.*` borrados del disco (Opus hace el `git rm` en el commit); `common/CMakeLists.txt` sin sus líneas.
- [ ] Build y `ctest` en verde en Windows y WSL, con el número de tests; sin avisos nuevos.
- [ ] La fila nueva de `SECURITY_MODEL.md`, con citas comprobadas.
- [ ] Ningún archivo fuera del alcance. Archivos en LF y ASCII.
- [ ] Comandos exactos y resultados reales en el informe.

## Riesgos y rollback
- **Un `#include` que se quita y que otra parte necesitaba:** lo descubre el build en las dos plataformas.
- **Quien dependía del aviso** (solo visible con `-d`) deja de verlo. Es la decisión del usuario.
- **Rollback:** `git revert` del commit.

## Resultados
**Implementer (Sonnet), una ronda**
- **Rojo:** el `git grep` dio 27 coincidencias, en `client/mainwindow.cpp`, `client/mainwindow.h`, `client/settings.h`, `common/updater.*`, `server/drone.cpp` y `server/drone.h`.
- **Verde:**
  - el mismo `git grep` sale vacío;
  - build y `ctest` 23/23 en Windows y en WSL;
  - ningún aviso en los archivos tocados.
- **Cambios:** los del alcance; `git diff --stat` da 9 archivos, +8 / -282.
- **Citas desplazadas en `SECURITY_MODEL.md`:**
  - las de `server/drone.cpp`: -8 en `Drone::init` y -14 desde `onLastClientDisconnected`;
  - **desviación aceptada:** tres citas de `client/mainwindow.cpp`, que bajan una línea con el `#include <QDate>` quitado (`:77-103` y `:103`).

**Revisión de Opus: PASS**
- **Diff leído entero:** nada fuera del alcance; `git diff --check` limpio; sin datos personales.
- **Citas:** todas las de `server/drone.cpp` y `client/mainwindow.cpp` en `SECURITY_MODEL.md`, comprobadas contra el código y contra HEAD.
- **Ejecutado por Opus:**
  - `git grep -n -E "Updater|update\.ostinato\.org|kLastUpdateCheck|onNewVersion|onLatestVersion|QNetworkAccessManager|QNetworkRequest" -- client server common tests rpc` da `rc=1`, sin coincidencias;
  - `cmake --build --preset msvc-release --clean-first`, exit 0. Los únicos avisos son los que ya existían: C4068 en `common/nativefileformat.cpp`, C4273 en `server/portmanager.cpp`, `actionTest` en `mainwindow.ui` y C4805 en `client/streamconfigdialog.cpp`;
  - `ctest --preset msvc-release`: 23/23;
  - WSL: `cmake --build --preset linux-release --clean-first`, sin avisos en los archivos tocados (todos los que salen son de otros archivos y ya existían). Después `ctest --preset linux-release`: 23/23.
- **Comprobación a mano, sin tráfico:**
  - instalación en `out/live-test/ost019` con `PortList/Include` de solo loopback;
  - drone con `-a 127.0.0.1 -d` y `QT_FORCE_STDERR_LOGGING=1`. A los 15 s, `Get-NetTCPConnection -OwningProcess` muestra solo `127.0.0.1:7878 Listen`, y `Get-NetUDPEndpoint` nada;
  - el log (90 líneas) no tiene ninguna línea `Updater`. El de la prueba de OST-018 tenía `Updater: user-agent: ...` y `Updater: latest version = 2.1.0`.
- **qt-cpp-review:**
  - el linter, sobre `server/drone.cpp`, `server/drone.h`, `client/mainwindow.h` y `client/settings.h`, solo da TMO-1 en `client/settings.h:83`, la clave de timeout de OST-016, que ya existía;
  - el cambio quita además la fuga del `new Updater()` sin padre;
  - `Qt6::Network` sigue haciendo falta para `QTcpServer`/`QTcpSocket` de `rpc/`.
- **security-review:**
  - desaparecen la petición HTTP en claro, el sistema operativo en el User-Agent y el XML sin límite;
  - ni drone ni la GUI crean ya ningún `QNetworkAccessManager`;
  - las únicas URLs que quedan (`jumpUrl`) las abre el usuario en el navegador.
- **Correcciones de Opus en el mismo commit:**
  - el brief de OST-018 decía que su prueba a mano solo generó RPC en `127.0.0.1`: drone hizo además esta consulta en cada arranque, igual que en las pruebas en vivo anteriores (OST-012 a OST-017);
  - la cita `client/mainwindow.cpp:104` de ADR-0003 pasa a `:103`.
- **Fuera de alcance, sin cambiar:** `docs/next/ARCHITECTURE.md:86-88` y `docs/next/FINDINGS-1.3.0.md:43` citan líneas antiguas de `client/mainwindow.cpp`. Son fotos de su fecha, como las de la puerta de versión anotadas en el plan (punto D17).

## Aprobaciones
- Revisión de Opus: **PASS** (2026-12-06).
- Aprobación del usuario: el diseño lo eligió el usuario ("Quitarla (Recomendado)"). El riesgo es bajo, sin dependencias, descargas, `sudo`, push ni release, y la comprobación a mano no genera tráfico.
