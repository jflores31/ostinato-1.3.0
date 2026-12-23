# Fase S3 de Ostinato Next: protobuf 36.2 y RPC v2 — plan de implementación

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking. En este repo el ciclo es el de `CLAUDE.md` ("AI workflow"): scout Haiku → brief → aprobación → implementer Sonnet con TDD → revisión de Opus → commit y log.

**Goal:** Ostinato se compila con protobuf 36.2 en Windows y en Linux sin romper ninguna sesión, archivo de streams ni conversación RPC con 1.3.0, y el RPC entre la GUI y drone gana identificador de llamada, plazos que un servidor lento no puede alargar, y TLS opcional.

**Architecture:**
- **El cambio de protobuf no obliga a reescribir el RPC.**
  - La premisa del plan maestro era que protobuf 36 ya no genera los servicios de C++. Es falsa: la etiqueta `v36.2` sigue declarando `Service`, `RpcChannel`, `RpcController` y `Closure` (`src/google/protobuf/service.h`, con la nota "DEPRECATED" en la cabecera), y `NewCallback` (`stubs/callback.h`).
  - `cc_generic_services` sigue en `descriptor.proto`, documentada como obsoleta.
  - Por eso los stubs generados y las ~70 llamadas con `Closure` se quedan, y lo que cambia es la capa de debajo (`rpc/`).
- **Orden** (§31.3 del v1.8: "no migrar RPC y sesiones a la vez"):
  1. fixtures de compatibilidad, con el código de hoy;
  2. protobuf 36.2, sin tocar el RPC;
  3. ADR del RPC v2;
  4. el RPC v2 en dos tareas: llamadas y plazos, después TLS.
- **Compatibilidad del RPC v2:** se negocia en `checkVersion` con dos campos proto2 `optional`. Un par que no los envía (1.3.0, python-ostinato) sigue con el marco de 8 bytes de hoy.

**Tech Stack:** C++20, Qt 6.12.1 (Core, Network, Test), protobuf 7.36.2 de vcpkg (protobuf 36.2, con Abseil y utf8-range), vcpkg en manifiesto en Windows y en Linux, `QSslSocket` (backend schannel en Windows, OpenSSL en Linux), Qt Test + CTest.

**Spec:**
- **Plan maestro de la sesión** (`revisa-todo-el-c-digo-structured-milner.md`, en la carpeta de planes de Claude Code, fuera del repo):
  - tabla "Fase S3" (`:302-308`) y fila S3 (`:362`);
  - mejoras pendientes C8, C9 y C10 (cliente RPC) y A2 (token: almacén de claves y TLS);
  - ADR-0003, mejoras 6 y 7 (`docs/next/ADR-0003-rpc-token.md`).
- **Plan maestro v1.8** (`D:\Proyectos\ostinato-next-orchestrator-kit\Plan_Maestro_Ostinato_Next_2026_v1.8.docx`):
  - §24.3: Protocol Buffers 36.2, "Conservar compatibilidad wire y los .proto heredados; no introducir cambios incompatibles";
  - la tabla de migración: "Mantener .proto y wire format; regenerar y probar compatibilidad de extensiones";
  - F-17: "Load/save old sessions and decode old RPC fixtures";
  - §31.3: "no migrar RPC y sesiones a la vez".

## Contexto

- **protobuf está en 3.21.12** (`vcpkg.json`, override). En Linux viene de apt, porque Ubuntu 24.04 trae esa misma versión; CMake la busca con `FindProtobuf` (`CMakeLists.txt:11-18`).
  - El baseline de vcpkg (`vcpkg-configuration.json`, `1460b31`) llega a protobuf 6.33.4.
  - El registro que ya tiene este PC (`%LOCALAPPDATA%\vcpkg\registries\git`, `128b6e2`, de hoy) trae 7.36.2 (port-version 0 y 1) y 7.37.0, con Abseil 20260817.0.
- **Desde 1.3.0, los `.proto` solo han cambiado en dos campos `optional`** (`auth_token` y `auth_failed`, OST-018): `git diff 0b45670 -- common/*.proto`. El contrato con 1.3.0 está entero.
- **No hay ningún fixture de sesión, de streams ni de RPC.** Los tests del RPC (`tst_pbrpcchannel`, `tst_rpcserver`) usan un servidor falso en 127.0.0.1, pero no guardan los bytes de 1.3.0.
- **Lo que protobuf 30 o posterior cambia y este código usa:**
  - los `name()` de los descriptores devuelven `absl::string_view`, así que `.c_str()` y `QString::fromStdString()` no compilan (`common/pythonfileformat.cpp:88-101`, `client/portgroup.cpp:325`);
  - `::google::protobuf::uint8` (`client/devicegroupmodel.cpp:219`, `client/streammodel.cpp:237`);
  - `DebugString()` lleva un prefijo aleatorio por proceso y ya no se puede volver a leer (v30). Se usa en 10 archivos, entre ellos la redacción del token (`rpc/rpctoken.h`, `tests/tst_rpctoken.cpp`);
  - `RepeatedPtrField` cambia de disposición en memoria (2025-09-19).
- **El RPC de hoy** (`rpc/pbrpcchannel.cpp`, `rpc/rpcconn.cpp`):
  - el marco tiene 8 bytes: tipo u16, método u16 y longitud u32 (`rpc/pbrpccommon.h`). No hay identificador de llamada;
  - el cliente hace una llamada cada vez. La respuesta se acepta si el método coincide con el pendiente (`pbrpcchannel.cpp:299-300`), y el `done` corre dentro de `readyRead` (`:452`);
  - el plazo se reinicia con cada byte leído o escrito (`:487`, `:583`), así que un servidor que envía un byte cada 29 s mantiene viva la llamada (C10). Al caducar, la llamada aborta el socket (`:586-598`), y los `done` de las llamadas en cola no se ejecutan (C8);
  - drone atiende cada conexión en su propio `QThread` (`rpc/rpcserver.cpp:65-69`), una petición tras otra.

## Global Constraints

- protobuf **7.36.2** de vcpkg (protobuf 36.2), la misma en Windows y en Linux, con la versión fijada por override en `vcpkg.json`. Abseil y utf8-range, las del baseline de vcpkg que fije OST-304.
- **Los `.proto` siguen en proto2.**
  - Solo se añaden campos `optional` con números nuevos, y ningún número se reutiliza.
  - No se cambia ningún `required` ni ningún tipo, y no hay migración a Editions.
- **Una sesión `.ossn` o un archivo `.ostm` guardados por esta versión tienen los mismos bytes** que los que guardaba el código de la base, con los mismos metadatos (`generator_version`, `generator_revision`).
- **Un par que no negocia el RPC v2** (la GUI y drone de 1.3.0, python-ostinato) ve exactamente los marcos de hoy.
- **drone sin TLS configurado** se comporta como hoy, y la GUI no cae nunca a texto en claro con un drone marcado "TLS".
- **No se mezclan tareas:** las sesiones y el RPC no cambian en la misma tarea (§31.3), y protobuf cambia en una tarea propia.
- **Repositorio:**
  - un commit por tarea, con su brief, su informe, su entrada en `.claude/orchestrator-log.md` y el PASS de Opus;
  - los commits van en inglés y sin datos personales;
  - las acciones de GitHub, fijadas por SHA;
  - los archivos nuevos llevan la cabecera GPL del repo.
- **Sin aprobación, nada de** push, PR, tag, release ni NuGet. La release sigue esperando al final del proyecto.

## Review Focus

Lo que un usuario se encontraría y ningún test cubriría sin este plan. Cada punto tiene su test en la tarea dueña:
1. **Una sesión guardada por esta versión, abierta en Ostinato 1.3.0:** tiene que abrirse igual. Tests `sessionSaveIsByteIdentical` y `streamsSaveIsByteIdentical` (OST-302), repetidos tras OST-304.
2. **La GUI o python-ostinato de 1.3.0 hablando con el drone nuevo, y la GUI nueva con un drone 1.3.0:** todo funciona como hoy. Tests `v1PeerStaysV1` (OST-303a), sobre los marcos de OST-302.
3. **Bajar una captura de varios GiB por un enlace lento con los plazos nuevos:** no caduca mientras llegan datos a un ritmo razonable. Test `blobDeadlineScalesWithLength` (OST-303a).
4. **drone que muere con llamadas pendientes:** cada `done` corre una sola vez y la GUI no se queda en un estado a medias. Test `doneRunsOnceOnDisconnect` (OST-303a).
5. **TLS con el certificado cambiado, o un drone con TLS obligatorio al que se conecta un cliente sin TLS:** el error dice qué pasa, y nunca se cae a texto en claro. Tests `pinnedFingerprintMismatchFails`, `plainClientOnRequiredGetsError` y `noSilentDowngrade` (OST-303b).

## Patrones a imitar

| Categoría | Fuente | Patrón |
|---|---|---|
| Referencias regenerables | `tests/tst_capturecorpus.cpp:63-84` | una variable de entorno (`OST_CORPUS_WRITE_REFERENCES=1`) escribe la referencia; sin ella el test compara |
| Servidor RPC falso | `tests/tst_pbrpcchannel.cpp:20-30`, `:76-160` | `QTcpServer` en 127.0.0.1:0, `Call` y closures de test (`CountingClosure`, `FunctionClosure`) |
| Campos nuevos del wire | ADR-0003, decisión 1 | campos proto2 `optional`, nunca un valor de enum nuevo en un campo `required` |
| Ajustes de drone | `server/drone_main.cpp:106-117` | claves de `drone.ini` bajo `RpcServer/`; un valor no válido hace fallar el arranque con un mensaje en stderr |
| Ajustes de la GUI por drone | ADR-0003, decisión 5 | grupo propio y clave `<host>:<port>` (`RpcTokens`) |
| ADR | `docs/next/ADR-0003-rpc-token.md` | estado, contexto, decisiones numeradas, alternativas, consecuencias, tests que debe traer la tarea |
| Límites del RPC | `rpc/rpcmsglimit.h` | constantes con nombre y una sola función que decide |

## Estructura de archivos

```
tests/compat/                         fixtures binarios: session.ossn, streams.ostm, rpc/<método>.req y .resp,
                                      rpc/notify.frame, rpc/error.frame; README.md (de dónde salen y cómo regenerarlos)
tests/compatfixtures.h                fillMessage() por reflexión y los constructores de los fixtures
tests/tst_compatfixtures.cpp          abrir, volver a guardar y decodificar los fixtures
vcpkg.json, vcpkg-configuration.json  protobuf 7.36.2 y baseline nuevo (OST-304)
CMakePresets.json, CMakeLists.txt     vcpkg también en los presets linux-* (OST-304)
docs/next/ADR-0004-rpc-v2.md          decisiones del RPC v2 (OST-301)
rpc/rpcframe.h                        cabecera v1 y v2: codificar y decodificar, sin socket (OST-303a)
rpc/pbrpcchannel.*, rpc/rpcconn.*     identificador de llamada, plazos, done una vez; TLS (OST-303a/b)
rpc/rpcserver.*                       detección de TLS por el primer byte (OST-303b)
client/certtrustdialog.*              confiar en la huella de un drone con TLS (OST-303b)
tests/data/tls/                       certificado y clave de test, solo para tests (OST-303b)
tests/tst_rpctls.cpp                  TLS de extremo a extremo en 127.0.0.1 (OST-303b)
```

## Orden y ciclo

```
Paso 0 ─► OST-302 ─► OST-304 ─► OST-301 ─► OST-303a ─► OST-303b
```

- Cada tarea depende de la anterior: los fixtures son la red de OST-304 y de OST-303a, y OST-303a fija el marco que usa OST-303b.
- Puntos de corte:
  - tras OST-304, protobuf 36.2 está terminado y el RPC no ha cambiado;
  - tras OST-303a, el RPC v2 funciona sin TLS.

| Tarea | Riesgo | Scout | Revisión de Opus | Tu aprobación |
|---|---|---|---|---|
| OST-302 | bajo | `common/nativefileformat.*`, `ossnfileformat.*`, `ostmfileformat.*`, `rpc/pbrpccommon.h`, `tests/tst_pbrpcchannel.cpp` | `qt-cpp-review` y evidencias | — |
| OST-304 | alto | todos los usos de la API de protobuf, `CMakeLists.txt:11-18`, presets, `linux.yml`, `windows.yml`, `packaging/make_sbom.py` | `ecc:cpp-build`, `qt-cpp-review`, build real en las 5 configuraciones | dependencia, vcpkg en WSL, CI, el brief |
| OST-301 | alto | `rpc/*`, `server/myservice.cpp` (`checkVersion`), `server/drone_main.cpp`, despliegue de `bin/tls/` | `ecc:architecture-decision-records`, `ecc:security-review` | el ADR |
| OST-303a | alto | `rpc/pbrpcchannel.*`, `rpc/rpcconn.*`, llamadores de `PbRpcChannel` en `client/` | `qt-cpp-review` y `ecc:security-review` | el brief; la prueba en la app real |
| OST-303b | alto | `rpc/rpcserver.*`, `client/portgroup.cpp`, ajustes de la GUI y de drone | `qt-cpp-review`, `qt-ui-design` y `ecc:security-review` | el brief; la prueba en la app real |

---

### Paso 0 (Opus)

- [ ] Fusionar el PR #4 (S2) cuando la CI esté en verde. Ya está aprobado: "Fusiona el PR cuando pase la CI".
- [ ] Crear el worktree `next-fase-s3`, rama `worktree-next-fase-s3`, desde `main` con el merge de S2.
- [ ] Línea base: `ctest --preset msvc-release` y `ctest --preset linux-release` dan `100% tests passed, 0 tests failed out of 43`.
- [ ] Copiar este plan a `docs/superpowers/plans/2026-12-17-ostinato-next-fase-s3-protobuf-rpc.md` y hacer commit: `docs: Phase S3 plan (protobuf 36.2 and RPC v2)`.

---

### Tarea OST-302: fixtures de sesiones, streams y RPC con el contrato de 1.3.0 (F-17)

**Archivos:**
- Crear `tests/compatfixtures.h`, `tests/tst_compatfixtures.cpp`, `tests/compat/` (los binarios y su `README.md`).
- Modificar `tests/CMakeLists.txt`, `.gitattributes` (`tests/compat/** binary`) y `docs/next/FINDINGS-1.3.0.md` (F-17 pasa a parcial).

**Interfaces:**
- Produce (lo usan OST-304 y OST-303a):
  ```cpp
  // tests/compatfixtures.h
  // Fills every field of msg, extensions of OstProto::Protocol included,
  // with values that depend only on the field's number and its depth:
  // scalars non-default, enums the last value, strings "s<number>",
  // bytes 3 bytes, floats exactly representable, repeated fields 2 elements,
  // messages recursively up to maxDepth.
  void fillMessage(google::protobuf::Message *msg, int maxDepth = 4);
  OstProto::SessionContent compatSession();       // 2 port groups, 2 ports each, streams and device groups
  OstProto::StreamConfigList compatStreams();     // one stream per Protocol extension
  QByteArray rpcFrame(quint16 type, quint16 method, const QByteArray &payload); // v1 header + payload
  ```
- Los metadatos de los archivos guardados son fijos en el test: `qApp->setProperty("version", "1.3.0")` y `setProperty("revision", "custom@")`.
- Los fixtures se escriben con `OST_COMPAT_WRITE_FIXTURES=1`; sin ella, el test compara.
- El `README.md` de `tests/compat/` dice de dónde salen: los genera el código de la base con protobuf 3.21.12, y el esquema es el de 1.3.0 más los dos campos `optional` de OST-018.

- [ ] **Paso 1: tests que fallan** (`tst_compatfixtures`):
  - `sessionFixtureOpens`: `OssnFileFormat::open("tests/compat/session.ossn")` devuelve true, y `MessageDifferencer::Equals(abierta, compatSession())`.
  - `sessionSaveIsByteIdentical`: `save(compatSession())` en un `QTemporaryDir` da los mismos bytes que `session.ossn`.
  - `streamsFixtureOpens` y `streamsSaveIsByteIdentical`: lo mismo con `streams.ostm` y `compatStreams()`.
  - `everyProtocolExtensionCovered`: cada extensión de `OstProto::Protocol` del pool generado aparece en `compatStreams()` con al menos un campo puesto.
  - `rpcFramesDecode_data` y `rpcFramesDecode`: una fila por método de `OstProto::OstService` (`descriptor()->method_count()`), en las dos direcciones. La cabecera tiene el tipo y el método esperados, la longitud es la del cuerpo, y el cuerpo es igual a `fillMessage()` del tipo de entrada o de salida, comparado con `MessageDifferencer`.
  - `rpcFramesReencodeIdentical`: volver a serializar cada cuerpo da los mismos bytes.
  - `everyServiceMethodHasFixture`: hay `.req` y `.resp` para cada método. Además están `notify.frame` (un `Notification` lleno) y `error.frame` (el texto "compat error").
- [ ] **Paso 2:** ejecutarlo y ver que falla: faltan los fixtures.
- [ ] **Paso 3:** implementar `fillMessage()` con `Reflection` y los constructores. Escribir los fixtures con `OST_COMPAT_WRITE_FIXTURES=1`, y revisar a mano su tamaño (menos de 1 MiB en total) y el `README.md`.
- [ ] **Paso 4:** `ctest --preset msvc-release` y `ctest --preset linux-release` dan 44 de 44, y los fixtures escritos en Windows y en Linux son idénticos (`sha256sum`).
- [ ] **Paso 5:** commit `test: session, stream and RPC compatibility fixtures of the 1.3.0 contract`.

---

### Tarea OST-304: protobuf 36.2 con vcpkg en Windows y en Linux

**Archivos:**
- **Build:**
  - `vcpkg.json`: override `protobuf` `7.36.2`, port-version 1;
  - `vcpkg-configuration.json`: el baseline del registro en el que protobuf 7.36.2 era la versión de base, buscado con `git log -- versions/baseline.json` en la caché local;
  - `CMakeLists.txt:11-18`: sin `FindProtobuf`; `find_package(protobuf CONFIG REQUIRED)` en las dos plataformas, y un `FATAL_ERROR` si `protobuf_VERSION` no es 7.36.2;
  - `CMakePresets.json`: los presets `linux-*` con `$env{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake` y el triplet `x64-linux`.
- **Código:** los usos que no compilen, con el cambio mínimo:
  - `std::string(descriptor->name())`, o `QString::fromUtf8(sv.data(), qsizetype(sv.size()))`;
  - `std::uint8_t` en lugar de `::google::protobuf::uint8`;
  - `TextFormat::PrintToString` donde un test o un log necesite un texto estable.
- **CI:**
  - `.github/workflows/linux.yml`: fuera `protobuf-compiler` y `libprotobuf-dev` de apt; vcpkg del runner (`VCPKG_INSTALLATION_ROOT`) con caché binaria (`actions/cache`, clave con el hash de `vcpkg.json` y `vcpkg-configuration.json`);
  - `.github/workflows/windows.yml`: la clave de caché de vcpkg también con `vcpkg-configuration.json`.
- **Distribución:** `packaging/make_sbom.py`, para que incluya Abseil y utf8-range.
- **Documentos:**
  - `CLAUDE.md`: el gotcha "protobuf stays at 3.21.12", la fila de la tabla de toolchain, la lista de paquetes de apt y la sección de Linux;
  - `README.md`;
  - `.claude/skills/ostinato-build-windows/SKILL.md`: la fila de protobuf y Abseil;
  - `docs/next/DEPENDENCIES.md` y `ADR-0002-stack.md`.

**Interfaces:**
- Consume `tst_compatfixtures` (OST-302): después del cambio, todas sus filas tienen que pasar sin regenerar nada.
- Produce: el mismo código generado para `OstProto::*` y los mismos stubs de `OstService`, con `cc_generic_services`.

- [ ] **Paso 1 (tú, con aprobación):** en WSL, `git clone https://github.com/microsoft/vcpkg "$HOME/vcpkg"` y `"$HOME/vcpkg/bootstrap-vcpkg.sh" -disableMetrics`, con `VCPKG_ROOT=$HOME/vcpkg`. En Windows no hace falta nada: es el vcpkg de Visual Studio.
- [ ] **Paso 2 (Opus):** fijar el baseline.
  - Comprobar que 7.36.2 sigue sin advisories y que 7.37.0 no cambia la decisión.
  - Antes de cambiar el pin, te pregunto.
- [ ] **Paso 3: rojo.** Con `vcpkg.json` y los presets cambiados, el build falla en los usos de la API. La lista exacta de errores va al informe.
- [ ] **Paso 4:** corregir los usos, sin cambiar el comportamiento.
- [ ] **Paso 5:** ctest 44/44 en `msvc-release`, `msvc-debug`, `linux-release`, `linux-clang-release` y `linux-asan`:
  - `tst_compatfixtures` en verde **sin regenerar** los fixtures;
  - sin avisos nuevos del compilador en el código del repo;
  - sin `runtime error` de ASan ni de UBSan.
- [ ] **Paso 6:** medidas para G5, con 3 ejecuciones y su mediana, antes y después:
  - tamaño de `ostinato.exe` y de `drone.exe`;
  - tiempo de abrir una sesión de 10 000 streams (la importación PCAP de 10 000 paquetes guardada como `.ossn`).
- [ ] **Paso 7:** distribución.
  - `cmake --install` en `out/release-dist/s3-check` y `dist-test.ps1` con código 0.
  - `make_sbom.py` con código 0, y protobuf 7.36.2, Abseil y utf8-range en el SBOM.
  - `dumpbin /dependents` sin DLL nuevas: protobuf y Abseil van estáticos.
- [ ] **Paso 8:** commit `build: protobuf 36.2 through vcpkg on Windows and Linux`.

---

### Tarea OST-301: ADR-0004, el RPC v2

**Archivos:** crear `docs/next/ADR-0004-rpc-v2.md`; modificar `docs/next/README.md` (índice), `SECURITY_MODEL.md` (fila del RPC) y `ADR-0003-rpc-token.md` (las mejoras 6 y 7 apuntan al ADR-0004).

**Propuesta que el ADR examina** (puede cambiarla; cada decisión con sus alternativas y su evidencia):
1. **Servicios genéricos:**
   - se quedan mientras protobuf los genere, porque siguen en 36.2;
   - el ADR anota la salida si una versión futura los quita: despachar por `ServiceDescriptor` y `MessageFactory::generated_factory()`, y un stub propio.
2. **Negociación en `checkVersion`:**
   - campos `optional uint32 rpc_features = 4;` en `VersionInfo` y en `VersionCompatibility`;
   - bit 0, identificador de llamada; bit 1, reservado;
   - drone responde con los bits que pidió el cliente y que él soporta. Sin los dos lados, el marco v1 de hoy.
3. **Marco v2**, a partir del marco que sigue a la respuesta de `checkVersion`:
   - cabecera de 12 bytes: tipo u16, método u16, longitud u32 e identificador de llamada u32;
   - NOTIFY usa el identificador 0;
   - el cliente no envía nada entre `checkVersion` y su respuesta.
4. **Llamadas en curso:**
   - el cliente envía hasta `kMaxCallsInFlight = 8` peticiones sin esperar respuesta, y empareja cada respuesta por su identificador;
   - drone las atiende en orden, como hoy, sin paralelismo en el servidor (`MyService` no es reentrante);
   - una respuesta con un identificador desconocido aborta la conexión (C8).
5. **Plazos (C10):**
   - cada llamada tiene un plazo absoluto de `CallTimeout` desde que se envía;
   - un BINBLOB amplía el plazo a `max(CallTimeout, longitud / kMinBlobRate)`, con `kMinBlobRate = 256 KiB/s`;
   - un byte cada 29 s ya no lo alarga.
6. **`done` (C8, C9):**
   - cada `done` corre exactamente una vez: con la respuesta, un error, el plazo, la desconexión o la destrucción del canal, con `SetFailed()`;
   - corre en diferido (`Qt::QueuedConnection`), con el estado del canal ya actualizado, así que un diálogo modal dentro de un `done` no para la llamada siguiente;
   - `RpcController::StartCancel()` cancela una llamada: si aún no salió, se quita de la cola; si ya salió, su `done` corre con `SetFailed("cancelled")`, y la respuesta que llegue después se descarta por su identificador.
7. **TLS, opcional:**
   - en `drone.ini`, `RpcServer/Tls = off|optional|required` (por defecto `off`), con `RpcServer/TlsCertificate` y `RpcServer/TlsKey` (archivos PEM);
   - el mismo puerto: drone mira el primer byte. `0x16` es un handshake TLS; un marco en claro empieza por `0x00`;
   - con `required`, un cliente en claro recibe un ERROR "TLS required" y se cierra la conexión;
   - la GUI, por port group, tiene la opción "Use TLS" y fija la huella SHA-256 del certificado en el primer uso, tras preguntar (grupo `RpcCertificates`, clave `<host>:<port>`). Una huella distinta es un error con las dos huellas, y nunca se cae a texto en claro;
   - el drone local de la GUI sigue en claro en 127.0.0.1, con el token automático de OST-021.
8. **Almacén de claves del sistema** (ADR-0003, mejora 6): se aplaza a la Fase 4 (SEC-001, SEC-005). En Linux necesita libsecret, una dependencia nueva, y con TLS el token ya no viaja en claro.
9. **Reto-respuesta** (ADR-0003, mejora 7): se rechaza mientras TLS cubra la confidencialidad, y se reconsidera si TLS se usa poco.

- [ ] **Paso 1:** prototipo, fuera del repo (scratchpad).
  - Un `QSslServer` con el backend schannel en modo servidor, con un certificado ECDSA P-256 y una clave PEM generados con el `openssl.exe` de Git for Windows (`C:\Program Files\Git\usr\bin\openssl.exe`), y un cliente `QSslSocket` que fija la huella.
  - Lo mismo en WSL con el backend OpenSSL.
  - Si schannel no acepta la clave PEM, el ADR prueba PKCS#12 (`QSslCertificate::importPkcs12`) y elige el formato.
  - La detección en el mismo puerto: el servidor crea un `QSslSocket` desde el descriptor, mira el primer byte con `peek()` y solo entonces llama a `startServerEncryption()` o sigue en claro.
- [ ] **Paso 2:** escribir el ADR con las decisiones, las alternativas (gRPC, un puerto TLS aparte, STARTTLS tras `checkVersion`, paralelismo en el servidor), las consecuencias y los tests que deben traer OST-303a y OST-303b.
- [ ] **Paso 3 (tú):** aprobar el ADR, con o sin cambios.
- [ ] **Paso 4:** commit `docs: ADR-0004, RPC v2 with call ids, deadlines and optional TLS`.

---

### Tarea OST-303a: identificador de llamada, plazos, cancelación y `done` una vez (C8, C9, C10)

**Archivos:**
- **Modificar:**
  - `common/protocol.proto`: los dos campos `rpc_features`;
  - `rpc/pbrpccommon.h`: `PB_HDR_SIZE_V2 = 12`;
  - `rpc/pbrpcchannel.{h,cpp}` y `rpc/rpcconn.{h,cpp}`;
  - `server/myservice.cpp`: `checkVersion` responde con las funciones;
  - `tests/tst_pbrpcchannel.cpp`, `tests/tst_rpcserver.cpp` y `tests/CMakeLists.txt`;
  - `docs/next/ARCHITECTURE.md` (sección del RPC) y `SECURITY_MODEL.md`.
- **Crear** `rpc/rpcframe.h`.

**Interfaces** (las fija el ADR; esto es la propuesta):
```cpp
// rpc/rpcframe.h
struct RpcHeader { quint16 type; quint16 method; quint32 length; quint32 callId; };
enum class RpcFraming { V1, V2 };
constexpr int rpcHeaderSize(RpcFraming f) { return f == RpcFraming::V1 ? 8 : 12; }
void writeRpcHeader(char *out, RpcFraming f, const RpcHeader &h);      // callId ignored in V1
RpcHeader readRpcHeader(const char *in, RpcFraming f);                  // callId 0 in V1
constexpr quint32 kRpcFeatureCallIds = 1u << 0;
constexpr int kMaxCallsInFlight = 8;
constexpr quint32 kMinBlobRate = 256 * 1024;                            // bytes/s
```

- [ ] **Paso 1: tests que fallan.**
  - **`tst_pbrpcchannel`**, con el servidor falso:
    - `doneRunsOnceOnDisconnect`: 3 llamadas pendientes y el servidor cierra; cada `CountingClosure` cuenta 1 y cada controlador tiene `Failed()`;
    - `doneRunsOnceOnTimeout`;
    - `slowServerCannotKeepCallAlive`: con `CallTimeout` de 500 ms y un byte cada 100 ms, la llamada falla antes de 700 ms;
    - `blobDeadlineScalesWithLength`: un BINBLOB de 4 MiB a 1 MiB/s con `CallTimeout` de 1 s termina bien;
    - `responsesMatchedById`: dos llamadas en curso, cada respuesta va a su `done`;
    - `unknownCallIdAborts`;
    - `pipelinedCallsKeepOrder`;
    - `cancelledCallDropsLateResponse`: una llamada cancelada tras salir falla con "cancelled", y su respuesta, cuando llega, no toca otra llamada;
    - `cancelBeforeSendRemovesFromQueue`;
    - `modalInDoneDoesNotStallNextCall`: un `done` que corre un `QEventLoop` anidado durante 1 s mientras la llamada siguiente termina dentro de su plazo;
    - `v1PeerStaysV1`: un servidor que no anuncia funciones recibe marcos de 8 bytes, iguales a los fixtures de OST-302.
  - **`tst_rpcserver`:**
    - `v1ClientUnchanged`: los `.req` de OST-302 reciben respuestas de 8 bytes;
    - `v2FramesAfterNegotiation`;
    - `callIdEchoed`.
  - **`rpcframe`**: ida y vuelta de V1 y V2, en big endian.
- [ ] **Paso 2:** ver que fallan.
- [ ] **Paso 3:** implementar según el ADR. El límite de `rpcmsglimit.h` y la cola de `kMaxPendingRpcCalls` no cambian.
- [ ] **Paso 4:** ctest completo en las 5 configuraciones, y `tst_compatfixtures` sin regenerar.
- [ ] **Paso 5 (Opus, con tu aprobación):** prueba en la app real en el loopback, sin pulsar Start.
  - Conectar, aplicar una sesión de 1000 streams y ver una captura vacía.
  - Matar drone con llamadas pendientes: la GUI marca el port group como desconectado y reconecta.
- [ ] **Paso 6:** commit `feat: RPC call ids, absolute call deadlines, cancellation and done-once semantics`.

---

### Tarea OST-303b: TLS opcional en el RPC

**Archivos:**
- **Modificar:**
  - `rpc/rpcserver.{h,cpp}`: la detección por el primer byte y `QSslSocket` en modo servidor;
  - `rpc/rpcconn.cpp`;
  - `rpc/pbrpcchannel.{h,cpp}`: `QSslSocket` en modo cliente y la comprobación de la huella;
  - `server/drone_main.cpp`: las claves `RpcServer/Tls*`; un archivo que falta o no se lee hace fallar el arranque;
  - `client/portgroup.{h,cpp}` y los ajustes;
  - `tests/CMakeLists.txt`;
  - `README.md` (cómo crear un certificado con `openssl`), `CLAUDE.md` y `docs/next/SECURITY_MODEL.md`.
- **Crear:**
  - `client/certtrustdialog.{h,cpp,ui}`;
  - `tests/data/tls/` (certificado y clave de test, generados con el `openssl` de Git y marcados "test only" en su `README.md`);
  - `tests/tst_rpctls.cpp`.

**Interfaces:** las del ADR-0004, decisión 7. En la GUI, `bool PortGroup::useTls() const` y `void setUseTls(bool)`, guardado por `<host>:<port>` y nunca en la `.ossn`, como el token.

- [ ] **Paso 1: tests que fallan** (`tst_rpctls`, drone en 127.0.0.1:0):
  - `tlsHandshakeAndCall`: `checkVersion` y `getPortIdList` por TLS;
  - `plainClientOnOptionalWorks`;
  - `plainClientOnRequiredGetsError`: el ERROR "TLS required" llega y la conexión se cierra;
  - `pinnedFingerprintMismatchFails`;
  - `noSilentDowngrade`: un cliente con TLS contra un drone sin TLS falla, y no reintenta en claro;
  - `firstUseAsksForTrust`: la lógica del diálogo, offscreen;
  - `missingKeyFileFailsStart`;
  - `tokenOverTlsIsNotInClear`: los bytes que ve un proxy entre los dos no contienen el token.
- [ ] **Paso 2:** ver que fallan.
- [ ] **Paso 3:** implementar.
- [ ] **Paso 4:** ctest en las 5 configuraciones; `dist-test.ps1`; el backend TLS de `bin/tls/` en la distribución.
- [ ] **Paso 5 (Opus, con tu aprobación):** prueba en la app real.
  - Un drone a mano en 127.0.0.1:7879 con `Tls=required` y el certificado de test.
  - La GUI pide confiar en la huella, se conecta y aplica una sesión, sin pulsar Start.
  - Con otro certificado, el error de la huella.
- [ ] **Paso 6:** commit `feat: optional TLS on the drone RPC with certificate pinning`.

---

## Comandos de verificación

**Windows:**
```powershell
& 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\Tools\Launch-VsDevShell.ps1' -Arch amd64 -HostArch amd64 -SkipAutomaticLocation
$env:PATH = "C:\Qt\6.12.1\msvc2022_64\bin;$env:USERPROFILE\.cargo\bin;$env:PATH"
cmake --preset msvc-release; cmake --build --preset msvc-release; ctest --preset msvc-release
cmake --preset msvc-debug;   cmake --build --preset msvc-debug;   ctest --preset msvc-debug
```

**WSL**, desde OST-304 con `VCPKG_ROOT=$HOME/vcpkg`:
```bash
for p in linux-release linux-clang-release linux-asan; do
  cmake --preset $p && cmake --build --preset $p && ctest --preset $p || break
done
```

Al final de la fase: 44 o más tests en verde en las 5 configuraciones, `tst_compatfixtures` con los fixtures de OST-302 sin regenerar, y la CI de Windows y Linux en verde tras el push aprobado.

## Aprobaciones que necesito de ti

1. **El enfoque:** protobuf se cambia sin reescribir el RPC (los servicios genéricos siguen en 36.2), y el RPC v2 va encima de los stubs de hoy.
2. **La dependencia:**
   - protobuf **7.36.2** (36.2, como dice el plan maestro), no 7.37.0, que salió hace poco;
   - con Abseil (Apache-2.0) y utf8-range (BSD-3-Clause), de vcpkg en las dos plataformas;
   - vcpkg descarga sus fuentes de GitHub;
   - el baseline nuevo de vcpkg.
3. **vcpkg en WSL** (`git clone` y bootstrap, descargas) y **la CI de Linux con vcpkg** en vez de apt (la primera compilación tarda más; luego, caché).
4. **El ADR-0004** (OST-301), con sus decisiones. En particular:
   - TLS opcional en el mismo puerto;
   - un certificado y una clave de test versionados, solo para tests;
   - el almacén de claves aplazado a la Fase 4;
   - el reto-respuesta rechazado.
5. **Los briefs de riesgo alto** (OST-304, OST-303a y OST-303b): te los enseño antes de pasarlos al implementer, como en OST-202.
6. **Las pruebas en la app real** (OST-303a y OST-303b) en el loopback, sin Start, y **push y PR** de la rama al final.

## Riesgos

| Riesgo | Prob. | Mitigación |
|---|---|---|
| protobuf 36.2 rompe la compilación en más sitios de los vistos (`string_view`, tipos quitados, `RepeatedPtrField`) | Alta | Cambios mecánicos y mínimos; la lista exacta en el informe de OST-304 |
| La serialización de 36.2 da otros bytes para el mismo mensaje | Baja | `sessionSaveIsByteIdentical` y `rpcFramesReencodeIdentical`. Si cambian, BLOCKED y te pregunto: se pueden aceptar si `MessageDifferencer` dice que son iguales, documentándolo |
| Compilar protobuf y Abseil con vcpkg alarga los builds locales y de la CI | Media | Caché binaria de vcpkg en local y en la CI; solo la primera vez |
| El vcpkg de Visual Studio (el local y el del runner `windows-2022`) es demasiado viejo para los ports del baseline nuevo | Media | OST-304, paso 2: probar el baseline con el vcpkg de los dos sitios; si el del runner no sirve, la CI usa el vcpkg del repo de Microsoft en el commit del baseline |
| `-fsanitize` de `linux-asan` con protobuf y Abseil sin instrumentar, o Clang enlazando bibliotecas de vcpkg compiladas con GCC | Baja | Las 3 configuraciones de Linux en OST-304, antes de tocar el RPC |
| Una versión futura de protobuf quita los servicios genéricos | Baja en esta fase | El ADR-0004 anota la salida (despacho por descriptor) |
| El backend schannel no sirve en modo servidor con una clave PEM | Media | Prototipo en OST-301 antes de decidir; PKCS#12 como alternativa |
| Un cliente externo (python-ostinato) negocia mal o recibe marcos v2 | Baja | Solo hay v2 si los dos lados lo piden; `v1PeerStaysV1` y `v1ClientUnchanged` |
| `done` en diferido cambia el orden en que la GUI ve las respuestas | Media | Los `done` corren en el orden de las llamadas; `pipelinedCallsKeepOrder` y prueba en la app real |
| El plazo absoluto corta una llamada legítima larga (sesión de 10 000 streams con drone en `-d`, punto E20) | Media | `CallTimeout` configurable como hoy; los BINBLOB por ritmo mínimo; el README lo dice |
| `DebugString()` con prefijo aleatorio rompe un test o un log que compara texto | Media | `TextFormat::PrintToString` donde haga falta un texto estable (OST-304) |

## Complejidad

**Alta.** Estimación, con la revisión de Opus:
- OST-302: 2-3 días;
- OST-304: 3-5 días, más los builds de vcpkg;
- OST-301: 2-3 días;
- OST-303a: 4-6 días;
- OST-303b: 4-6 días.

Total: **3-4 semanas**.

## Aceptación

- [ ] OST-302, OST-304, OST-301, OST-303a y OST-303b commiteadas en `worktree-next-fase-s3`, cada una con su brief, su informe, el PASS de Opus y su entrada en el log.
- [ ] protobuf 7.36.2 en Windows y en Linux, con la versión comprobada por CMake, y en el SBOM con Abseil y utf8-range.
- [ ] `tst_compatfixtures` en verde tras OST-304 y tras OST-303a/b sin regenerar los fixtures: las sesiones, los streams y los marcos RPC de 1.3.0 se leen, y lo que se guarda tiene los mismos bytes.
- [ ] RPC v2 negociado, con cancelación por llamada y C8, C9 y C10 cerrados y probados; TLS opcional con la huella fijada; sin caída a texto en claro.
- [ ] Las 5 configuraciones en verde, sin avisos nuevos ni errores de ASan o UBSan.
- [ ] F-17 en `fixed`; `SECURITY_MODEL.md`, `ARCHITECTURE.md`, `DEPENDENCIES.md`, `ADR-0002` y `CLAUDE.md` al día.
- [ ] Ningún dato personal en los commits; push y PR solo con tu aprobación.

## Fuera de alcance

- **Quitar los servicios genéricos de protobuf:** solo si una versión los quita.
- **Migrar los `.proto` a Editions**, o cualquier cambio de esquema que no sea un campo `optional` nuevo.
- **El campo de la tasa en Bits/Sec** (G35, OST-530): cambia la sesión, y va en la Fase 4 con estos fixtures.
- **Paralelismo dentro de drone**, un plazo de lectura en drone para un cliente lento, el almacén de claves, la pausa tras un token erróneo (SEC-001) y el registro de fallos (SEC-005): Fase 4.
- **REST, WebSocket y SDK de Python:** Fase 4.
- **OST-115** (retirar el importador anterior): espera a la primera release publicada.
