# Brief de implementación — OST-303b: TLS opcional en el RPC, con la huella del certificado fijada

- **Plan:** `docs/superpowers/plans/2026-12-17-ostinato-next-fase-s3-protobuf-rpc.md`, tarea OST-303b; `docs/next/ADR-0004-rpc-v2.md`, decisión 7 y "Tests that OST-303a and OST-303b must bring" (aceptado en `882a0bf`).
- **Riesgo (§34.7):** alto. Añade cifrado y autenticación del servidor al RPC entre la GUI y drone, en el mismo puerto que los clientes en claro, y cambia lo que la GUI hace al conectar.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase-s3`, rama `worktree-next-fase-s3`, base `846c991`.

## Objetivo
drone acepta TLS en su puerto RPC cuando `drone.ini` lo pide (`RpcServer/Tls = optional | required`), detectado por el primer byte de la conexión. La GUI usa TLS en los port groups que lo tienen activado ("Use TLS") y fija la huella SHA-256 del certificado de drone la primera vez, tras preguntar.
- Con una huella distinta, o con un drone sin TLS, no conecta, y nunca cae a texto en claro.
- Sin TLS configurado, drone y la GUI se comportan como hoy, byte a byte.
- ctest pasa entero en las 5 configuraciones, con un test nuevo (`tst_rpctls`): 45 de 45.

## Comportamiento actual (evidencia del scout y de Opus)
**No hay TLS en el código:** ni `QSslSocket`, ni `QSslConfiguration`, ni `QT_CONFIG(ssl)`. Tampoco hay ningún certificado ni clave en el repositorio.

**drone:**
- **`RpcServer`** (`rpc/rpcserver.h:35-57`, `rpcserver.cpp:63-100`) es un `QTcpServer`.
  - `incomingConnection(qintptr)` crea `new RpcConnection(socketDescriptor, service)` (`:66`), lo mueve a un `QThread` propio (`:65-89`) y cuenta las conexiones (`connections_`, `connectionCount()`).
  - La dirección llega por `registerService(service, address, port)` (`:40-61`), que escribe "Ready to send traffic! Listening on %s:%d" (`:56-58`).
- **`RpcConnection`** (`rpc/rpcconn.h:80`, `rpcconn.cpp:93-130`):
  - **El socket:** `QTcpSocket *clientSock`, creado en `start()` en el hilo de la conexión, con `setSocketDescriptor()` (`:97`), `setReadBufferSize()` (`:116`) y `PbQtOutputStream(QIODevice*)` (`:118-119`, `rpc/pbqtio.h:25`).
  - **La lectura:** `on_clientSock_dataAvail()` llama a `serveRequests()`, y esta a `serveOneRequest()` (`:334-373`), que espía la cabecera (`:384-392`). El primer byte no se mira.
  - **El freno a un cliente que no lee** compara `clientSock->bytesToWrite()` con `kMaxUnsentReplyBytes` (`:352-364`) y sigue con `bytesWritten` (`:124-125`, `:340`). Con un `QSslSocket` cifrando, `bytesToWrite()` cuenta solo lo que falta por cifrar: lo ya cifrado está en `encryptedBytesToWrite()` (documentación de Qt 6.12). Sin cambiarlo, un cliente TLS que no lee haría crecer la memoria de drone.
  - **Un ERROR:** `replyError(method, callId, text, disconnect)` (`rpcconn.h:60-61`, `rpcconn.cpp:532-554`) escribe un marco de tipo 4 (`PB_MSG_TYPE_ERROR`, `rpc/pbrpccommon.h:38`) con el texto, y con `disconnect` cierra con `disconnectFromHost()` (`:245-267`).
  - **El aviso del rechazo** va a stderr: "Client %s:%d refused at the version check: %s" (`:245-265`).
- **Ajustes** (`server/drone.cpp:55-136`, `server/settings.h:37-40`):
  - `RpcServer/Address` y `RpcServer/Token` se leen en `Drone::init()`;
  - un valor malo escribe en stderr ("Invalid listen address...", "RpcServer/Token %s") y devuelve false, y drone termina con el código 1 (`server/drone_main.cpp:135-139`);
  - `drone.ini` es el de junto al ejecutable si existe, o el del usuario (`drone_main.cpp:115-123`).
- **Los tests** arrancan un `RpcServer` en proceso, en 127.0.0.1:0 (`tests/tst_rpcserver.cpp:170-184`), con `VersionCheckService`, `PortIdsService` y los helpers de marcos (`:47-150`). Ningún test arranca `drone.exe`.

**GUI:**
- **El socket del canal:** `PbRpcChannel` tiene `QTcpSocket *mpSocket`, creado en el constructor (`rpc/pbrpcchannel.h:92`, `pbrpcchannel.cpp:60`).
  - `establish()` llama a `connectToHost()` (`:210-222`).
  - `on_mpSocket_connected` emite `connected()` (`:794-798`).
  - `PortGroup::on_rpcChannel_connected()` envía `checkVersion` con el token (`client/portgroup.cpp:192-219`, token en `:210-213`).
- **El token rechazado** (`portgroup.cpp:242-249`) hace `logError`, `reconnect = false` y `emit authenticationRequired(id)`. `PortGroupList` lo reenvía (`portgrouplist.cpp:109-110`), y `PortsWindow` lo pone en `TokenPromptQueue` (`portswindow.cpp:135-138`, en cola). `showTokenPrompt()` abre `TokenDialog` (`:727-761`).
  - La cola abre un solo diálogo a la vez (`client/tokenpromptqueue.h:23-49`).
  - `TokenDialog` se construye en código, sin `.ui` (`client/tokendialog.h:30-56`).
- **Errores del canal:** `on_rpcChannel_error` (`portgroup.cpp:360-388`); la reconexión espera de 2 a 60 s (`portgroup.h:63-64`, `portgroup.cpp:168-175`).
- **Ajustes por drone:** `client/rpctokenstore.h:31-61` tiene las funciones del grupo `RpcTokens` con la clave `<host>:<port>` (`rpcTokenSettingsKey`, concatenada).
- **Menú del port group:** las acciones `actionSet_Port_Group_Token` y `actionForget_Port_Group_Token` (`client/portswindow.ui:310-319`) se añaden en `portswindow.cpp:86-95`, y `updateTokenActions()` decide si se pueden usar (`:574-588`).
- **El drone local** (`client/mainwindow.cpp:109-120`) se arranca con `-a 127.0.0.1` y el token automático, y `PortGroup` no lo trata aparte.

**Distribución:** windeployqt solo se salta el tipo de plugin `generic` (`CMakeLists.txt:97-106`), así que `bin/tls/` entra, como dice `docs/next/DEPENDENCIES.md:15`. `dist-test.ps1` no lo comprueba.

**Prototipo** (ADR-0004, "Evidence"): `QSslSocket` creado desde el descriptor, `peek()` de un byte y `startServerEncryption()`. En el cliente, la huella se compara en `sslErrors()` y en `encrypted()`. Funciona con schannel y con OpenSSL, con una clave RSA en PKCS#12.

## Comportamiento deseado

### Funciones comunes (`rpc/rpctls.{h,cpp}`, nuevo, en la biblioteca `pbrpc`)
```cpp
enum class RpcTlsMode { Off, Optional, Required };

// "off", "optional" o "required", sin distinguir mayúsculas; vacío u omitido es Off
bool rpcTlsModeFromSetting(const QVariant &value, RpcTlsMode *mode, QString *problem);

// PKCS#12 sin contraseña, con el certificado y su clave RSA de 2048 bits o más.
// Rellena el certificado local, la clave y el protocolo TlsV1_2OrLater
bool loadRpcTlsCertificate(const QString &path, QSslConfiguration *config, QString *problem);

// SHA-256 en hexadecimal en mayúsculas, separado por ':', como
// "openssl x509 -noout -fingerprint -sha256"
QByteArray rpcCertificateFingerprint(const QSslCertificate &certificate);

inline constexpr char kRpcTlsRequiredError[] = "TLS required by this drone";
inline constexpr int kRpcTlsHandshakeTimeoutMs = 10000;
```

`loadRpcTlsCertificate()` devuelve false, y escribe el motivo en inglés, cuando:
- no hay backend de TLS (`!QSslSocket::supportsSsl()`);
- el archivo no existe o no se puede leer;
- no es un PKCS#12 sin contraseña con certificado y clave;
- la clave no es RSA, o tiene menos de 2048 bits.

### drone
- **Ajustes** (`server/settings.h`: `kRpcServerTls = "RpcServer/Tls"`, `kRpcServerTlsCertificate = "RpcServer/TlsCertificate"`). Se leen en `Drone::init()`, tras el token y antes de `registerService()`.
  - **Un `Tls` no válido** escribe "RpcServer/Tls <valor> is not valid: use off, optional or required" en stderr, y `init()` devuelve false.
  - **El certificado:** con `Tls` distinto de `off`, `TlsCertificate` es obligatorio. Una ruta relativa se resuelve contra la carpeta del archivo de ajustes (`QFileInfo(appSettings->fileName()).absolutePath()`). Un fallo escribe "RpcServer/TlsCertificate <ruta>: <motivo>" en stderr, y `init()` devuelve false.
  - **Con TLS activo** escribe en stderr "TLS <optional|required>: certificate SHA-256 fingerprint <huella>". El usuario la compara con la que muestra la GUI la primera vez.
- **`RpcServer`:**
  - `void setTls(RpcTlsMode mode, const QSslConfiguration &config)`, que se llama antes de `registerService()`;
  - `void setTlsHandshakeTimeout(int ms)`, solo para los tests (por defecto `kRpcTlsHandshakeTimeoutMs`).

  Pasa los tres valores a cada `RpcConnection` en su constructor. `QSslConfiguration` es un valor compartido implícitamente y se copia entre hilos sin problema.
- **`RpcConnection`:**
  - **El socket:** `clientSock` pasa a ser `QSslSocket *`, creado como hoy en `start()`.
  - **Con `Off`:** no se mira ningún byte, y todo sigue como hoy. Un cliente TLS recibe el error de tipo de mensaje desconocido de hoy.
  - **Con `Optional` o `Required`,** en la primera lectura con al menos un byte, se hace `peek()` de ese byte:
    - `0x16`: `setSslConfiguration()`, `startServerEncryption()` y un temporizador de un solo disparo con el plazo del handshake. Si vence antes de `encrypted()`, se aborta la conexión.
    - Otro byte con `Optional`: en claro, como hoy.
    - Otro byte con `Required`: la primera petición, con su cabecera leída como hoy, recibe un ERROR v1 con su método y el texto `kRpcTlsRequiredError`, y la conexión se cierra (`replyError(..., true)`). En stderr: "Client %s:%d refused: TLS required by this drone".
  - **Un handshake fallido** (`sslErrors` del servidor, o `errorOccurred` antes de `encrypted()`) cierra la conexión y lo escribe en stderr, con los registros por conexión de hoy.
  - **El freno a un cliente que no lee** cuenta `bytesToWrite() + encryptedBytesToWrite()`, y sigue también con `encryptedBytesWritten`.

### GUI
- **`PbRpcChannel`:**
  - `mpSocket` pasa a ser `QSslSocket *`.
  - `void setTls(bool on, const QByteArray &pinnedFingerprint)`, que se aplica en el siguiente `establish()`:
    - con TLS, `connectToHostEncrypted()` y protocolo `TlsV1_2OrLater`;
    - sin TLS, `connectToHost()` como hoy.
  - **La huella** se comprueba en `sslErrors()` y otra vez en `encrypted()`, de forma idempotente (schannel emite `sslErrors()` dos veces por handshake):
    - si coincide con la fijada, `ignoreSslErrors(errors)`;
    - si no hay huella fijada, `abort()` y la señal `tlsCertificateUnknown(QByteArray fingerprint)`;
    - si es otra, `abort()` y la señal `tlsCertificateMismatch(QByteArray pinned, QByteArray presented)`.
  - **Las dos señales** se emiten diferidas, con una invocación en cola, nunca dentro de `sslErrors()`, y como mucho una vez por intento de conexión.
  - **Con TLS, `connected()` se emite tras `encrypted()`:** `checkVersion`, y con él el token, nunca sale antes del cifrado.
  - **El canal nunca reintenta en claro.**
- **Ajustes de la GUI** (`client/rpctlsstore.h`, nuevo, solo cabecera, como `rpctokenstore.h`):
  - grupos `RpcTls` (bool) y `RpcCertificates` (la huella), con la clave `<host>:<port>` construida como `rpcTokenSettingsKey`;
  - funciones `storedUseRpcTls`, `storeUseRpcTls` (false quita la clave), `pinnedRpcCertificate`, `pinRpcCertificate` y `forgetRpcCertificate`;
  - nunca se guardan en la `.ossn`.
- **`PortGroup`:**
  - `bool useTls() const` y `void setUseTls(bool)`, leídos y escritos con el store y `appSettings`;
  - `connectToHost()` llama a `rpcChannel->setTls(useTls(), pinnedRpcCertificate(...))` antes de `establish()`;
  - **certificado desconocido:** `logWarn`, `reconnect = false`, guarda la huella presentada (`pendingCertificate()`) y emite `certificateTrustRequired(id)`. `PortGroupList` la reenvía igual que `authenticationRequired`;
  - **otra huella:** `logError("The drone's certificate does not match the one trusted for this port group: trusted <A>, presented <B>. If it changed on purpose, use Forget Certificate")` y `reconnect = false`;
  - **ERROR `kRpcTlsRequiredError`** en `processVersionCompatibility`: `logError("Drone requires TLS: turn on Use TLS for this port group")` y `reconnect = false`;
  - **un error de socket antes de `encrypted()` con TLS:** `logError("TLS connection to drone failed: <texto>. Is TLS on in its drone.ini?")`. La reconexión con espera sigue como hoy, siempre con TLS.
- **`PortsWindow`** y `portswindow.ui`:
  - **Acciones nuevas,** tras las del token en el menú del port group:
    - `actionUse_TLS`, "Use TLS", que se puede marcar;
    - `actionForget_Certificate`, "Forget Certificate".
  - **Cuándo se pueden usar:** se deciden donde `updateTokenActions()`. "Use TLS" se puede usar con un port group seleccionado, y aparece marcada si `useTls()`. "Forget Certificate", solo si hay una huella fijada.
  - **Cambiar "Use TLS"** vale desde la siguiente conexión, como el token: no reconecta. Lo registra en el log: "TLS on: the port group uses it from its next connection" (o "off").
  - **"Forget Certificate"** quita la huella y lo registra en el log.
  - **Una sola cola para los dos diálogos:** `certificateTrustRequired` entra en la misma `TokenPromptQueue`, sin cambiar su API. `showTokenPrompt()` abre `CertTrustDialog` si el port group tiene `pendingCertificate()`, y si no, `TokenDialog` como hoy. Nunca hay dos diálogos a la vez.
- **`CertTrustDialog`** (`client/certtrustdialog.{h,cpp}`, nuevo, construido en código como `TokenDialog`, sin `.ui`):
  - título "Trust Drone Certificate";
  - texto: "The drone at <host>:<port> presents a certificate this computer has not trusted yet. Compare its SHA-256 fingerprint with the one drone prints when it starts:";
  - la huella, en una etiqueta de letra monoespaciada que se puede seleccionar con el ratón y el teclado;
  - botones "Trust and Connect" (`AcceptRole`) y "Cancel" (`RejectRole`). **Cancel es el botón por defecto:** Enter no confía.
  - **Al aceptar,** `pinRpcCertificate()` y `connectToHost()`. Al cancelar, el log dice "Certificate not trusted: the port group stays disconnected". El port group puede haberse borrado mientras el diálogo estaba abierto: se comprueba como en `showTokenPrompt()`.
- **El drone local** sigue en claro por defecto, porque "Use TLS" empieza desmarcado. Nada lo trata aparte.

## Alcance permitido
- `rpc/rpctls.{h,cpp}` (nuevos), `rpc/CMakeLists.txt`, `rpc/rpcserver.{h,cpp}`, `rpc/rpcconn.{h,cpp}` y `rpc/pbrpcchannel.{h,cpp}`.
- `server/drone.cpp` y `server/settings.h`.
- `client/rpctlsstore.h`, `client/certtrustdialog.{h,cpp}` (nuevos), `client/portgroup.{h,cpp}`, `client/portgrouplist.{h,cpp}` (el reenvío de la señal), `client/portswindow.{h,cpp,ui}` y `client/CMakeLists.txt`.
- **Tests:**
  - `tests/tst_rpctls.cpp` (nuevo) y `tests/tst_tokenprompt.cpp`;
  - `tests/CMakeLists.txt`;
  - los helpers de `tst_rpcserver.cpp`, si hace falta compartirlos: a un `tests/rpcservertest.h`, sin cambiar las aserciones de `tst_rpcserver`;
  - `tests/tls/` (nuevo): `test-rsa.p12` (RSA 2048, CN `ostinato-test`, SAN `localhost` y `127.0.0.1`, 10 años, sin contraseña), `test-rsa1024.p12` y `test-ec.p12` (para los rechazos), y un `README.md` que dice "test only, the private keys are public", da las órdenes con las que se crearon y la huella de `test-rsa.p12`.

  Los tres archivos se crean con el `openssl` de Git para Windows (`C:\Program Files\Git\usr\bin\openssl.exe`), sin descargas.
- `.gitattributes` (`*.p12 binary`) y `.claude/skills/ostinato-build-windows/scripts/dist-test.ps1`.
- **Documentos:** `README.md`, `CLAUDE.md`, `docs/next/SECURITY_MODEL.md`, `docs/next/DEPENDENCIES.md` y `docs/next/ADR-0004-rpc-v2.md` (las aclaraciones de abajo).

## Fuera de alcance
- El marco del RPC, la negociación v2, los plazos y el `done` de OST-303a, salvo lo que diga este brief.
- Las sesiones (`.ossn`), los archivos de streams y los `.proto`: no cambian.
- Certificados de cliente (TLS mutuo), validación por una CA, rotación de certificados desde la GUI, y TLS en python-ostinato.
- El almacén de claves del sistema, los límites de conexiones y la pausa tras un token erróneo (Fase 4).
- Los cambios locales del diálogo About de `main`.

## Interfaces y compatibilidad
- **C++/Qt:** las firmas de arriba. `PbRpcChannel::setTls()` y sus dos señales son la única API nueva del canal, y `RpcServer::setTls()` y `setTlsHandshakeTimeout()` las del servidor.
- **Protobuf:** sin cambios.
- **Sesiones y PCAP:** sin cambios. `tst_compatfixtures` pasa sin tocar `tests/compat/`.
- **Windows:** el backend schannel, que viene con Qt (`bin/tls/qschannelbackend.dll`). No hace falta ninguna DLL de OpenSSL ni se distribuye.
- **Linux:** el backend OpenSSL de Qt carga el `libssl.so.3` del sistema, que Ubuntu 24.04 trae instalado. No cambia ningún paquete de la CI. Si `supportsSsl()` es false, los tests de TLS fallan, no se saltan.
- **Compatibilidad hacia atrás:**

  | Cliente | drone | Resultado |
  |---|---|---|
  | GUI 1.3.0 o python-ostinato | `Tls` `off` u `optional` | como hoy, en claro |
  | GUI 1.3.0 o python-ostinato | `Tls` `required` | ERROR "TLS required by this drone" y conexión cerrada |
  | esta GUI | cualquiera, "Use TLS" desmarcado | como hoy |
  | esta GUI, "Use TLS" marcado | drone 1.3.0 o `Tls=off` | falla el TLS y la GUI lo dice; nunca en claro |

## Dependencias y licencia
- **Ninguna nueva.** En Windows, schannel es del sistema y su plugin de Qt ya se distribuye. En Linux, OpenSSL 3 (Apache-2.0) es la biblioteca del sistema que carga Qt; `DEPENDENCIES.md` lo anota.
- **Los certificados de test** se crean en local con el `openssl` de Git, que ya está instalado: no hay descargas.
- **Aprobación:** la del brief.

## Tests
Test primero: cada uno se escribe, se ve fallar contra `846c991` (o no compilar, si usa la API nueva) y luego pasa.

**`tst_rpctls`** (nuevo: `INCLUDES rpc server`, `LIBS pbrpc ostproto Qt6::Network`). Usa un `RpcServer` en 127.0.0.1:0 con `VersionCheckService` y `PortIdsService`, y como cliente `PbRpcChannel` o un `QSslSocket` o `QTcpSocket` crudo.
- **Ajustes:**
  - `tlsModeFromSetting_data/tlsModeFromSetting`: `off`, `optional`, `required`, `OPTIONAL`, vacío y omitido valen; `on`, `yes` y `1` dan un motivo;
  - `loadCertificate_data/loadCertificate`:
    - `test-rsa.p12` vale, con una clave RSA de 2048 bits y el protocolo `TlsV1_2OrLater`;
    - fallan, cada uno con su motivo: un archivo que no existe, un archivo de texto, `test-rsa1024.p12` y `test-ec.p12`;
  - `fingerprintMatchesOpenssl`: `rpcCertificateFingerprint()` del certificado de test es la huella de `tests/tls/README.md`.
- **De extremo a extremo:**
  - `tlsHandshakeAndCall_data/tlsHandshakeAndCall` (`optional` y `required`): un canal con TLS y la huella correcta emite `connected()` después del cifrado, y `checkVersion` y `getPortIdList` terminan bien. En el servidor, la conexión está cifrada con TLS 1.2 o posterior.
  - `plainClientOnOptionalWorks` y `plainClientOnOffUnchanged`.
  - `plainClientOnRequiredGetsError`: un `checkVersion` v1 en claro recibe un marco ERROR (tipo 4, método 15) con "TLS required by this drone", y el servidor cierra. Con `PbRpcChannel`, su `done` da `Failed()` con ese texto.
  - `pinnedFingerprintMismatchFails`: con una huella cambiada, `tlsCertificateMismatch(fijada, presentada)` se emite una vez, `connected()` nunca, y el servicio no recibe ninguna petición.
  - `firstUseReportsFingerprint`: sin huella, `tlsCertificateUnknown(huella)` se emite una vez, con la de `rpcCertificateFingerprint()`; `connected()` nunca, y ninguna petición.
  - `noSilentDowngrade_data/noSilentDowngrade`: un canal con TLS contra un drone `off`, y contra un `QTcpServer` que lo registra todo:
    - la conexión falla con un error;
    - lo único que llega es un handshake, cuyo primer byte es `0x16`, nunca un marco en claro;
    - en 2 s no hay otra conexión.
  - `signalsAreDeferred`: `tlsCertificateUnknown` no se ha emitido aún cuando el slot de `sslErrors()` vuelve.
  - `handshakeStallCloses`: con `setTlsHandshakeTimeout(300)`, un cliente que envía solo el byte `0x16` ve cerrarse la conexión antes de 1 s, y `connectionCount()` vuelve a 0.
  - `tokenOverTlsIsNotInClear`: un proxy `QTcpServer` entre el canal (TLS, huella correcta) y el servidor (`required`, con un token). El `checkVersion` con el token termina bien, y los bytes del proxy en los dos sentidos no contienen el token.
  - `slowReaderStopsBeingServedOverTls`: como `slowReaderStopsBeingServed`, por TLS. 2000 peticiones v2 que el cliente no lee dejan el servicio por debajo de 1000 llamadas tras 2 s.

**`tst_tokenprompt`** (offscreen):
- `certTrustDialogShowsFingerprint`:
  - el texto lleva `<host>:<port>` y la huella;
  - la etiqueta de la huella se puede seleccionar;
  - el botón por defecto es el de `RejectRole`;
  - "Trust and Connect" da `Accepted`.
- `tlsStoreRoundTrip`:
  - las claves son `RpcTls/<host>:<port>` y `RpcCertificates/<host>:<port>`;
  - `storeUseRpcTls(false)` quita la clave;
  - `forgetRpcCertificate()` quita la huella y no toca el token.

**GUI, sin test unitario de `PortGroup`** (necesitaría un drone falso completo). Lo cubren:
- la revisión de Opus;
- y la prueba en la app real (paso 5 del plan, Opus, con tu aprobación aparte):
  - drone a mano en 127.0.0.1:7879 con `Tls=required` y el certificado de test;
  - la GUI pide confiar en la huella, que coincide con la que imprime drone;
  - tras confiar, conecta y aplica una sesión, sin pulsar Start;
  - Cancel deja el port group desconectado, con su línea en el log;
  - "Use TLS" desmarcado da la pista del ERROR;
  - con otro certificado, el error de la huella, con las dos huellas;
  - "Forget Certificate" vuelve a preguntar.

**`dist-test.ps1`:**
- `bin/tls/qschannelbackend.dll` está en la distribución;
- `bin\drone.exe` de la copia, con un `drone.ini` de `Tls=required` y `test-rsa.p12`, escribe la línea de la huella y escucha;
- con `TlsCertificate` apuntando a un archivo que no existe, termina con el código 1 y el motivo.

**Comandos:**
- ctest completo en `msvc-release`, `msvc-debug`, `linux-release`, `linux-clang-release` y `linux-asan` (45 de 45), con los builds de Windows por `--preset`;
- `tst_rpctls` y `tst_tokenprompt` con sus totales de Qt Test en el informe;
- `linux-asan` sin informes de ASan ni de UBSan.

## Documentos
- **`README.md`,** sección "Use", un punto "TLS (optional)":
  - las claves de `drone.ini`;
  - cómo crear `drone.p12` con `openssl`: RSA 2048, PKCS#12 y `-passout pass:`;
  - cómo ver la huella: `openssl x509 -noout -fingerprint -sha256`, la misma que imprime drone y muestra la GUI;
  - "Use TLS" y "Forget Certificate".
- **`CLAUDE.md`:**
  - en el párrafo "RPC v2", el TLS: el primer byte, `connected()` tras `encrypted()`, la huella y la cola de diálogos;
  - en "Gotchas", que schannel solo carga PKCS#12 con clave RSA, y que con TLS el freno de escritura cuenta `encryptedBytesToWrite()`.
- **`docs/next/SECURITY_MODEL.md`:** la fila "TLS" pasa a implementado, con su referencia de código al día (la de hoy, `pbrpcchannel.cpp:44`, ya no apunta al socket).
- **`docs/next/DEPENDENCIES.md`:** OpenSSL 3 del sistema en Linux, cargado por Qt.
- **`docs/next/ADR-0004-rpc-v2.md`,** decisión 7: aclaraciones que Opus revisa y tú apruebas con este brief:
  - el formato de la huella, el de `openssl`;
  - la ruta relativa de `TlsCertificate`, resuelta contra la carpeta de `drone.ini`;
  - la clave RSA de 2048 bits o más, comprobada al arrancar;
  - el plazo del handshake, que solo cambian los tests;
  - el freno de escritura con los bytes cifrados;
  - la misma cola para el token y el certificado;
  - y el certificado de test: tres archivos en `tests/tls/`.

## Criterios de aceptación
- [ ] Los tests nuevos, vistos fallar antes y pasar después, con sus totales en el informe.
- [ ] ctest al 100 % en las 5 configuraciones, y `linux-asan` sin informes.
- [ ] Sin TLS configurado, nada cambia: `tst_rpcserver`, `tst_pbrpcchannel` y `tst_compatfixtures` pasan sin cambiar sus aserciones.
- [ ] Ningún camino cae a texto en claro con "Use TLS" marcado (`noSilentDowngrade`), y el token nunca viaja en claro por TLS (`tokenOverTlsIsNotInClear`).
- [ ] Las señales de la huella se emiten diferidas y una sola vez; los diálogos, de uno en uno.
- [ ] `dist-test.ps1` comprueba `bin/tls/` y el arranque de drone con TLS.
- [ ] Sin avisos nuevos de compilación.
- [ ] Ningún archivo fuera del alcance; ningún dato personal ni ruta personal en los archivos nuevos.
- [ ] Comandos exactos y resultados reales en el informe.

## Riesgos y rollback
- **schannel en un hilo de trabajo de drone, en modo servidor:** el prototipo lo probó en el hilo principal. Si falla en el `QThread` de la conexión, BLOCKED con el error exacto: es una decisión de diseño.
- **Un fallo de cifrado que deje pasar texto en claro** es el riesgo de seguridad: lo cubren `noSilentDowngrade`, `tokenOverTlsIsNotInClear` y la revisión de Opus con `ecc:security-review`.
- **La clave privada del certificado de test es pública:** solo la usan los tests y `dist-test.ps1`, y su README lo dice. Un escáner de claves podría marcarla, aunque un PKCS#12 no coincide con los patrones PEM.
- **Linux sin backend OpenSSL:** los tests de TLS fallan y lo muestran. No se saltan.
- **Rollback:** revertir el commit. drone sin `RpcServer/Tls` y la GUI con "Use TLS" desmarcado ya se comportan como en `846c991`, así que los ajustes guardados no rompen nada.

## Aprobaciones
- Revisión de Opus: aprobada.
- Aprobación del usuario: aprobada ("Sí, apruebo", 2026-12-17), con las aclaraciones al ADR-0004. La prueba en la app real se pide aparte, antes de hacerla.
