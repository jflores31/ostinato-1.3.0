# Brief de implementación — OST-402: contrato `TrafficBackend` y manifiesto de capacidades

- **Plan:** `docs/superpowers/plans/2026-12-18-ostinato-next-fase3-motores-generacion-cli.md`, tarea OST-402, con los cambios de `docs/next/ADR-0005-traffic-backend.md`. Si el plan y el ADR difieren, manda el ADR.
- **Riesgo (§34.7):** alto: añade un método al RPC y un bit a la negociación, que tienen que ser invisibles para un par 1.3.0
- **Worktree:** `.claude/worktrees/next-fase3-a8861c`, rama `JeshuF/next-fase3-a8861c`, base: el commit de OST-401b

## Objetivo
Un cliente sabe qué puede hacer cada puerto de un drone antes de enviarle nada, y un par 1.3.0 ve los mismos marcos que hoy.

## Comportamiento actual (evidencia)
- **Negociación:** `rpc/rpcframe.h:76-77` define solo el bit 0. `server/versioncheck.h:76-78` responde los bits ofrecidos que drone soporta. La GUI ofrece el bit 0 (`client/portgroup.cpp:259`) y no mira los concedidos; la CLI ofrece el bit 0 y los guarda (`cli/droneclient.cpp:79`, `:95`; `grantedFeature()` en `cli/droneclient.h`).
- **Servicio:** 28 métodos (`common/protocol.proto:379-418`); los nuevos van al final. `tst_compatfixtures.cpp:293` exige 28, y un `.req` y un `.resp` por método.
- **Un drone que no conoce algo no lo dice:** se salta un protocolo sin registrar con un aviso en su log (`common/streambase.cpp:114-118`).
- **Longitudes:** `frame_len` incluye el FCS. drone envía entero hasta 16384 + 4 bytes, y nada si quedan 0 o menos sin el FCS (`common/streambase.cpp:626-634`).
- **Protocolos:** los 30 valores de `OstProto::Protocol::k` están registrados en `ProtocolManager`, y son los de 1.3.0.
- **`PortGroup`** pide `getPortIdList` → `getPortConfig` → (`getDeviceGroupIdList`, `getStreamIdList`). El orden de los dos últimos importa (comentario `XXX` en `processPortConfigList()`).

## Comportamiento deseado
1. **`checkVersion`:** drone concede el bit 1, `kRpcFeatureCapabilities`, solo si se lo ofrecen. La GUI y la CLI ofrecen los bits 0 y 1.
2. **`getCapabilities`:** drone devuelve, por cada id válido, el manifiesto del motor `pcap` en JSON; omite los ids no válidos, como `getPortConfig`.
3. **GUI:** si drone concede el bit, `PortGroup` llama a `getCapabilities` justo después de enviar `getPortConfig`, y cada `Port` guarda su manifiesto. Sin el bit, o hasta que llegue la respuesta, el puerto tiene `legacyCapabilities()`. Nada más cambia en la interfaz.
4. **CLI:** `ports` añade `"capabilities"` a cada puerto, con el manifiesto o el de 1.3.0.
5. **Contrato:** `TrafficBackend` y `JobLifecycle` existen y están probados. `MyService` todavía no los usa: eso es OST-403.

## Alcance permitido
- **Crear:** `common/enginecapabilities.{h,cpp}`, `server/trafficbackend.h`, `tests/tst_enginecapabilities.cpp`, `tests/compat/rpc/getCapabilities.req` y `.resp`.
- **Modificar:**
  - `common/protocol.proto`, `common/CMakeLists.txt` (en `ostproto`);
  - `rpc/rpcframe.h` (el bit nuevo y `kRpcFeaturesSupported`);
  - `server/myservice.{h,cpp}` (`getCapabilities`);
  - `client/portgroup.{h,cpp}`, `client/port.h`;
  - `cli/droneclient.cpp`, `cli/clicommands.cpp`;
  - `tests/CMakeLists.txt`, `tests/fakedrone.h`, `tests/tst_cli.cpp`, `tests/tst_myservice.cpp`, `tests/tst_rpctoken.cpp`, `tests/tst_pbrpcchannel.cpp`, `tests/tst_compatfixtures.cpp` (28 → 29) y `tests/compat/README.md`;
  - `docs/next/README.md` (fila del ADR-0005), `docs/next/ARCHITECTURE.md` y `CLAUDE.md` (una nota de arquitectura).

## Fuera de alcance
- `docs/next/ADR-0005-traffic-backend.md`: lo escribe y lo cambia Opus. Si algo del ADR no se puede cumplir, para y dilo.
- `PcapBackend` y cualquier cambio en `startTransmit`, `stopTransmit`, `getStats`, `AbstractPort` o `server/pcap*` (OST-403).
- Llamar a `validateStreams()` desde la GUI o la CLI: hoy no hay nada nuevo que rechazar (OST-404b).
- `agent_json` (OST-408), funciones nuevas de generación, y regenerar o tocar los fixtures que ya existen.
- `rpc/pbrpcchannel.*`, `rpc/rpcconn.*` y `server/versioncheck.h`: funcionan sin cambios. Si no fuera así, para y dilo.

## Interfaces y compatibilidad
- **Protobuf** (`common/protocol.proto`):
  ```proto
  message PortCapabilities {
      required PortId port_id = 1;
      // JSON document (common/enginecapabilities.h, ADR-0005)
      optional string manifest_json = 2;
  }
  message PortCapabilitiesList {
      repeated PortCapabilities port_capabilities = 1;
      // 2: agent_json (OST-408)
  }
  // OstService, after build()
  rpc getCapabilities(PortIdList) returns (PortCapabilitiesList);
  ```
- **C++:**
  ```cpp
  // common/enginecapabilities.h
  constexpr qsizetype kMaxManifestBytes = 64 * 1024;
  constexpr int kMaxValidationIssues = 100;

  struct EngineCapabilities {
      QString engineId, engineVersion;
      QStringList platforms;
      bool tx = false, rx = false, statelessStreams = false, statefulTcp = false,
           programmable = false;
      QString hardwareTimestamps;           // "none" | "per-nic-capability"
      QStringList features;                 // other members of "features" that are true
      QStringList rateUnits, transmitModes, lengthModes, fieldModifiers, signatures;
      QList<int> protocols;                 // OstProto::Protocol::k
      int minFrameBytes = 0, maxFrameBytes = 0, maxPorts = 0;  // 0: unknown (null)
      QString timestampSource;              // "software" | "nic-hardware" | "none"
      std::optional<qint64> timestampResolutionNs;
      bool timestampAccuracyKnown = false;

      bool operator==(const EngineCapabilities &) const = default;
      QJsonObject toJson() const;
      static std::optional<EngineCapabilities> fromJson(const QJsonObject &, QString *error);
  };
  EngineCapabilities legacyCapabilities();  // a 1.3.0 drone
  // The manifest of a port in the reply of getCapabilities. Without the port, or with a
  // manifest that cannot be read: legacyCapabilities(), and the reason in *warning
  EngineCapabilities portCapabilities(const OstProto::PortCapabilitiesList &, quint32 portId,
                                      QString *warning);

  struct ValidationIssue { QString code, field, reason, recommendation; };
  // code: "unsupported_feature" | "out_of_range"
  QList<ValidationIssue> validateStreams(const EngineCapabilities &,
                                         const OstProto::StreamConfigList &);

  // server/trafficbackend.h (no .cpp)
  enum class JobState { Draft, Validating, Preparing, Running, Stopping,
                        Completed, Failed, Cancelled };
  class JobLifecycle {
  public:
      JobState state() const;
      bool moveTo(JobState next, const QString &reason = {}); // false, and no change, if illegal
      QString reason() const;
  };
  struct BackendResult { bool ok = true; QString error; };
  struct BackendStats {
      quint64 txAttempts = 0, txPkts = 0, txFailures = 0, txBytes = 0, rxPkts = 0, rxBytes = 0;
      QString source;                       // "software" | "hardware" | "engine"
      QString timestampSource;
  };
  class TrafficBackend {                    // one per port; under the lock of the port
  public:
      virtual ~TrafficBackend() = default;
      virtual EngineCapabilities capabilities() const = 0;
      virtual QList<ValidationIssue> validate() const = 0;
      virtual BackendResult prepare() = 0;
      virtual BackendResult start() = 0;
      virtual BackendResult stop() = 0;     // idempotent
      virtual BackendStats snapshot() const = 0;
      virtual JobState state() const = 0;
      virtual void cleanup() = 0;           // idempotent
  };
  ```
- **Manifiesto:** la forma, las claves y los valores del ejemplo del ADR-0005, decisión 3.
  - `legacyCapabilities()` lleva los 30 números de protocolo escritos: es una foto de 1.3.0 y no puede crecer con el enum.
  - drone construye el suyo a partir de `legacyCapabilities()`, con la plataforma y la versión reales y los valores de `Protocol::k` que `OstProtocolManager` tiene registrados.
  - Las claves de los límites y `resolution_ns` tienen que estar, aunque sean `null`. Un número tiene que ser entero, mayor que 0 y caber en su tipo.
- **`validateStreams()`:**
  - lee el proto (`core`, `protocol[].protocol_id`, `protocol[].variable_field[].mode`) y no crea `StreamBase`;
  - longitudes: `frame_len` en `fixed`; el mínimo y el máximo en los modos variables; 64 y 1518 en `imix`. Un límite desconocido no se comprueba;
  - `unsupported_feature` en todos los streams; `out_of_range` solo en los activados;
  - `field` usa los nombres del proto y la posición en la lista: `stream[3].protocol[1].variable_field[0].mode`;
  - se para en `kMaxValidationIssues`.
- **`PortGroup`:** el callback empieza con `if (droppedWithConnection(controller)) return;` y borra el controller. Recorre sus propios `mPorts` y busca cada id en la respuesta con `portCapabilities()`: nunca indexa con un id de la respuesta. Un RPC fallido o un aviso van al log (`logWarn`), y la conexión sigue.
- **Bits concedidos:** `verCompat->rpc_features()` combinado con lo que el cliente ofreció.
- **Sesiones y PCAP:** sin cambios.
- **Compatibilidad hacia atrás:** la tabla del ADR-0005.

## Dependencias y licencia
- Ninguna nueva. Archivos nuevos con la cabecera GPL del repo (como `client/themedlogo.h`).

## Tests
Escríbelos primero y mira cómo fallan (si no compilan todavía, crea las interfaces con cuerpos vacíos). Guarda esa salida en `out/ost402/red.log`.

| Test | Comprueba |
|---|---|
| **`tst_enginecapabilities`** (nuevo) | |
| `jsonRoundTrip` | el de 1.3.0 y otro con todos los campos distintos de su valor por defecto, un límite `null` y una función extra |
| `fromJsonRejectsBadDocuments_data` | cada clave obligatoria, quitada y con un tipo erróneo; un límite negativo, 0, con decimales y de 2^40. El error nombra la clave |
| `unknownKeysAreIgnored` | en la raíz y dentro de `features` y `limits` |
| `legacyMatches130` | todos los valores; 30 protocolos, y todos existen en `Protocol::k` |
| `portCapabilities_data` | puerto presente; ausente; sin manifiesto; JSON roto; JSON que no es un objeto; más de 64 KiB; dos veces el mismo puerto (vale el primero) |
| `validateAcceptsWhat130Does` | cada modo de longitud y de modificador, la firma, los 30 protocolos, «goto first» y una trama de 46 bytes, sin avisos |
| `validateFlags_data` | modo de longitud, modificador, firma y protocolo que el manifiesto no tiene; 16388 vale y 16389 no; 5 vale y 4 no; el máximo de un modo variable; un stream desactivado (lo no soportado sí, el rango no). Con `code` y `field` exactos, y `reason` y `recommendation` no vacíos |
| `issuesAreBounded` | 1000 streams no soportados dan 100 |
| `lifecycle_data` | las 64 parejas de estados: solo pasan las de la tabla del ADR, y las demás no cambian ni el estado ni la causa |
| **`tst_rpctoken`** `rpcFeatures` | filas nuevas: bit 1 → 2, bits 0 y 1 → 3. Cambian dos: `0xFFFF` → 3, y «only reserved bits» pasa a ofrecer `0xFC` |
| **`tst_pbrpcchannel`** | un drone que solo concede el bit 1 deja el marco en v1 |
| **`tst_myservice`** | `getCapabilitiesSkipsInvalidPorts`, con las filas de OST-401b: manifiestos de los puertos 0 y 1, que `fromJson()` acepta y que no ponen pegas a lo que hace 1.3.0 |
| **`tst_compatfixtures`** | 29 métodos; ningún fixture anterior cambia |
| **`tst_cli`** | `portsIncludesManifest`; `portsOnLegacyDroneUsesLegacyManifest`, con un `FakeDrone` que no concede el bit y que falla el test si recibe `getCapabilities`; `portsWarnsAboutBadManifest` |

- **Fixtures nuevos:** genera todos en una carpeta aparte (`OST_COMPAT_WRITE_FIXTURES=1` y `OST_COMPAT_WRITE_DIR=out/ost402/fixtures`), comprueba con `sha256sum` que los que ya existen son idénticos, y copia solo los dos nuevos.
- **Windows y Linux:** las cinco configuraciones.

## Criterios de aceptación
- [x] Los tests nuevos se vieron fallar antes de implementar y pasan después
- [x] 49 de 49 tests en las cinco configuraciones, sin avisos nuevos del compilador ni informes de ASan o UBSan
- [x] `git status` solo muestra como nuevos los dos fixtures de `getCapabilities`; los demás no cambian
- [x] No se modificó ningún archivo fuera del alcance
- [x] Comandos de test exactos y resultados reales en el informe

### Comandos
Las dos tandas a la vez, en segundo plano, y ctest sin `-j`:
```
CMAKE_BUILD_PARALLEL_LEVEL=6 powershell.exe -NoProfile -ExecutionPolicy Bypass -File out/ost400/verify-win.ps1 > out/ost402/windows.log 2>&1
MSYS_NO_PATHCONV=1 wsl.exe -e env CMAKE_BUILD_PARALLEL_LEVEL=6 bash <worktree en /mnt/d>/out/ost400/verify-linux.sh > out/ost402/linux.log 2>&1
```
Lee los resultados en el log, no en el código de salida.

## Riesgos y rollback
- **Un par 1.3.0 nota el cambio.** Lo cubren `tst_compatfixtures`, `tst_rpctoken` y el `FakeDrone` sin el bit.
- **El bit 1 altera el marco v2.** Lo cubre `tst_pbrpcchannel`.
- **La GUI pierde el orden de las llamadas al conectar.** `getCapabilities` va antes de `getDeviceGroupIdList` y `getStreamIdList`, y no cambia su orden. No hay test automático de `PortGroup`: se comprueba con la GUI en el loopback en OST-403.
- **Rollback:** revertir el commit. Ningún archivo de usuario cambia de formato.

## Aprobaciones
- Revisión de Opus: hecha, PASS (`docs/ai/REVIEW_CHECKLIST.md`, `qt-cpp-review` y `ecc:security-review`). Añadió que drone responde cada puerto una sola vez, aunque la petición repita su id.
- Aprobación del usuario: aprobados el ADR-0005 y este brief («Aprobar los dos», 2026-12-22). No incluye push, PR ni la prueba en vivo de OST-403.
