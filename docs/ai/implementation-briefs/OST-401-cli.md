# Brief de implementación — OST-401: CLI sin GUI (`ostinato-cli`, AUT-003)

- **Plan:** `docs/superpowers/plans/2026-12-18-ostinato-next-fase3-motores-generacion-cli.md`, «Tarea OST-401». Este brief manda donde concreta o corrige el plan.
- **Riesgo (§34.7):** medio — ejecutable nuevo; no cambia ni la GUI ni drone, pero maneja el token, TLS y archivos del usuario.
- **Worktree:** `.claude/worktrees/next-fase3-a8861c`, base `92d3cbd`

## Objetivo
Un ejecutable de consola, `ostinato-cli`, que importa y exporta capturas, lista los puertos de un drone y transmite un `.ostm`, con un documento JSON por orden y códigos de salida estables.

## Comportamiento actual (evidencia)
- No existe `cli/` (`CMakeLists.txt:59-65`). Todo esto solo se puede hacer desde la GUI.
- **Opciones de importación:** `PcapFileFormat` nace con `ViaPdml` y `DoDiff` a `true` (`common/pcapfileformat.cpp:123-129`), así que sin `setImportOptions()` usa tshark. `RecalculateCksums` no está por defecto; el diálogo de la GUI lo propone a `true` (`:81-85`) y solo lo lee el camino PDML (`common/pdmlreader.cpp:53`).
- **tshark:** `OstProtoLib` tiene las rutas vacías hasta que se llama a `setExternalApplicationPaths()` (`common/ostprotolib.h:27`). Hace falta para `ViaPdml`, para las capturas que Rust no reconoce (`openRust()`, `common/pcapfileformat.cpp:348`) y para PCAPNG con el importador anterior.
- **Metadatos del `.ostm`:** salen de `applicationName()` y de las propiedades `version` y `revision` de la aplicación (`common/nativefileformat.cpp:447-461`), como las pone `tests/captureimporttool.cpp:225-227`.
- **Guardado:** `NativeFileFormat::save()` abre el destino con `Truncate` (`common/nativefileformat.cpp:350`).
- **Avisos:** `open()` puede devolver `true` con texto en `error`: son avisos (`common/pcapfileformat.cpp:379-380`).
- **Modo de transmisión:** es del puerto (`Port.transmit_mode`), y el `.ostm` solo guarda un `StreamConfigList` (`common/ostmfileformat.cpp:45`).
- **Orden de la GUI al aplicar** (`client/portgroup.cpp:806-882`): `deleteStream`, `addStream`, `modifyStream`, `resolveDeviceNeighbors`, `build`. Cada stream recibe un id nuevo y su posición como `ordinal` (`client/port.cpp:103`, `:332`).
- **Rechazos de drone:** con el puerto transmitiendo, `addStream`, `deleteStream`, `modifyStream` y `build` acaban con `SetFailed` (`server/myservice.cpp:302`, `:353`, `:409`, `:842`). `build` da `kRpcError` con notas si una trama no se pudo construir (`:832`). `getStats` omite sin error un puerto que no existe (`:649`).
- **Contadores del puerto:** se acumulan entre transmisiones y se copian una vez por segundo (`server/pcaptxstats.cpp:77-82`). `tests/txbenchtool.cpp` ya lo resuelve con una lectura antes, otra después y `settledPortStats()`.
- **Fallos de conexión:** token malo, `checkVersion` con `auth_failed` (`client/portgroup.cpp:304`); drone exige TLS, `ErrorString() == kRpcTlsRequiredError` (`:284`); huella distinta, señal `tlsCertificateMismatch` en cola, después de `disconnected()` (`rpc/pbrpcchannel.cpp:838-859`); handshake fallido, `SslHandshakeFailedError` o `RemoteHostClosedError` sin `certificateRefused()` (`client/portgroup.cpp:464`). El canal no reconecta solo y no tiene plazo de conexión.

## Comportamiento deseado

### Órdenes
```
ostinato-cli import <captura> -o <archivo.ostm> [--legacy-importer] [--via-pdml]
ostinato-cli export <archivo.ostm> -o <archivo.pcap|.pcapng>
ostinato-cli ports --drone host[:puerto] [conexión]
ostinato-cli run --drone host[:puerto] --port <id|nombre> --streams <archivo.ostm>
                 [--replace-streams] [--timeout s] [--report archivo.json] [conexión]
conexión: [--token-file archivo] [--tls --pin <sha256>]
```
`--help` y `--version` escriben texto y salen con 0. Todo lo demás escribe **un** documento JSON en `out` y nada más; los avisos y los logs van a `err`, sin los `qDebug`.

### Códigos de salida y `error.code`
| Salida | `error.code` |
|---|---|
| 1 `Usage` | `usage` |
| 2 `Input` | `open_failed`, `save_failed`, `no_streams`, `port_not_found`, `bad_token`, `report_not_writable` |
| 3 `Connection` | `unreachable`, `auth_failed`, `incompatible`, `tls_required`, `tls_failed`, `tls_pin_mismatch` (con `pinned` y `presented`), `connection_lost` (también una llamada sin respuesta) |
| 4 `Refused` | `port_busy`, `port_has_streams`, `build_failed`, `drone_refused` (con las notas de drone) |
| 5 `Timeout` | `timeout` |

### Reglas
- **Argumentos:** `QCoreApplication::arguments()`, no `argv`. `QCommandLineParser::parse()`, no `process()`, que escribe y sale por su cuenta.
- **`--drone`:** `host`, `host:puerto`, `[ipv6]` o `[ipv6]:puerto`; puerto 7878 por defecto; 0 o más de 65535 es `Usage`.
- **`import`:** fija siempre las cuatro opciones: `ViaPdml` y `UseLegacyImporter` según los argumentos, `DoDiff` a `false` y `RecalculateCksums` a `true` (como propone la GUI). Las dos opciones juntas son `Usage`. El JSON lleva `streams` (cuántos) y `warnings` (texto, si lo hay).
- **Extensiones:** `-o` acaba en `.ostm` al importar y en `.pcap` o `.pcapng` al exportar; si no, `Usage`.
- **Archivos del usuario:** el destino solo se abre cuando la lectura ha terminado bien, y si es el mismo archivo que la entrada es `Usage`. Sobrescribir un destino que ya existe está permitido, y se documenta.
- **tshark y gzip:** `QStandardPaths::findExecutable()`; en Windows, después `C:/Program Files/Wireshark`.
- **Token:** de `--token-file` (se quita el salto de línea final; tope de lectura de 4 KiB) o de `takeRpcTokenEnvironment()`, que además lo borra del entorno; el archivo gana. Lo valida `rpcTokenFromSetting()`. No hay opción que lo reciba por la línea de órdenes, y no aparece nunca en `out` ni en `err`.
- **TLS:** `--tls` exige `--pin`, y al revés. El pin son 32 bytes en hexadecimal, con o sin `:` y sin distinguir mayúsculas, normalizado al formato de `rpcCertificateFingerprint()`. Sin confianza en el primer uso y sin volver nunca a texto claro.
- **Plazo de conexión:** 4 s para TCP, TLS y `connected()`; al vencer, `unreachable` si no hubo TCP y `tls_failed` si se quedó en el handshake.
- **`ports`:** `id`, `name`, `description`, `speed_mbps`, `mtu`, `transmit_mode` y `link` de cada puerto.
- **`run`, en este orden:**
  1. Antes de conectar: lee el `.ostm` (sin streams, `no_streams`) y abre el informe con `QSaveFile`, para fallar antes de tocar nada.
  2. Busca el puerto: si `--port` es un número, por id; si no, por nombre exacto.
  3. Si está transmitiendo, `port_busy`. Si tiene streams y falta `--replace-streams`, `port_has_streams`. Hasta aquí no ha modificado nada.
  4. `deleteStream` (si había), `addStream` y `modifyStream` con ids 1…n y `ordinal` 0…n-1, `resolveDeviceNeighbors` y `build`. Si `build` da error, `build_failed`: no transmite.
  5. Lectura inicial de contadores, `startTransmit` y sondeo cada 100 ms hasta que el puerto deje de transmitir.
  6. Si vence `--timeout` (1 a 86400 s, por defecto 300, contados desde `startTransmit`): `stopTransmit`, espera a que pare, y sigue con el paso 7. Sale con `Timeout`.
  7. Contadores asentados como en `settledPortStats()` y `getStreamStats` de todo el puerto.
- **Informe de `run`:** `port` (id y nombre), `transmit_mode` del puerto (la CLI no lo cambia), `streams`, `tx_pkts` y `tx_bytes` (**diferencia** con la lectura inicial), `tx_seconds` y `stream_stats` (guid, `tx_pkts`, `rx_pkts`, `tx_duration`…; vacío si el puerto no lleva la cuenta por stream). Los enteros de 64 bits, como `qint64` en `QJsonValue`. `--report` guarda el mismo documento que `out`, también con `Timeout`.
- **Al terminar,** los streams se quedan en el puerto, como en la GUI.

### Estructura
- `cli/clicommands.{h,cpp}`: `enum class CliExit` y `CliExit cliMain(const QStringList &, QTextStream &out, QTextStream &err)`, como en el plan.
- `cli/droneclient.{h,cpp}`: `DroneAddress`, `DroneAuth` y `DroneClient`, como en el plan. `connectTo()` incluye `checkVersion`. Además del texto necesita devolver el código y las dos huellas: amplía la firma del plan con lo mínimo.
- `cli/main.cpp`: `QCoreApplication`, propiedades `version` y `revision`, `OstProtocolManager = new ProtocolManager()`, y los ganchos `getDeviceMacAddress()` y `getNeighborMacAddress()` que devuelven 0 (firmas en `tests/linkstubs.cpp`).
- `cli/ostinato-cli.rc`: `VERSIONINFO` como `server/drone.rc`, con `FileDescription` "JESHU Custom Build - CLI".
- Llamadas con `rpcSyncCall()` (`rpc/rpcsynccall.h`), con plazos como los de `tests/txbenchtool.cpp:73-75` (20 s, y 300 s para `modifyStream` y `build`). El canal tiene además su propio plazo por llamada (`callTimeout()`, `rpc/pbrpcchannel.h`): si es más corto que el de `modifyStream` o `build`, súbelo con `setCallTimeout()`. No muevas ni cambies `txbenchtool`.

## Alcance permitido
- **Crear:** `cli/CMakeLists.txt`, `cli/main.cpp`, `cli/clicommands.{h,cpp}`, `cli/droneclient.{h,cpp}`, `cli/ostinato-cli.rc`, `tests/fakedrone.h`, `tests/tst_cli.cpp`.
- **Modificar:** `CMakeLists.txt` (subdirectorio, `install(TARGETS …)` y `ADDITIONAL_EXECUTABLES`), `tests/CMakeLists.txt`, `packaging/make_sbom.py:243` (`bin/ostinato-cli.exe` como archivo propio), `README.md` (uso), `CLAUDE.md` (estructura, distribución y la frase «The Rust code is in `ostinato.exe` only») y `docs/next/ARCHITECTURE.md` (objetivos de compilación).

## Fuera de alcance
- Cualquier cambio en `client/`, `common/`, `rpc/`, `server/` o `rust/`. Si algo de ahí lo impide, para y dilo.
- Capturar desde la CLI, cambiar la configuración del puerto, varios puertos a la vez, device groups.
- Parar el TX con Ctrl+C: la CLI muere y drone sigue transmitiendo hasta acabar, como al cerrar la GUI. Se documenta en `README.md`.
- El control de ids negativos de `getPortConfig` y `modifyPort` en drone (seguimiento aparte).

## Interfaces y compatibilidad
- C++/Qt/API: solo código nuevo. Cabecera GPL del repo en cada archivo nuevo (como `client/themedlogo.h`).
- Protobuf: sin cambios; ofrece `kRpcFeatureCallId` y funciona con un drone 1.3.0 (v1).
- Sesiones y PCAP: los mismos lectores y escritores que la GUI.
- Windows: ejecutable de consola, `bin/ostinato-cli.exe` en la distribución. Sin lanzador en la raíz.
- Linux: se compila y se prueba; no hay regla de instalación, como el resto.
- Compatibilidad hacia atrás: no aplica.

## Dependencias y licencia
- Ninguna nueva. Enlaza `ostprotogui`, `pbrpc`, `ostproto`, `ostversion`, `Qt6::Widgets` y `Qt6::Network`, con el include de `ostprotogui_autogen` como `captureimporttool` (`tests/CMakeLists.txt:395`).

## Tests
`tst_cli` ejecuta el `ostinato-cli` compilado con `QProcess` contra `FakeDrone`, un `RpcServer` en `127.0.0.1:0` dentro del proceso del test.

- Espera a la CLI con `QSignalSpy` sobre `QProcess::finished`, nunca con `waitForFinished()`.
- Los métodos de `FakeDrone` corren en el hilo de la conexión: protege su estado y sus contadores.
- Quita `OSTINATO_DRONE_TOKEN` del entorno del proceso salvo en el test que la usa.
- Reutiliza `tests/rpcservertest.h` (`VersionCheckService`) y los certificados de `tests/tls/`.
- Cada test comprueba que `out` es un único documento JSON.

| Test | Comprueba |
|---|---|
| `importMatchesLibrary` | `pcap-le-usec.pcap`, `pcap-be-nsec.pcap`, `pcapng-le-single.pcapng` y `pcapng-be-single.pcapng`: el `.ostm` es igual (`MessageDifferencer`) al de `PcapFileFormat` en el proceso del test, con los dos importadores. PCAPNG con el importador anterior necesita tshark: sin él, `QSKIP` solo de esa fila. Una fila escribe en una ruta con espacios y caracteres no latinos |
| `exportRoundTrip` | de `.ostm` a `.pcap` y `.pcapng`, y de vuelta: mismas tramas |
| `failedImportKeepsOutput` | una captura inválida da 2 y el `.ostm` que ya existía no cambia |
| `portsListsFakePorts` | los dos puertos, con id, nombre, velocidad y MTU |
| `runAppliesStartsAndReports` | orden de las llamadas, ids y ordinales; con 1000 paquetes ya contados antes y 100 nuevos, `tx_pkts` es 100; `--report` es igual que `out` |
| `portWithStreamsNeedsReplace` | sale con 4 sin ningún `deleteStream` ni `modifyStream`; con `--replace-streams` los borra y sigue |
| `transmittingPortIsRefused` | 4 y `port_busy`, sin modificar nada |
| `buildErrorDoesNotTransmit` | 4 y `build_failed`, sin `startTransmit` |
| `runTimeoutStopsAndReports` | con `--timeout 1`, sale con 5, `FakeDrone` recibe `stopTransmit` y el informe existe |
| `unreachableDroneExitsQuickly` | un puerto cerrado da 3 y `unreachable` en menos de 5 s |
| `wrongTokenExits3` | `auth_failed`, por archivo y por variable de entorno; el token no aparece en `out` ni en `err` |
| `tlsConnects`, `tlsPinMismatchExits3`, `tlsRequiredExits3` | conexión con el pin bueno; `tls_pin_mismatch` con las dos huellas; `tls_required` |
| `usageErrorsExit1`, `missingFileExits2` | por filas: orden desconocida, falta `-o`, extensión mala, mismo archivo de entrada y salida, `--tls` sin `--pin`, pin mal formado, puerto fuera de rango, `--timeout 0` |

- Windows y Linux: las cinco configuraciones.
- Sin red real: ni un drone de verdad ni otra dirección que 127.0.0.1.

## Criterios de aceptación
- [x] `tst_cli` se vio fallar antes de implementar y pasa después, en las cinco configuraciones, con el resto de los tests (47 en total)
- [x] Sin avisos nuevos del compilador y sin informes de ASan ni UBSan
- [x] `cmake --install out/build/msvc-release --prefix out/ost401-dist` (carpeta nueva; nunca `out/ostinato-windows`) lleva `bin/ostinato-cli.exe`, y desde ahí `--help` sale con 0 sin Qt en el `PATH`
- [x] No se modificó ningún archivo fuera del alcance
- [x] Comandos de test exactos y resultados reales en el informe

### Comandos
Las dos tandas (Windows y Linux) se lanzan **a la vez**, en segundo plano, con `CMAKE_BUILD_PARALLEL_LEVEL=6` en cada una para no saturar el equipo (12 hilos). Dentro de cada tanda, ctest va sin `-j`: hay tests con plazos.
```
CMAKE_BUILD_PARALLEL_LEVEL=6 powershell.exe -NoProfile -ExecutionPolicy Bypass -File out/ost400/verify-win.ps1 > out/ost401/windows.log 2>&1
CMAKE_BUILD_PARALLEL_LEVEL=6 WSLENV=CMAKE_BUILD_PARALLEL_LEVEL MSYS_NO_PATHCONV=1 wsl.exe -e bash <worktree en /mnt/d>/out/ost400/verify-linux.sh > out/ost401/linux.log 2>&1
```
Mientras desarrollas, compila y ejecuta solo `tst_cli` (`cmake --build --preset msvc-release --target tst_cli ostinato-cli`; `ctest --preset msvc-release -R '^tst_cli$'`). Lee los resultados en el log, no en el código de salida.

## Riesgos y rollback
- **Datos del usuario:** el destino se trunca al guardar; por eso se abre al final y nunca es la entrada.
- **Tráfico no querido:** `run` transmite por el puerto que se le nombra. Sin coincidencia exacta no hace nada.
- **Tests con plazos:** `FakeDrone` responde al momento; los únicos tiempos fijos son el asentado de 1,2 s, el `--timeout 1` y el puerto cerrado.
- **Rollback:** revertir el commit; nada más depende de `cli/` hasta OST-407.

## Cambios de la revisión
Los tres primeros se vieron fallar antes de corregirlos:
- **`warnings` en `run`: tramas que drone corta.** Pasan de 16 384 bytes y los contadores no lo reflejan. Mismo texto que la GUI, con `client/framecutwarning.h` (solo la cabecera). Test `runWarnsAboutCutFrames`.
- **`warnings` en `run` y `export`: archivo `.ostm` de una versión posterior.** `OstmFileFormat::open()` devuelve `true` con el aviso en `error`, y la CLI lo perdía. Test `newerFileWarns`.
- **Lectura inicial de contadores también asentada,** justo antes de `startTransmit`. Si otra transmisión acababa de terminar, sus paquetes se sumaban a `tx_pkts` (150 en vez de 100). Cada `run` tarda al menos 1,2 s más. Test `runCountsOnlyItsPackets`.
- **`unreachableDroneExitsQuickly` admite 8 s en vez de 5.** En Windows, un puerto cerrado agota los 4 s del plazo de la CLI, y 1 s de margen es poco para un equipo cargado.
- **`hostName`:** `localhost` conecta con un drone que solo escucha en `127.0.0.1`.

## Aprobaciones
- Revisión de Opus: hecha (`docs/ai/REVIEW_CHECKLIST.md`, `qt-cpp-review` y `ecc:security-review`)
- Aprobación del usuario: no hace falta: el plan está aprobado, el riesgo es medio, y no hay dependencias, descargas, red real, push ni release.
