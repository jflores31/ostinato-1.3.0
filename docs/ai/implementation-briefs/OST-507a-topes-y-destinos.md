# Brief de implementación — OST-507a: topes de tasa y duración, y destinos permitidos, en drone

- **Plan:** `docs/superpowers/plans/2026-12-24-ostinato-next-fase4-api-seguridad-protocolos-gui.md`, tarea OST-507a (SEC-001, SEC-002); [ADR-0006](../../next/ADR-0006-controller.md), decisión 8
- **Riesgo (§34.7):** alto — decide qué tráfico sale de drone, y un hueco aquí es un límite que no limita
- **Worktree:** `.claude/worktrees/next-fase4-dd22ba`, rama `JeshuF/next-fase4-dd22ba`, base: `7dbb698`

## Objetivo
1. Quien administra drone puede poner en `drone.ini` un tope de tasa, uno de duración y una lista de destinos. Ningún cliente los cambia ni se los salta.
2. Un ajuste de seguridad que no se entiende impide arrancar: nunca se queda sin límite en silencio.
3. Sin esas claves, drone envía lo mismo que hoy, salvo los dos fallos del punto 5, que se corrigen.

## Comportamiento actual (evidencia)
- No hay topes: `server/settings.h` no tiene ninguna clave `Safety/`. En `drone.ini`, solo la dirección, el token y el TLS impiden arrancar si están mal (`server/drone.cpp`, `init()`); `RateAccuracy`, `PacketList/MaxMemory` y los motores avisan y siguen.
- Todo lo que envía un puerto pcap pasa por `AbstractPort::updatePacketList()`, que llama a `appendToPacketList()` en dos sitios (`server/abstractport.cpp:435` y `:764`). La construyen dos caminos: la llamada `build` (`server/myservice.cpp`) y `PcapBackend::prepare()`, este solo si el puerto está sucio. Un tope puesto solo en `prepare()` y detrás de `isDirty()` no vería lo que construyó `build`.
- Una lista que falla se vacía y deja el puerto sucio (`FrameValueAttrib::kPacketListErrors`): el siguiente arranque la vuelve a construir y vuelve a fallar.
- Los motores externos no pasan por ahí (`EnginePort::appendToPacketList()` devuelve `false`). Los dos aceptan solo longitud fija (`lengthModes = {"fixed"}`).
- Al enviar, drone solo cambia la cola de firma y el checksum L4 (`server/txpacket.h`): el destino IP no cambia después de construir.
- `Drone` ya tiene un `QTimer` de 1 s, el de las reservas, y `MyService::stopBroken()` ya sabe parar varios puertos a la vez.
- **Fallo encontrado (Windows):** en modo secuencial, `nsec` es `long` (32 bits en Windows) y se le suma una espera de 64 bits (`server/abstractport.cpp:442-462`); `loopNextPacketSet(x, n, 0, loopDelay)` (`:392`, `:427`) recorta igual. Con más de 2,147 s entre paquetes (menos de 0,466 paquetes/s) la espera sale mal. Comprobado con el compilador: 0,4 paquetes/s da −1 794 967 296 ns, y 0,2328 da 0 ns, o sea, sin espera. Es una forma de saltarse un tope de tasa.
- **Fallo encontrado (todas las plataformas):** con ráfagas de 1 paquete y varias tramas distintas, el primer paquete de cada juego sale sin espera, por el `(j > 0)` de `server/abstractport.cpp:442`. Con 2 tramas distintas sale el doble de lo pedido; con 3, 1,5 veces; con 10, 1,11.
- **Las esperas se recortan a microsegundos** (`nsec/1000` en `PcapTxThread::appendToPacketList()`, `usecFromSecNsec()` en `loopNextPacketSet()`), y eso solo acelera. En ráfagas de 1, con una trama, el juego es de un paquete: 150 000 por segundo dan 166 667; 526 000 dan 1 000 000; por encima de 1 000 000 no queda espera. En paquetes, el juego mínimo (16 en Linux, 256 en Windows) lo deja en un 7,5 % a 1,488 Mpps.
- **Nadie mira `QSettings::status()`.** Probado con Qt 6.12.1 en Windows y Linux: `MaxRate 100`, sin el `=`, da `FormatError` y la clave no está; hoy drone arranca igual, y lo mismo le pasa a `RpcServer/Token`. En Linux, `[safety]` es otro grupo, sin ningún error; en Windows se lee como `[Safety]`.

## Comportamiento deseado

### 1. La política (`server/safetypolicy.{h,cpp}`)
Sin estado, sin puertos y sin pcap.
```cpp
struct SafetyPolicy {
    double maxBitsPerSec = 0, maxPacketsPerSec = 0;     // 0: no limit; bits on the line (L1), per port
    int maxTransmitSeconds = 0;                         // 0: no limit
    QList<std::pair<QHostAddress, int>> targets;        // empty: any
    bool allowNonIp = false;                            // only read when targets is not empty
    // Nothing, and why in *error, if a key of Safety/ is not understood
    static std::optional<SafetyPolicy> fromSettings(const QSettings &settings, QString *error);
    // Empty if the rate is allowed. 'packets' of 'wireBytes' in all, in 'seconds'
    QString rateProblem(double packets, double wireBytes, double seconds) const;
};
enum class TargetCheck { Allowed, Refused, NotIp, Truncated };
TargetCheck checkTarget(const SafetyPolicy &, const uchar *frame, int length, QString *target);
```

| Clave | Valor | Mal puesto |
|---|---|---|
| `Safety/MaxRate` | Mbit/s, mayor o igual que 0; 0 es sin tope | texto, negativo, `inf`, `nan`, `100,5` (con coma llega como lista) |
| `Safety/MaxPacketRate` | paquetes/s, lo mismo | lo mismo |
| `Safety/MaxDuration` | segundos enteros, lo mismo | decimales, negativo, fuera de `int` |
| `Safety/AllowedTargets` | `10.0.0.0/8, 2001:db8::/32`, con o sin comillas | un elemento que `QHostAddress::parseSubnet()` no entiende; una IPv4 sin sus cuatro números (`10` se leería como `10.0.0.0/8`); la clave presente y vacía |
| `Safety/AllowNonIp` | `true`, `false`, `1` o `0` | cualquier otro texto: `QVariant("no").toBool()` es `true` |

- **Una clave desconocida del grupo `Safety/` también impide arrancar** (`Safety/MaxRtae`): sería un tope que nadie aplica. El grupo se busca sin distinguir mayúsculas y la clave tiene que ser exacta, así que `[safety]` se rechaza en las dos plataformas.
- **Un `drone.ini` que Qt no lee bien impide arrancar,** tenga o no claves `Safety/`: lo primero de `Drone::init()` es mirar `appSettings->status()`, y el error nombra el archivo. Un archivo que no existe no es un error. Cambia lo de hoy: un `drone.ini` con una línea rota deja de arrancar. A cambio, ni un tope ni el token se pierden en silencio.
- `Drone::init()` la lee antes de escuchar, escribe el error en stderr como los demás (`Safety/MaxRate ...`) y, si hay algún límite, una línea que los resume.
- `MyService::setSafetyPolicy()` se la da a cada puerto (`AbstractPort::setSafetyPolicy()`, por valor). No cambia mientras drone vive.

### 2. La tasa
**Se mide lo que se va a enviar, no lo que dice la configuración**, dentro de `updatePacketList()`. Es un cambio sobre el plan, que la calculaba antes con la longitud media: un stream de longitud decreciente con un solo paquete por vuelta manda siempre la trama más larga, y con la media pasaría con el doble del tope.
- **Secuencial:** por stream, al acabar sus tramas: todos sus paquetes y sus bytes (`n` veces el juego `x`, más `y`) entre lo que duran. Basta un stream por encima. No hay otra comprobación con la tasa pedida: serían dos cuentas distintas.
- **Interleaved:** del puerto entero, con los paquetes, los bytes y la vuelta que ya cuenta el recorrido previo. Es lo que el horario da de verdad, que puede ser más que lo pedido; en ese caso el texto lo dice y nombra las tasas exactas.
- **La duración es la que esperará el hilo de envío, ya recortada a microsegundos:** del primer paquete de cada juego al último, más la espera de después. Una sola función para los dos modos.
- **Margen del 1 %:** el recorte haría que un stream que pide justo el tope lo pasara por milésimas. `SAFETY.md` lo dice.
- **Velocidad máxima:** un stream sin duración (tasa 0, negativa, no finita, o tan alta que no queda espera), rechazado si hay tope de bits o de paquetes, en cualquier stream activado.
- Los bytes en la línea de una trama son `max(longitud + FCS, 64) + Packet::kEthOverhead`.
- **Motores externos:** `ScriptBackend::prepare()` usa la misma `rateProblem()` con la longitud fija y la tasa de cada stream: el más rápido en secuencial, la suma en Interleaved.
- Es una media: dentro de una ráfaga las tramas salen seguidas, y tras un parón del sistema drone recupera lo atrasado dentro de un juego de paquetes, no entre juegos, como hoy.

### 3. Los destinos
- Se miran **trama a trama justo antes de cada `appendToPacketList()`**, sobre los bytes que van a salir: ni un modificador ni un script lo esquivan. Sin lista, no se llama.
- **Qué se lee:** EtherType tras 0 a 4 etiquetas VLAN (`parseEthVlanTags()` de `server/emulparse.h`, con 0x8100, 0x88a8, 0x9100 y 0x9200). IPv4 e IPv6, el destino de la cabecera **exterior**. ARP, la dirección preguntada. LLC/SNAP con OUI 0, como su EtherType interior. Todo lo demás es `NotIp`.
- **`Truncated`, que se rechaza siempre, también con `AllowNonIp`:** una cabecera que no cabe en la trama, más de 4 etiquetas, un ARP que no es de IPv4 sobre Ethernet, o una versión de IP que no coincide con el EtherType.
- `NotIp` pasa solo con `AllowNonIp`. Multicast y broadcast hay que ponerlos en la lista.
- **Un puerto que no es Ethernet, con lista, no envía:** sus tramas no se pueden leer así, y en un túnel (`DLT_RAW`) los bytes del EtherType los elige el cliente. `virtual bool AbstractPort::framesAreEthernet() const`, `true` por defecto; `PcapPort` mira `pcap_datalink()`. El loopback de Npcap (`DLT_NULL`) cuenta como Ethernet: Ostinato le da tramas Ethernet, y nada sale del PC por él.
- **Un motor externo, con lista, no arranca:** drone no ve sus tramas.

### 4. La duración
- `MyService` guarda por puerto cuándo acaba el envío (en milisegundos, sobre el mismo reloj que las reservas), con el cerrojo de escritura y **solo donde `backend->start()` acaba de ir bien**: un `startTransmit` sobre un puerto que ya envía no alarga el plazo. El temporizador de 1 s que ya existe pasa a llamar a `MyService::everySecond()`: primero `expireLeases()`, después los puertos que se pasaron. Así el corte llega hasta 1 s tarde, y lo documenta.
- Mientras un motor arranca (`isStarting()`) el plazo vuelve a empezar: su arranque no cuenta.
- Parar: los pasos de `stopBroken()` sacados a una función que usan los dos (pedir a todos, esperar a cada uno). Con el cerrojo se vuelve a mirar el plazo: un envío nuevo no se corta con el del anterior.
- Una reserva no cambia: el puerto sigue siendo de su dueño, que puede volver a arrancar.
- **El cliente se entera:** `getStats` da en `tx_error` `stopped after 60 s, the limit of Safety/MaxDuration`, hasta el siguiente arranque. `ostinato-cli run` ya falla con `tx_error`; el código de su documento es `engine_failed`, y pasa a `transmit_stopped` cuando el puerto no es de un motor. El comentario del `.proto` dice los dos usos.
- No hay tope de paquetes aparte: lo da la tasa por la duración.

### 5. Los fallos de las esperas
- **Esperas largas:** `sec` y `nsec` pasan a `qint64` en `updatePacketListSequential()`, y las dos llamadas a `loopNextPacketSet()` reparten `loopDelay` en segundos y nanosegundos. Las firmas virtuales no cambian: ya llevan los dos.
- **Ráfagas de 1 paquete:** fuera el `(j > 0)`. Con ráfagas más largas la condición ya era falsa en `j == 0`, así que no cambia nada más.
- **Juegos de más de 1 MiB** (encontrado al programar la parte B, y confirmado leyendo el código): un juego que no cabe en una secuencia (`kMaxPacketSequenceBuffer`) pierde la espera de después. En `PcapTxThread::appendToPacketList()`, al pasar a la segunda secuencia, `usecDelay_ = diff` pisa la que guardó `loopNextPacketSet()`, y al cerrar el juego se copia ese valor. Ráfagas de 1000 tramas de 1500 bytes, una por segundo, salen seguidas. El tope las cuenta a 12 Mbit/s y las deja pasar, así que es otra forma de saltárselo. La espera del juego se guarda aparte y la recibe su última secuencia; las de en medio conservan la suya.
- **Esperas que no caben en 64 bits** (menos de 1e-9 paquetes/s): en secuencial, la espera se limita a `kMaxGapNs` (`server/packetlistcount.h`), como ya hace Interleaved.
- **Juegos con tramas vacías** (encontrado en la parte C): con más de 1 MiB, si alguna trama del juego sale vacía, este no llega a cerrarse, y su primera secuencia se repite sola y sin la espera. También se salta el tope. El número de secuencias del juego se apunta al añadir cada una, no al cerrarlo.
- **Parar no espera al hueco** (encontrado en la parte C): el hilo de envío dormía el hueco entero sin mirar si le habían pedido parar. El corte por duración corre en el hilo principal de drone, así que un stream de una trama por hora lo dejaba esperando una hora. Las esperas se hacen en trozos de 100 ms, y tras una parada no sale nada más.
- Todos valen para todos, con topes o sin ellos. El recorte a microsegundos no se arregla aquí: pide otra unidad en la cola de envío. Va a `FINDINGS-1.3.0.md`, y el tope lo cuenta como lo que es.

### 6. Lo que ve quien no pasa
- Dos marcas nuevas en `FrameValueAttrib`, `RateLimitError` y `TargetError`, dentro de `kPacketListErrors`: la lista queda vacía y el puerto, sucio.
- El puerto guarda el motivo con sus datos (`safetyProblem()`), y `packetListErrorText()` lo recibe en un tercer parámetro, vacío por defecto. Textos:
  - `stream 3 would send 150 Mbit/s, over the 100 Mbit/s of Safety/MaxRate in drone.ini`
  - `stream 3 is at top speed, and Safety/MaxRate in drone.ini sets a limit: give it a rate`
  - `the schedule of the port would send 1290 packets/s, over the 1200 of Safety/MaxPacketRate in drone.ini`
  - `stream 3 sends to 192.168.1.1, which is not in Safety/AllowedTargets of drone.ini`
  - `stream 3 sends a frame that is not IP (EtherType 0x88cc), and Safety/AllowNonIp of drone.ini is off`
  - `stream 3 sends a frame whose destination drone cannot read, and Safety/AllowedTargets in drone.ini sets a limit`
  - `the port is not Ethernet, so drone cannot read its destinations, and Safety/AllowedTargets in drone.ini sets a limit`
  - `drone cannot see the frames of this engine, and Safety/AllowedTargets in drone.ini sets a limit`
- Llegan como hoy, en `notes` con `kRpcError`, de `build` y de `startTransmit`. La GUI de la 1.3.0 y python-ostinato los ven igual.

## Alcance permitido
- Crear `server/safetypolicy.{h,cpp}`, `tests/tst_safetypolicy.cpp`.
- `server/{settings.h,drone.cpp,myservice.h,myservice.cpp,abstractport.h,abstractport.cpp,packetlistcount.h,pcaptxthread.h,pcaptxthread.cpp,timestamp.h,pcapport.h,pcapport.cpp,pcapbackend.h,pcapbackend.cpp,CMakeLists.txt}`, `server/engines/{scriptbackend.h,scriptbackend.cpp}`, `common/framevalueattrib.h`, `common/protocol.proto` (solo el comentario de `tx_error`), `cli/clicommands.cpp` (solo el código del punto 4).
- `tests/{CMakeLists.txt,benchport.h,tst_myservice.cpp,tst_pcapbackend.cpp,tst_trexstl.cpp,tst_moongen.cpp,tst_droneparams.cpp,tst_cli.cpp}`.
- Opus: `docs/next/{SAFETY,SECURITY_MODEL,ARCHITECTURE,FINDINGS-1.3.0}.md`, `CLAUDE.md`, el registro.

## Fuera de alcance
- Los topes de la API (4B), el registro (507b) y el límite de peticiones (507c).
- Anunciar los topes a los clientes en el manifiesto, o enseñarlos en la GUI.
- Las tasas de la GUI y la CLI: no cambian ni se recortan solas. drone rechaza, nunca baja la tasa por su cuenta.
- Lo que mandan los dispositivos emulados: respuestas de ARP, NDP y ping, y las preguntas de vecinos y pasarelas. Lo dice `SAFETY.md`.

## Interfaces y compatibilidad
- **Protobuf y RPC:** ningún campo nuevo. **Sesiones:** ninguna diferencia.
- **Windows y Linux:** el mismo código; el punto 5 solo cambia el resultado en Windows.
- **Hacia atrás:** sin claves `Safety/`, las listas de paquetes son las de hoy, salvo las de menos de 0,466 paquetes/s en Windows, las de ráfagas de 1 con varias tramas distintas y las de juegos de más de 1 MiB, que ahora esperan lo que deben. Un `drone.ini` con una línea que Qt no entiende ya no arranca.

## Dependencias y licencia
- Ninguna nueva. `Qt6::Network`, para `QHostAddress`, ya está en drone.

## Tests (primero, y en rojo)
- `tst_safetypolicy`:
  - `settings_data` (cada fila de la tabla del punto 1, buena y mala, leída de un `.ini` de verdad), `unknownKeyIsRefused` (también `[safety]`), `noKeysNoLimits`.
  - `target_data`: IPv4, IPv6, 1 y 4 VLAN, 5 VLAN, 0x9100, ARP dentro y fuera, VXLAN con destino interior prohibido y exterior permitido, multicast, broadcast, LLC, SNAP con IPv4, MPLS, IPv4 con versión 6, IPv4 mapeada en IPv6 frente a una red IPv4.
  - `cutHeaderIsNeverAllowed`: cada trama permitida, cortada en cada byte de sus cabeceras hasta la IP (o el ARP) incluida, se rechaza, con y sin `AllowNonIp`, y sin leer fuera (`linux-asan`); cortada más allá, sigue permitida.
  - `rateOverLimitRefused_data`: secuencial, ráfagas, Interleaved, velocidad máxima, justo en el tope (también con una espera que no es entera: 3 y 81 274 paquetes/s), longitud decreciente con un paquete, IMIX por debajo, stream desactivado, y ráfagas de 1 a 150 000, 526 000 y 1 488 095 por segundo con el tope entre lo pedido y lo que sale.
  - `modifierLeavingTheRangeRefused` (la dirección 257 se sale de un /24), `scriptFrameIsChecked`, `notEthernetWithTargetsRefused`.
  - `noPolicyChangesNothing`: las mismas llamadas a la lista, con los mismos tiempos y bytes, con la política vacía.
  - `slowStreamKeepsItsGap_data`: 0,4, 0,25, 0,2328 y 0,1 paquetes/s y ráfagas/s, en la espera del juego y entre paquetes. `BenchPort` guarda los tiempos que recibe.
  - `stopEndsALongGap`: parar en medio de un hueco de 30 s vuelve enseguida, y no sale nada más.
  - `bigSetKeepsItsDelay`: con el `PcapTxThread` de verdad, un juego de más de 1 MiB, secuencial e Interleaved.
  - `burstsOfOneKeepTheirRate_data`: ráfagas de 1 con 1, 2, 3 y 10 tramas distintas, y de 10 como control.
- `tst_myservice`: `buildDoesNotHideTheRefusal` (`build`, y después `startTransmit`: falla y no envía), `durationStopsContinuousStream`, `repeatedStartDoesNotExtendIt`, `durationSparesTheNextTransmit`, `durationLeavesTheLease`, `startingEngineIsNotCounted`, `cutTransmitTellsWhy` (`tx_error`, y se borra al arrancar).
- `tst_trexstl` y `tst_moongen`: `engineWithTargetsRefused`, `engineOverTheRateRefused`: el proceso no se lanza.
- `tst_droneparams`: `badSettingStopsTheStart_data`, como los de la dirección: un tope mal puesto, `[safety]`, una línea sin `=` (con y sin claves `Safety/`), y en Linux un archivo sin permiso de lectura. `missingFileStarts` como control.
- `tst_cli`: `cutTransmitIsAFailure`.
- `tst_txbench`: el coste de construir con lista de destinos, sin topes que cumplir. Es una medida, no un aprobado.

## Criterios de aceptación
- [ ] Los tests nuevos, vistos en rojo con su mensaje antes del arreglo
- [ ] `ctest` completo en `msvc-release`, `msvc-debug`, `linux-release`, `linux-clang-release` y `linux-asan`
- [ ] Fixtures de la 1.3.0 idénticos byte a byte
- [ ] Ningún archivo fuera del alcance, y `git diff --check` limpio
- [ ] `qt-cpp-review` y `ecc:security-review` de Opus

## Riesgos y rollback
- **Un hueco en la lectura de tramas:** por eso lo que no se entiende se rechaza, y cada cabecera se prueba cortada en cada byte.
- **Con `AllowNonIp`, MPLS y PPPoE pasan sin mirar, y pueden llevar IP.** Está apagado de fábrica y `SAFETY.md` lo dice.
- **Lo de dentro de un túnel no se mira** (VXLAN, GRE, IPv6 con cabecera de encaminamiento): cuenta a quién se le entrega la trama.
- **La dirección MAC no se mira:** la lista dice a qué IP, no a qué equipo.
- **Parar un motor externo** puede ocupar el hilo principal más de 5 s, como en una reserva que caduca.
- **Vuelta atrás:** quitar las claves `Safety/` de `drone.ini`, o revertir el commit. No hay datos que migrar.

## Aprobaciones
- Revisión de Opus: aprobada
- Aprobación del usuario: «Apruebo el plan», 2026-12-24 (riesgo alto; incluye que drone no arranque con un `drone.ini` que Qt no lee bien)

## Corrección tras la revisión del commit `647071a` (2026-12-24)

La sesión principal revisó el commit y avisó de dos formas de saltarse los límites. Opus las ha comprobado leyendo el código, y ha encontrado una más (C2, segundo punto). Entran en lo aprobado: los límites tienen que cumplirse.

### C1. drone cambia el destino después de mirarlo
- **Qué pasa:** al enviar, `SequenceCounters::sendNumbered()` escribe 5 bytes desde `len-17`, y `sendTtagPacket()` 2 desde `len-6`, si la cola de la trama parece una firma, venga de donde venga (`server/txpacket.h`). `checkTarget()` corre antes. En una trama de 47 bytes (Ethernet + IPv4 de 20 bytes, destino en 30..33) con `0x00` en 29, `0x86` en 34, `0x61` en 40 y la firma al final, los 4 bytes reescritos **son** el destino. Con 44 a 46 se reescribe en parte, y con la marca de tiempo (T-Tag) y 36 a 39 bytes, también.
- **Arreglo:** una función al lado del código que escribe, en `server/txpacket.h`: el primer byte de la trama que un envío puede cambiar (`len-17` con la marca de secuencia; si no, `len-6` si `SignProtocol::packetGuid()` la reconoce; si no, `len`). `checkTarget()` lo recibe como parámetro (`rewritten`), para que `safetypolicy.cpp` siga sin depender de protobuf, y da `Truncated` si cae antes del final de lo que ha leído: la cabecera IP entera con sus opciones, el ARP, o el tipo si no es IP, con `AllowNonIp` o sin él.
- **No se rechaza** una trama con la firma justo detrás de la cabecera, ni un ARP de 42 bytes sin firma.
- **Tests** (`tst_safetypolicy`): `signatureOverTheHeaderIsRefused_data` (47 bytes, 44 a 46, T-Tag, con VLAN, IPv6, ARP, opciones de IP, con y sin `AllowNonIp`; y los controles) y `sentFrameKeepsItsDestination`: para cada cabecera y cada longitud desde la cabecera hasta 80 bytes, con esa cola, si `checkTarget()` la deja pasar, los bytes que recibe la función de envío tras `add()`, `startJob()` y `sendTxPacket()` con T-Tag llevan el mismo destino.

### C2. El corte por duración espera a otros
- **Una construcción larga retrasa el corte de todos.** `everySecond()` corre en el hilo principal y coge el cerrojo de escritura de cada puerto antes de mirar su plazo. `build()` y `prepare()` lo tienen mientras construyen, que con un script puede ser mucho tiempo: ningún puerto se corta, ninguna reserva caduca y drone no acepta conexiones.
- **«Resolver vecinos» retrasa el corte de su propio puerto.** `resolveDeviceNeighbors()` se admite en un puerto que envía, y tiene su cerrojo mientras construye todas las tramas. Con un script lento, `Safety/MaxDuration` no corta.
- **Arreglo:**
  1. `txDeadline_` se lee sin el cerrojo del puerto (atómico). `everySecond()` solo mira los puertos con plazo, y nunca espera un cerrojo más de unos 20 ms: el puerto que no lo da se reintenta al segundo siguiente. Vale también dentro de `stopPorts()` cuando la llama `everySecond()`, y para las reservas que caducan: el puerto que no da el cerrojo se queda en `stopping_` y se reintenta al segundo siguiente; la línea de esa reserva en stderr sale cuando todos sus puertos están parados. `takeAway` corre en el hilo de su conexión y sigue esperando.
  2. `AbstractPort` tiene un aviso atómico, «drone quiere parar este puerto». Lo pone `everySecond()` antes de pedir el cerrojo de un puerto que ha pasado su plazo y sigue enviando, y se quita al pararlo o al ver que ya acabó. `resolveDeviceNeighbors()` lo mira antes de cada trama, también de la primera (si no, muchas llamadas de una sola trama lenta retendrían el cerrojo igual), y si está puesto lo deja ahí. La respuesta de la llamada dice que quedó a medias.
  3. Lo que ya valía sigue valiendo: el arranque de un motor externo no cuenta, un envío nuevo tiene su propio plazo y no lo corta el anterior, y `tx_error` dice por qué.
- **Tests** (`tst_myservice`): `buildDoesNotDelayTheCut` (el puerto 0 dentro de su construcción con `Gate`, y el 1 pasado de plazo: `everySecond()` vuelve y el 1 está parado), `resolveGivesWayToTheCut` (un puerto que envía con un script lento y muchas tramas, y una llamada de resolver en otro hilo: se corta en unos segundos y la respuesta lo dice), `expiryDoesNotDelayTheCut` (una conexión construye el puerto 2 dentro de `Gate`, otra renueva su reserva y calla: al caducar, el puerto 1, pasado de plazo, se corta; y el 2 queda libre cuando acaba la construcción).

### C3. El aviso de la GUI
- Si drone sale con código 1, la ventana solo habla del puerto 7878. Ahora también puede ser `drone.ini`. `client/mainwindow.cpp`, `reportLocalServerError()`: el texto nombra las dos causas. Sin test: es un texto.

**Alcance:** `server/{txpacket.h,safetypolicy.cpp,abstractport.h,abstractport.cpp,myservice.h,myservice.cpp}`, `client/mainwindow.cpp`, `tests/{tst_safetypolicy,tst_myservice}.cpp` y, si hace falta, `tests/{benchport.h,CMakeLists.txt}`. **Commit:** `fix: limits that a frame or a long call could get round`

## Segunda corrección: parar sin el cerrojo del puerto (2026-12-24)

La revisión automática y la de la sesión principal sobre `78576a2` avisan de lo mismo desde dos lados. Comprobado leyendo el código, sin reproducir.

### Qué pasa
- `everySecond()` solo corta un puerto si coge su cerrojo en 20 ms, una vez por segundo. En un puerto que envía se admiten llamadas que lo retienen más: `getStreamConfig()` con muchos ids, `clearStreamStats()`, `getStreamStats()`, `getDeviceList()`, `getDeviceNeighbors()`, y `resolveDeviceNeighbors()`, que repasa todos los dispositivos antes de mirar el aviso. Un cliente que las repita puede retrasar el corte de ese puerto mucho tiempo.
- Antes de `78576a2` el cerrojo bloqueante hacía cola y entraba al acabar la llamada en curso. En ese punto se ha ido a peor.
- **Alcance:** un cliente que drone ya ha aceptado y que lo busca. Puede volver a arrancar tras el corte, como dice `SAFETY.md`. Aun así, un límite tiene que cumplirse.

### Arreglo: pedir la parada no necesita el cerrojo
1. `TrafficBackend::requestStop()` se puede llamar desde cualquier hilo, sin el cerrojo del puerto, y dice si había un envío que parar (`bool`). `isStarting()`, también sin el cerrojo. Son las dos únicas; lo dice la cabecera.
   - `PcapBackend`: por un `AbstractPort::requestStop()` virtual (por defecto, `false`) hasta `PcapTxThread`, que pone su `stop_` si está en `kRunning`. No espera.
   - `ScriptBackend`: `start()` y `retire()` cambian `run_`, así que el puntero se copia bajo un mutex propio. La copia puede ser la última y destruirse en el hilo principal, y `~ExternalJob()` mata y espera: hay que comprobar que la ejecución ya ha acabado siempre que `run_` cambia.
2. `everySecond()`, para cada puerto pasado de plazo y antes de esperar ningún cerrojo: si el motor está arrancando, vuelve a armar el plazo; si no, apunta en `stopAsked_` el motivo (límite o reserva caducada) y pide la parada; si no había nada que parar, lo quita. En ese orden, para que nadie vea el envío parado sin motivo. Lo mismo para las reservas caducadas. Coger el cerrojo solo hace falta después, para anotar el estado: 20 ms, y si no, al segundo siguiente.
3. **La carrera con un arranque:** un mutex hoja en `MyService`, que se tiene microsegundos y nunca mientras se espera otro. Con él, el temporizador mira el plazo y pide la parada; `startTransmit()` borra el plazo, `stopAsked_` y el aviso **antes** de `backend->start()`, y pone el plazo nuevo después. Así un aviso viejo no para un envío nuevo. Solo en la rama que de verdad arranca, tras `prepare()`: un `startTransmit` sobre un puerto que ya envía no le quita el plazo.
   - **Antes de borrarlo, anota el corte pendiente** si lo hay (la línea de stderr y el `stop` del registro). Si no, un cliente que arranca enseguida dejaría dos `start` seguidos y el corte sin contar.
4. Un puerto que se paró por el aviso sale como cortado (`tx_error`, la línea de stderr y el `stop` del registro con `limit` o `lease_expired`), aunque al coger el cerrojo ya no envíe. El que acabó solo antes, no.
   - `getStats()` da el motivo desde que el envío se para, aunque el corte no esté anotado: lee primero si envía y después `stopAsked_`. Si no, `ostinato-cli run` ve un puerto parado sin `tx_error`, lo toma por un final normal y sale con 0. Una reserva caducada sigue sin dar `tx_error`, como hoy.
5. `resolveDeviceNeighbors()` mira el aviso también al entrar, antes de los dispositivos.
6. `waitForEngines()` tiene un hueco parecido, solo con motores externos (lo vio el implementer de la corrección de OST-507b; leído, sin reproducir): pide la parada de un motor que no llegó a arrancar, suelta el puerto y la completa en otra vuelta. Si en medio otro cliente arranca un envío nuevo, lo para y lo apunta como `failed`. La segunda vuelta solo puede completar la parada del arranque que esperaba, y dejar en paz uno posterior; el mensaje «the engine did not start in N s» no cambia, tampoco si el motor acabó entre las dos vueltas. Test `lateEngineDoesNotStopANewTransmit`.

### Detalles que fija el código (leído el 2026-12-24)
- **Un mutex hoja en `MyService`, `stopLock_`**, protege `stopAsked_`, que pasa a guardar el motivo y el cliente (el de `lease_taken`). Con él cogido no se espera nunca un cerrojo de puerto, ni se escribe en stderr o en el registro.
- **Pedir la parada es un solo paso bajo `stopLock_`, sin el cerrojo del puerto:** mirar si toca; con el límite, si el motor está arrancando, volver a armar el plazo y nada más; y si `requestStop()` da `true` y no había motivo, apuntarlo. Como quien lee el motivo mira antes si el puerto envía y coge después `stopLock_`, no hace falta apuntarlo y quitarlo: simplifica el punto 2. Un motivo ya apuntado no se cambia, y lo quitan solo quien anota el corte y `startTransmit()`.
- El motivo de un `stop` del registro se decide en un solo sitio (`logStop()` y `logStopCause()`): el pendiente de `stopAsked_`, con su cliente, va antes que el que llega después.
- **`startTransmit()`**, en la rama que arranca: `logStop()` pasa a ser lo primero de esa rama, antes de `prepare()`. Hoy va antes de mirar si el puerto envía, y si el envío acaba justo entre las dos cosas su `stop` se pierde: quedan dos `start` seguidos. Tras `prepare()` y `logStart()`, y antes de `backend->start()`, coge `stopLock_`, se lleva el motivo pendiente y borra plazo y aviso. Con eso basta para que una petición que ya miró el envío viejo acabe antes de que empiece el nuevo, también con una reserva caducada. Si el motivo era `limit`, `txCut_` pasa a `true` (por si el arranque falla) y la línea de stderr sale al soltar el puerto. Después de `start()` solo pone `txCut_` a `false` y el plazo nuevo; no borra nada más, porque una reserva que caduca puede haber pedido ya la parada del nuevo.
- `stopPorts()`: primera vuelta sin cerrojos de puerto (la petición de arriba, para todos); segunda, como hoy, con 20 ms o sin límite. Se sabe que enviaba por el motivo apuntado o por `isTransmitOn()` antes de `stop()`.
- `EngineScript::stopRequested_` se escribe ahora desde dos hilos: atómico y bajo su mutex.
- `waitForEngines()` reconoce el arranque que esperaba por un número de arranque por puerto, que se escribe bajo su cerrojo y que `startTransmit()` le pasa. Si el número ya es otro, no toca el puerto; si era uno de los que no llegaron a arrancar, da el mismo mensaje que hoy.

Se programa en dos partes, una detrás de otra, y va en un solo commit: **A**, los motores (`requestStop()` e `isStarting()` sin el cerrojo); **B**, `MyService`.

**Lo que salió al programarlo:**
- `starting_`, bajo `stopLock_`: borrar el plazo y el motivo antes de `start()` no basta para una reserva, que siempre toca. Mientras un puerto está dentro de `start()` no se le pide nada, y la segunda vuelta completa la parada (test `requestDuringAStartWaits`).
- Una lista en bucle sin paquetes ni esperas no miraba nunca la parada (F-39, de la 1.3.0; lo sospechó el implementer de la parte A y lo reprodujo Opus). Se arregla aquí porque deja sin efecto el límite: `PcapTxThread::run()` mira la parada también sin espera (test `emptyLoopStops`).
- `endedBeforeTheStartIsLogged` comprueba que cada `start` tiene su `stop`: con el orden nuevo, el segundo arranque ve el puerto enviando y no hay dos `start`.

### Tests (primero, y en rojo)
- `tst_myservice`: `cutDoesNotNeedTheLock` (otro hilo tiene el cerrojo de lectura de un puerto que envía y no lo suelta: tras `everySecond()` deja de enviar, y `getStats()` ya dice por qué sin que el cerrojo se haya soltado), `expiryDoesNotNeedTheLock`, `lateRequestDoesNotStopANewTransmit` (el plazo viejo vence mientras un arranque está dentro de `prepare()`), `startRightAfterTheCutKeepsItsTrace` (parada pedida con el cerrojo ocupado, y un arranque que entra antes que `everySecond()`: el registro tiene start, stop con `limit` y start), `startOfARunningPortKeepsItsDeadline`, `resolveGivesWayBeforeTheDevices`, `takenLeaseSaysWhoWithoutTheLock` (el puerto de una reserva quitada está ocupado: el `stop` dice `lease_taken` y el cliente), `endedBeforeTheStartIsLogged`, `lateEngineDoesNotStopANewTransmit`. Los que ya hay no cambian.
- `tst_streamtiming` o donde se pruebe `PcapTxThread`: `requestStop()` desde otro hilo corta en mitad de un envío y de una espera, y no afecta al arranque siguiente.
- `tst_trexstl` y `tst_moongen`: `requestStop()` a la vez que `start()`, en `linux-asan`.

**Alcance:** `server/{trafficbackend.h,pcapbackend.*,abstractport.*,pcapport.h,pcaptransmitter.*,pcaptxthread.*,myservice.*}`, `server/engines/scriptbackend.*`, `tests/{benchport.h,tst_myservice,tst_streamtiming,tst_pcapbackend,tst_trexstl,tst_moongen}`. **Cuándo:** después de OST-507b y OST-507c, y antes de cerrar la entrega 4A. **Commit:** `fix: a transmit is cut without the lock of its port`

---

# Tercera corrección: más de 2 147 483 647 repeticiones

La encontró la sesión principal al revisar `7116cf6`. Sin aprobación nueva: arregla lo aprobado en OST-507a (F-39 no estaba cerrado).

**Problema.** La interfaz y los escenarios admiten hasta 4 294 967 295 ráfagas, y `PacketSequence::repeatCount_` es un `int`: a partir de 2 147 483 648 sale negativo y el grupo no se envía ni una vez. Con «ir al primero», el hilo da vueltas para siempre sin mirar la parada (F-39 otra vez, con frames normales y también en Windows); sin él, el envío acaba al momento, no sale nada y drone dice que fue bien.

**Qué cambia, en `server/{packetsequence.h,pcaptxthread.cpp}`:**
1. `repeatCount_` y todo lo que lo recorre, en `qint64`.
2. `run()` mira la parada también cada vez que la lista vuelve a empezar, haya espera o no, para que ninguna lista sin nada que enviar se escape.
3. `updateTxStreamStats()`: las cuentas, en 64 bits, y las repeticiones enteras de un grupo, de una vez y no de una en una. Corre al acabar el envío, y quien lo para la espera con el puerto cogido (con `Safety/MaxDuration`, el hilo principal).

**Tests** (`tst_pcapbackend`, Linux): `emptyLoopStops` con 3 000 000 000 repeticiones; `manyRepeatsAreSent` (una vez y en bucle); `streamStatsOfManyRepeats` (valores exactos con números pequeños y grandes, en menos de 1 s).
