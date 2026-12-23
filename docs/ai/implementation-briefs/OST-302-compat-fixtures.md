# Brief de implementación — OST-302: fixtures de sesiones, streams y RPC con el contrato de 1.3.0

- **Plan:** `docs/superpowers/plans/2026-12-17-ostinato-next-fase-s3-protobuf-rpc.md`, tarea OST-302 (F-17).
- **Riesgo (§34.7):** bajo. Solo añade tests y datos de test; no cambia ningún archivo de producción.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase-s3`, rama `worktree-next-fase-s3`, base `d3ab5b7` (el commit del plan, sobre `4db5429`).

## Objetivo
Un test, `tst_compatfixtures`, con fixtures binarios versionados:
- una sesión `.ossn`;
- un archivo de streams `.ostm`;
- un marco RPC por petición y por respuesta de cada método de `OstService`, uno NOTIFY y uno ERROR.

El test comprueba que esos fixtures se leen y que, al volver a guardarlos, salen los mismos bytes. Es la red de seguridad de OST-304 (protobuf 36.2) y de OST-303a (RPC v2): esas tareas tienen que pasarlo **sin regenerar** nada.

## Comportamiento actual (evidencia del scout)
- **Ningún test abre ni guarda** `.ossn` ni `.ostm`, y ninguno guarda bytes de marcos RPC (búsqueda en `tests/`).
- **Formatos nativos**, todos síncronos y compilados en `ostprotogui` (`common/CMakeLists.txt:132`, `:205-215`):
  - `OssnFileFormat::open(fileName, SessionContent&, error)` y `save(const SessionContent&, fileName, error)` (`common/ossnfileformat.h:31-34`);
  - `OstmFileFormat::open(fileName, StreamConfigList&, error)` y `save(const StreamConfigList, fileName, error)` (`common/ostmfileformat.h:32-35`).
- **Lo que se guarda además del contenido** (`common/nativefileformat.cpp:438-451`):
  - `format_version` 0.2.4, constantes (`nativefileformat.h:72-74`);
  - `generator_name` de `qApp->applicationName()`;
  - `generator_version` y `generator_revision` de `qApp->property("version")` y `property("revision")` (en `client/main.cpp:83-86`);
  - un CRC32C al final.

  No hay fechas ni datos de la máquina.
- **`open()` no valida el contenido de negocio:** solo la magia, el checksum, el tipo y la versión (`nativefileformat.cpp:71-259`). `OssnFileFormat` exige `session` y `OstmFileFormat` exige `streams` (`ossnfileformat.cpp:40`, `ostmfileformat.cpp:40`).
- **Esquema** (`common/*.proto`, proto2, sin `group`, `oneof`, `map` ni `packed`):
  - `Protocol` tiene `extensions 100 to 199` y `200 to 500`, y el enum `Protocol.k` con los identificadores (`protocol.proto:125-165`);
  - `EncapEmulation` (`:341`), `DeviceGroup` (`:351`), `PortDeviceList` (`:362`) y `PortNeighborList` (`:368`) también tienen extensiones (`emulproto.proto`);
  - los campos `required` incluyen `Stream.stream_id`, `Protocol.protocol_id`, `Port.port_id` y `DeviceGroup.device_group_id`.
- **Marco RPC** (`rpc/pbrpccommon.h:28-39`):
  - 8 bytes en big endian: tipo u16, método o tipo de notificación u16, longitud u32 (`rpc/rpcconn.cpp:115-121`);
  - el método es `method->index()` en `OstService`, con 28 métodos (`protocol.proto:371-414`);
  - ERROR lleva un texto UTF-8 plano (`rpcconn.cpp:146-152`);
  - NOTIFY lleva un `OstProto::Notification`, con el tipo en el campo del método (`rpcconn.cpp:269`).
- **Datos de test:** `tests/CMakeLists.txt` define `OST_CORPUS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/corpus"` (`:59`). `tst_capturecorpus.cpp:63-84` escribe referencias con `OST_CORPUS_WRITE_REFERENCES=1`.
- **`.gitattributes`:** `* text=auto eol=lf`. `.ossn` y `.ostm` **no** están marcados como binarios (`:2`, `:5-14`).

## Comportamiento deseado
`tst_compatfixtures` pasa con los fixtures de `tests/compat/`, y falla si un cambio del código o de protobuf cambia los bytes que se guardan o el modo de leerlos.

## Alcance permitido
- **Crear:**
  - `tests/compatfixtures.h`: solo funciones `inline`, para que la incluyan también los tests de OST-303a;
  - `tests/tst_compatfixtures.cpp`;
  - `tests/compat/`: `session.ossn`, `streams.ostm`, `rpc/<método>.req` y `rpc/<método>.resp` (con el nombre del método en `OstService`), `rpc/notify.frame`, `rpc/error.frame` y `README.md`.
- **Modificar:**
  - `tests/CMakeLists.txt`: `ost_add_test(tst_compatfixtures INCLUDES rpc LIBS ostprotogui ostproto)` o lo que haga falta para enlazar, y `OST_COMPAT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/compat"`;
  - `.gitattributes`: `*.ossn binary`, `*.ostm binary` y `tests/compat/** binary`;
  - `docs/next/FINDINGS-1.3.0.md`: la fila F-17 pasa a `partial`, con este commit y "fixtures; the protobuf upgrade checks them in OST-304".

## Fuera de alcance
- Cualquier archivo fuera de `tests/`, `.gitattributes` y la fila F-17. Ni `common/`, ni `rpc/`, ni `server/`, ni `client/`.
- Cambiar los `.proto`.
- Probar el RPC de extremo a extremo con sockets: eso es OST-303a, que usará estos marcos.

## Interfaces y compatibilidad
- **C++/Qt/API**, en `tests/compatfixtures.h`:
  ```cpp
  // Fills every field of msg, extensions included (every extension of its
  // descriptor found in the generated pool), with values that depend only on
  // the field's number and the depth: integers (number + depth*1000), bools
  // true, enums the last value, strings "s<number>", bytes the 3 bytes
  // {number, depth, 0xff}, floats and doubles number + 0.5, repeated fields 2
  // elements, messages recursively up to maxDepth (deeper: left unset unless
  // required, then filled with its required fields only).
  void fillMessage(google::protobuf::Message *msg, int maxDepth = 4);
  OstProto::SessionContent compatSession();   // 2 port groups x 2 ports, 2 streams and 1 device group each
  OstProto::StreamConfigList compatStreams(); // one stream per value of OstProto::Protocol::k
  QByteArray rpcFrame(quint16 type, quint16 method, const QByteArray &payload); // v1 header + payload
  QByteArray readCompatFile(const QString &relativePath);  // under OST_COMPAT_DIR; QFAIL-friendly empty on error
  ```
- **`compatStreams()`:** el stream k lleva `stream_id` k+1. En `protocol` pone un `Protocol` con `protocol_id.id` igual al valor del enum, y la extensión con ese número de campo, llena con `fillMessage()`.
- **Metadatos fijos en `initTestCase()`:** `QCoreApplication::setApplicationName("Ostinato")`, `qApp->setProperty("version", "1.3.0")` y `qApp->setProperty("revision", "custom@")`.
- **Protobuf:** ningún cambio de esquema.
- **Sesiones y PCAP:** solo lectura y escritura en un `QTemporaryDir`. `tests/compat/` solo se escribe con `OST_COMPAT_WRITE_FIXTURES=1`.
- **Windows y Linux:** los fixtures escritos en las dos plataformas tienen que ser idénticos.
- **Compatibilidad hacia atrás:** el `README.md` de `tests/compat/` dice de dónde salen.
  - Los escribió el código de la base, con protobuf 3.21.12.
  - El esquema es el de 1.3.0 (`0b45670`) más dos campos `optional` (`VersionInfo.auth_token` y `VersionCompatibility.auth_failed`, OST-018).
  - Cómo regenerarlos, y que solo se regeneran con un cambio de esquema aprobado.

## Dependencias y licencia
- Ninguna dependencia nueva. Aprobación: no hace falta.

## Tests
- **Unitarios** (`tests/tst_compatfixtures.cpp` con `ost_add_test()`). Cada test, con su aserción:
  - **`sessionFixtureOpens`:** `OssnFileFormat().open(OST_COMPAT_DIR "/session.ossn", s, err)` devuelve true, `err` vacío y `MessageDifferencer::Equals(s, compatSession())`.
  - **`sessionSaveIsByteIdentical`:** `save(compatSession(), tmp)`; los bytes de `tmp` son iguales a los de `session.ossn`.
  - **`streamsFixtureOpens`** y **`streamsSaveIsByteIdentical`:** lo mismo con `OstmFileFormat`, `streams.ostm` y `compatStreams()`.
  - **`everyProtocolIdHasExtension`:** para cada valor de `OstProto::Protocol::k` (`Protocol_k_descriptor()`), el pool generado tiene una extensión de `Protocol` con ese número, y `compatStreams()` la tiene puesta con al menos un campo.
    - Si un valor no tiene extensión, va en una lista de exclusión del test con el motivo, y el informe la cita.
    - Para que el enlazador no quite las extensiones, el test referencia los `.pb.h` o registra los protocolos como lo hace `ostproto`; el informe dice cómo.
  - **`rpcFramesDecode_data`** y **`rpcFramesDecode`:** una fila por método (`OstService::descriptor()->method_count()`, 28) y dirección.
    - La cabecera del `.req` dice tipo 1 y método `index()`; la del `.resp`, tipo 2 y el mismo método.
    - La longitud es la del cuerpo.
    - El cuerpo parseado con el prototipo de entrada o de salida es igual (`MessageDifferencer`) a `fillMessage()` de ese tipo.
  - **`rpcFramesReencodeIdentical`:** `rpcFrame(tipo, método, cuerpo.SerializeAsString())` da los mismos bytes que el archivo.
  - **`notifyAndErrorFrames`:** `notify.frame` tiene tipo 5, el tipo de notificación `portConfigChanged` y un `Notification` lleno; `error.frame` tiene tipo 4, método 0 y el texto UTF-8 "compat error".
  - **`everyServiceMethodHasFixture`:** existen `.req` y `.resp` para los 28 métodos, y no sobra ninguno.
- **Regresión:** `ctest` completo, 44 de 44.
- **Windows:** `ctest --preset msvc-release` y `ctest --preset msvc-debug`.
- **Linux (WSL):** `ctest --preset linux-release`. Los fixtures que escriba WSL con `OST_COMPAT_WRITE_FIXTURES=1` en una carpeta aparte (copiando `tests/compat` antes) son idénticos a los de Windows: `sha256sum` de todos.
- **Fixtures offline:** todo sintético; sin red.
- **Rojo primero:** el test falla antes de escribir los fixtures (faltan los archivos) y el informe lo muestra.

## Criterios de aceptación
- [ ] `tst_compatfixtures` pasa en `msvc-release`, `msvc-debug` y `linux-release`, y ctest da 44 de 44.
- [ ] Los fixtures de Windows y de Linux son idénticos; menos de 1 MiB en total.
- [ ] `.gitattributes` marca los fixtures como binarios (`git check-attr -a tests/compat/session.ossn` dice `binary`).
- [ ] Un cambio de un byte en `session.ossn` hace fallar `sessionFixtureOpens` (por el checksum), y uno en un `.resp`, `rpcFramesDecode`. Se comprueba una vez a mano y va al informe, sin dejarlo en el árbol.
- [ ] No se modificó ningún archivo fuera del alcance.
- [ ] Comandos de test exactos y resultados reales en el informe.

## Riesgos y rollback
- **`fillMessage()` puede entrar en un bucle con tipos recursivos:** lo corta `maxDepth`.
- **Un campo `required` a más profundidad** deja el mensaje sin inicializar: se rellena solo con sus `required`, y `IsInitialized()` se comprueba en el test.
- **Extensiones que el enlazador quita:** las detecta `everyProtocolIdHasExtension`.
- **Rollback:** borrar los archivos nuevos y revertir `tests/CMakeLists.txt`, `.gitattributes` y la fila F-17.

## Aprobaciones
- Revisión de Opus: pendiente.
- Aprobación del usuario: no hace falta (riesgo bajo, sin dependencias). El plan de S3 está aprobado ("Sí, apruebo").
