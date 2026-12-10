# Brief de implementación — OST-032: tope de memoria de la lista de paquetes de drone, recuentos de protocolo saturados y copias `nb2`/`np2`

- **Plan:** "Ostinato Next Plan Maestro", "Mejoras pendientes", puntos D51 y D52 (scout de OST-031).
- **Riesgo (§34.7):** medio.
  - Toca cómo reserva drone la lista de paquetes de cada puerto, y los recuentos de variación de todos los protocolos, que comparten la GUI y drone.
  - No toca el `.proto`, el RPC ni la GUI.
  - Cambia el comportamiento por defecto: una lista que pasa del tope ya no se construye.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `286b88d`.

## Objetivo
1. **D51, tope.** drone nunca reserva para la lista de paquetes de un puerto más memoria que su tope.
   - Tope por defecto: la mitad de la memoria física. Se cambia con `PacketList/MaxMemory` (MiB) en `drone.ini`; 0 quiere decir sin tope.
   - Al llegar al tope, drone deja de construir, vacía la lista del puerto y responde al build y a Start con un error que dice el tope.
   - Una reserva que falla ya no tumba drone: da el error "out of buffer memory", que ya existe.
2. **D51, secuencias a medida.** Cada secuencia reserva lo que necesitan sus paquetes, como mucho 1 MiB; hoy siempre reserva 1 MiB. Así una importación PCAP (un stream de un paquete por cada paquete) no llega al tope por defecto.
3. **D51, recuentos.** Los recuentos de variación de cada protocolo se saturan a 2 147 483 647 (`INT_MAX`) en vez de truncarse, con un helper que no se desborda.
4. **D52.** `nb2` y `np2` guardan `_nb2` y `_np2`.

## Decisiones del usuario (2026-12-07)
- El usuario eligió la tarea: "D51 y D52".
- Al pasar del tope: "Rechazar con aviso (Recomendado)". La opción decía: "drone deja de construir antes de pasar el tope, vacía la lista de ese puerto y responde al Apply y a Start con un error que dice cuánta memoria haría falta y cuál es el tope".
- Tope: "Mitad de la RAM (Recomendado)". Por defecto, la mitad de la memoria física (`GlobalMemoryStatusEx` en Windows, `sysconf` en Linux), cambiable con `PacketList/MaxMemory` (MiB) en `drone.ini`.
- Aviso: "En Logs, como hoy (Recomendado)". Sin cambios en la GUI ni en el preflight.
- Prueba en vivo: "Sí, sin tráfico (Recomendado)". La hace Opus después de la revisión, no el implementer.

## Decisiones de Opus (no preguntadas; se dicen al usuario al cerrar)
- **El error dice "más de N MiB", no la cifra exacta.** Saber cuánta memoria haría falta exige construir la lista entera, que con un payload Random son hasta 2^31 paquetes. Dice el tope y que la lista lo pasa.
- **`PacketList/MaxMemory=0` es "sin tope"**, como `RpcClient/CallTimeout=0`. Es la vía para volver al comportamiento de upstream.
- **Secuencias a medida (objetivo 2):** hacen falta para que el tope por defecto no rechace importaciones PCAP que hoy funcionan. 10 000 streams de un paquete reservan hoy unos 10 GiB; con secuencias a medida, unos 160 MiB.
- **La caché del recuento de un protocolo** (`appendVariableField`) solo se actualiza si ya estaba calculada. Hoy combina el `-1` de "sin calcular" con el recuento nuevo: con un campo de 3 valores guarda 1 431 655 764 (ver "Comportamiento actual").

## Comportamiento actual (evidencia del scout de OST-031, verificada por Opus en `286b88d`)
### Memoria de la lista de paquetes
- **`server/packetsequence.h`, cada `PacketSequence`:**
  - En el constructor reserva `pcap_sendqueue_alloc(1*1024*1024)` (`:34`) sin mirar si es `NULL`.
  - El destructor llama a `pcap_sendqueue_destroy(sendQueue_)` (`:45`), y `hasFreeSpace()` lee `sendQueue_->len` y `->maxlen` (`:47-52`). Con `NULL`, drone se cae.
- **`pcap_sendqueue_alloc`:** en Windows es de Npcap (`wpcap.dll`); en el resto, `server/pcapextra.cpp:87-106`. Hace dos `malloc` y devuelve `NULL` si falla cualquiera.
- **`server/pcaptxthread.cpp`:**
  - `loopNextPacketSet()` (`:117-130`) crea una `PacketSequence` por cada conjunto de paquetes (`new` en `:120`).
  - `appendToPacketList()` (`:132-197`):
    - solo comprueba en Debug que haya secuencia actual (`Q_ASSERT`, `:143`);
    - cuando la secuencia está llena crea otra (`:146-159`, `new` en `:153`).
  - Nada cuenta la memoria ni la limita.
- **Quién construye la lista: `server/abstractport.cpp`.**
  - **Sequential** (`updatePacketListSequential()`, `:244-503`):
    - Por stream hay un conjunto de `x` paquetes (`:359`) y otro de `y` (`:384`), y se añaden `x+y` paquetes (`:367-396`).
    - `x` es al menos `frameVariableCount()`, o el lcm con los paquetes por ráfaga (`:289-298`, `:313-319`).
    - Con un payload Random, `x` son todos los paquetes del stream (`common/payload.cpp:241`; desde OST-031, como mucho 2 147 483 647).
    - Un stream de un paquete (lo que crea la importación PCAP) da `n = 0` y un conjunto de `y = 1` (`:352-353`, `:383-386`): una secuencia de 1 MiB para un paquete.
  - **Interleaved** (`updatePacketListInterleaved()`, `:505-876`): un solo conjunto con todos los paquetes de la ventana de tiempo (`:774`), añadidos en `:818`.
- **Camino del error:**
  1. `appendToPacketList()` devuelve `false`.
  2. AbstractPort llama a `clearPacketList()` y añade `OutOfMemoryError` (`:392-396`, `:818-822`).
  3. `MyService::frameValueErrorNotes()` (`server/myservice.cpp:1253-1277`) lo convierte en "Error building packet buffers - out of buffer memory".
  4. Esa nota va en el Ack de `startTransmit` (`:462-467`) y de `build` (`:829-835`).
  5. La GUI la escribe en Logs (`client/portgroup.cpp:901-903`, `:1661-1662`).

  En la práctica no se llega a ese error: antes, una reserva que falla da `NULL` y drone se cae.
- **Ajustes de drone:**
  - Las claves están en `server/settings.h:28-50`, y se leen con `appSettings` (`server/drone.cpp:125`).
  - `RateAccuracy` se lee una vez en `PortManager` (`server/portmanager.cpp:67`, `:224-236`) y se aplica a cada puerto (`:126`).
- `MyService::frameValueErrorNotes(int portId, int error)` es un método de `MyService` (`server/myservice.h:191`), con acceso a `portInfo[portId]`, que es un `AbstractPort *`.
- `AbstractPort::kMaxPktSize` (16384, `server/abstractport.h:178`) es privado. Ningún paquete de la lista pasa de ese tamaño: secuencial `:375-376` (en `pktBuf_`), Interleaved `:665-666` y `:804`.

### Recuentos de variación de los protocolos
- **Tipos** (`common/abstractprotocol.h`):
  - `:53`: `mutable int _frameVariableCount` (`-1` = sin calcular, `common/abstractprotocol.cpp:88`, `:469`);
  - `:167`: `virtual int protocolFrameVariableCount() const`;
  - `:185-186`: `lcm()` y `gcd()` en `quint64`.
- **`lcm()`** (`common/abstractprotocol.cpp:1108-1124`) hace `(u*v)/gcd(u, v)`: el producto se desborda en 64 bits con entradas grandes.
- **Dónde acaba en un `int`:**
  - `common/abstractprotocol.cpp`: `:414`, `:443-444`, `:754-755`, `:826`, `:831`.
  - Overrides:
    - `common/arp.cpp:783`, `:790`, `:797`, `:804`;
    - `common/comboprotocol.h:181`, `:184`;
    - `common/dot3.cpp:190`;
    - `common/gmp.cpp:753`;
    - `common/ip4.cpp:839`, `:842`;
    - `common/ip6.cpp:762`, `:765`;
    - `common/mac.cpp:357`, `:366`;
    - `common/payload.cpp:246`;
    - `common/tcp.cpp:596`;
    - `common/udp.cpp:428`;
    - `common/userscript.cpp:328`.
  - Los recuentos del `.proto` son `uint32` (por ejemplo `common/ip4.proto:52`, `:58`, y `count` de `VariableField` en `common/protocol.proto:116`).
- **Ejemplo:** IPv4 con 65 536 direcciones de origen y 65 537 de destino en modo incremento. El lcm es 4 295 032 832, que en `int` queda en 65 536. drone construye 65 536 paquetes distintos y los repite, sin avisar.
- **`StreamBase::frameVariableCount()`** (`common/streambase.cpp:529-554`) encadena `lcm()` en `quint64` (`:547`). Con tres recuentos grandes se puede desbordar, y solo satura al final (`:552`).
- **`appendVariableField()`** (`common/abstractprotocol.cpp:409-415`) hace `_frameVariableCount = lcm(_frameVariableCount, vf.count())` también cuando la caché vale `-1`.
  - `lcm(UINT64_MAX, 3)` da 6 148 914 691 236 517 204, que en `int` es 1 431 655 764 (positivo), y `protocolFrameVariableCount()` lo devuelve sin recalcular (`:749-750`).
  - Lo llama la GUI al añadir un campo variable (`client/variablefieldswidget.cpp:225`).
  - drone no lo nota: recibe el protocolo con `protoDataCopyFrom()`, que deja la caché en `-1`.

### D52
- `server/abstractport.cpp:624` hace `nb2.append(_nb1)`, y `:646` hace `np2.append(_np1)`. Las listas se declaran en `:515` y `:517`, y nadie lee `nb2` ni `np2`.

## Comportamiento deseado
### 1. `server/packetlistmemory.h` (nuevo) y `server/packetlistmemory.cpp` (nuevo)
Con la cabecera GPL del repo y en el estilo de `server/packetlistcount.h`. Todo inline en el header salvo `physicalMemoryBytes()`, que va en el `.cpp` porque necesita `<windows.h>` o `<unistd.h>`.
```cpp
// Default and largest buffer of a packet sequence: the size every sequence
// had before (1 MiB)
constexpr quint64 kMaxPacketSequenceBuffer = 1024*1024;

// Buffer for a packet sequence that will hold 'packets' more packets of up
// to 'perPacketBytes' bytes each, headers included: enough for all of them,
// at most kMaxPacketSequenceBuffer. 0 packets (not known) or 0 bytes give
// kMaxPacketSequenceBuffer. Never overflows.
inline quint64 packetSequenceBufferSize(quint64 packets,
                                        quint64 perPacketBytes);

// Memory reserved by the packet list of a port, against a limit
class PacketListMemory
{
public:
    void setLimit(quint64 bytes);   // 0 = no limit
    quint64 limit() const;
    quint64 used() const;
    // Whether a reserve() failed since the last clear()
    bool limitReached() const;
    // Takes 'bytes' and returns true if used() + bytes stays within the
    // limit, or there is no limit; otherwise takes nothing, marks the limit
    // as reached and returns false. Never overflows: with no limit, used()
    // saturates at the largest quint64.
    bool reserve(quint64 bytes);
    // Gives back bytes taken by reserve(); used() never goes below 0
    void release(quint64 bytes);
    // used() 0 and the limit not reached; the limit stays
    void clear();
};

// Packet list memory limit of each port, in bytes, from PacketList/MaxMemory
// (MiB) of drone.ini: a whole number of MiB, 0 for no limit. Missing: half of
// 'physicalBytes', or no limit if that is 0. Present but not valid (not a
// whole number, negative, or more than 2^64 - 1 bytes): the same default,
// and '*settingValid' false. Otherwise '*settingValid' is true.
quint64 packetListMemoryLimit(const QVariant &maxMemoryMiB,
                              quint64 physicalBytes,
                              bool *settingValid = nullptr);

// Physical memory of this computer in bytes, 0 if it cannot be read
quint64 physicalMemoryBytes();
```
- **"Present"** quiere decir `maxMemoryMiB.isValid()`: `QSettings::value()` devuelve un `QVariant` inválido si falta la clave.
- **"Whole number"** se comprueba con `maxMemoryMiB.toString().toULongLong(&ok)` en base 10, con `ok` y como mucho 17 592 186 044 415 MiB (`(2^64 − 1) >> 20`).
- **`physicalMemoryBytes()`:**
  - Windows: `GlobalMemoryStatusEx()` con `dwLength = sizeof(MEMORYSTATUSEX)`, y devuelve `ullTotalPhys`.
  - Resto: `sysconf(_SC_PHYS_PAGES) * sysconf(_SC_PAGESIZE)` si los dos son mayores que 0.
  - Si falla, 0.

### 2. `server/packetsequence.h`
- `PacketSequence(bool trackGuidStats, quint64 bufferSize = kMaxPacketSequenceBuffer)`: reserva `bufferSize` bytes. El valor nunca pasa de 1 MiB, así que se convierte a `u_int` sin pérdida.
- `bool isValid() const`: `sendQueue_ != NULL`.
- El destructor solo llama a `pcap_sendqueue_destroy()` si `sendQueue_` no es `NULL`. `hasFreeSpace()` devuelve `false` si es `NULL`.
- Incluye `packetlistmemory.h` para la constante.

### 3. `server/pcaptxthread.h` y `.cpp`
- **Público:** `void setPacketListMemoryLimit(quint64 bytes)`, `quint64 packetListMemoryLimit() const`, `bool packetListMemoryLimitReached() const`. Delegan en un miembro `PacketListMemory packetListMemory_`, que el constructor deja sin tope.
- **Privado:**
  ```cpp
  // Reserves in packetListMemory_ the buffer for 'packets' more packets
  // (packetSequenceBufferSize(packets, 2*sizeof(pcap_pkthdr) +
  // AbstractPort::kMaxPktSize)), creates the sequence, appends it to
  // packetSequenceList_ and makes it currentPacketSequence_. If the limit
  // does not allow it or the sequence is not valid (allocation failed), it
  // deletes the sequence, gives the memory back, sets currentPacketSequence_
  // to NULL and returns false.
  bool appendPacketSequence(quint64 packets);
  ```
  Es el único sitio con `new PacketSequence`.
- **`loopNextPacketSet()`:**
  - `repeatSequenceStart_` toma `packetSequenceList_.size()` antes de llamar a `appendPacketSequence(size)` (los `size` negativos cuentan como 0).
  - Si falla, deja `repeatSize_` y `packetCount_` a 0 y vuelve.
  - Si va bien, pone `repeatCount_` y `usecDelay_` en la secuencia nueva, como ahora.
- **`appendToPacketList()`:**
  - Devuelve `false` si `currentPacketSequence_` es `NULL`, en lugar del `Q_ASSERT` de `:143`.
  - Cuando la secuencia está llena:
    1. pone `usecDelay_` en la llena, como ahora;
    2. llama a `appendPacketSequence(repeatSize_ > packetCount_ ? repeatSize_ - packetCount_ : 0)`;
    3. devuelve `false` si falla.
  - El `Q_ASSERT` de `:157-158` se queda: la secuencia nueva tiene sitio al menos para un paquete de `kMaxPktSize`.
- **`clearPacketList()`:** además llama a `packetListMemory_.clear()`.

### 4. `server/abstractport.h`, `server/pcapport.h`, `server/pcaptransmitter.h` y `.cpp`
- **`AbstractPort`**, públicos, con estas implementaciones por defecto:
  ```cpp
  // Packet list memory limit in bytes (0 = no limit), and whether the last
  // packet list build stopped at it
  virtual void setPacketListMemoryLimit(quint64 /*bytes*/) {}
  virtual quint64 packetListMemoryLimit() const { return 0; }
  virtual bool packetListMemoryLimitReached() const { return false; }
  ```
- `static const int kMaxPktSize = 16384;` pasa a la parte pública de `AbstractPort`, con el mismo valor. `pktBuf_` sigue privado.
- **`PcapPort`** los reimplementa llamando a `transmitter_`. **`PcapTransmitter`** los reimplementa llamando a `txThread_`.

### 5. `server/abstractport.cpp`
- **Caminos que fallan al añadir un paquete** (`:392-396` y `:818-822`):
  - Antes de `clearPacketList()` se mira `packetListMemoryLimitReached()`.
  - Si se llegó al tope, el error es `FrameValueAttrib::MemoryLimitError`; si no, `OutOfMemoryError`, como ahora.
  - Un método privado de `AbstractPort` puede hacer las dos cosas (mirar y vaciar) y devolver el flag. Su declaración en `abstractport.h` usa `int` o incluye `../common/framevalueattrib.h`.
- Los caminos de `setPacketListTtagMarkers()` (`:492-495`, `:866-869`) no cambian.
- **D52:**
  - `:624` pasa a `nb2.append(_nb2);`;
  - `:646` pasa a `np2.append(_np2);`.

### 6. `common/framevalueattrib.h`
- Flag nuevo `MemoryLimitError = 0x8,`, después de `OutOfMemoryError`.

### 7. `server/myservice.cpp`, `frameValueErrorNotes()`
- Antes del caso `OutOfMemoryError`:
  ```cpp
  if (errorFlags & FrameValueAttrib::MemoryLimitError)
      return pfx + QString("Error building packet buffers - more than %1 MiB "
                           "needed, the packet list memory limit "
                           "(PacketList/MaxMemory in drone.ini)\n")
                       .arg(portInfo[portId]->packetListMemoryLimit() >> 20);
  ```
- Los llamadores ya han comprobado `portId`. El tope solo se fija al arrancar, así que leerlo fuera del `portLock` es seguro.

### 8. `server/settings.h` y `server/portmanager.cpp`
- En `server/settings.h`, bajo un comentario "PacketList Section Keys", va `const QString kPacketListMaxMemoryKey("PacketList/MaxMemory");`.
- **`PortManager`:**
  - Una vez, antes del bucle de puertos, calcula `packetListMemoryLimit(appSettings->value(kPacketListMaxMemoryKey), physicalMemoryBytes(), &valid)`.
  - Si `valid` es `false`, avisa con `qWarning("PacketList/MaxMemory is not a whole number of MiB; using the default")`.
  - Lo registra con `qDebug`: "Packet list memory limit per port: %llu MiB", o "none" si es 0.
  - A cada puerto le aplica `port->setPacketListMemoryLimit(limit)`, junto a `setRateAccuracy` (`:126`).

### 9. Recuentos: `common/abstractprotocol.h` y `.cpp`, y los overrides
- **Helper nuevo:**
  ```cpp
  // LCM of two variation counts, for an int count: 0 or less counts as 1,
  // and a result above INT_MAX (or one that does not fit in 64 bits) gives
  // INT_MAX
  static int lcmCount(qint64 u, qint64 v);
  ```
  Se calcula sin desbordarse: se divide `u` entre el `gcd` y se compara con `INT_MAX / v` antes de multiplicar.
- **Dónde se usa:**
  - Todos los sitios de la lista de "Comportamiento actual" que guardan un lcm en un `int` pasan de `lcm()` a `lcmCount()`.
  - En `StreamBase::frameVariableCount()`, el bucle (`:547`) y el resultado (`:552`) usan `lcmCount()`. Por debajo de `INT_MAX` el resultado es el mismo que hoy, y la corrección de los recuentos `<= 0` se queda.
- **`appendVariableField()`:** solo actualiza `_frameVariableCount` si es mayor que 0. Si no, lo deja sin calcular, y `protocolFrameVariableCount()` cuenta todos los campos.
- El comentario de `:737`, que recomienda `lcm()`, pasa a recomendar `lcmCount()`.
- **Lo que no cambia:**
  - `lcm()` y `gcd()` siguen igual.
  - `server/abstractport.cpp:290` sigue con `lcm()`: `frameVariableCount()` no pasa de `INT_MAX` y `burstSize` no pasa de 2^32 − 1, así que el producto es menor que 2^63.

## Alcance permitido
- **Server:**
  - Nuevos: `server/packetlistmemory.h` y `server/packetlistmemory.cpp`. El `.cpp` se añade a `qt_add_executable(drone ...)` en `server/CMakeLists.txt`.
  - `server/packetsequence.h`, `server/pcaptxthread.h/.cpp`, `server/pcaptransmitter.h/.cpp`, `server/pcapport.h`, `server/abstractport.h/.cpp`, `server/myservice.cpp`, `server/settings.h`, `server/portmanager.cpp`.
- **Common:** `common/framevalueattrib.h`, `common/abstractprotocol.h/.cpp`, `common/arp.cpp`, `common/comboprotocol.h`, `common/dot3.cpp`, `common/gmp.cpp`, `common/ip4.cpp`, `common/ip6.cpp`, `common/mac.cpp`, `common/payload.cpp`, `common/tcp.cpp`, `common/udp.cpp`, `common/userscript.cpp`, `common/streambase.cpp`.
- **Tests:** `tests/tst_packetlistmemory.cpp` (nuevo), `tests/tst_streamcount.cpp`, `tests/CMakeLists.txt`.
- **Documentación:**
  - `README.md`: un punto nuevo, "Packet list memory (`PacketList/MaxMemory`)", junto al de `PortList`. Dice el tope por defecto, la unidad, que 0 lo quita, que es por puerto y qué error sale en Logs.
  - `docs/next/SECURITY_MODEL.md`: una fila en "Attack surface" para la lista de paquetes que drone construye con los streams de los clientes RPC.
- La sección "Informe del implementer" de este brief.

## Fuera de alcance
- La GUI (`client/`), el preflight, el `.proto` y el RPC.
- Calcular la memoria exacta que haría falta: el error dice "más de N MiB".
- Un tope para todos los puertos juntos: cada puerto tiene el suyo.
- Otra memoria de la lista: las `StreamStats` de cada secuencia, o el tiempo del bucle de recuento de Interleaved.
- D38 (el corte a 16384 bytes) y D39 (avisos de GCC).
- `server/abstractport.cpp:379-380`: el `continue` con longitud `<= 0` va antes de crear el conjunto `y`. Desde esta tarea, un paquete añadido sin secuencia devuelve `false` (error "out of buffer memory") en vez de tumbar drone. No se cambia nada más.

## Interfaces y compatibilidad
- **C++:**
  - `AbstractPort` tiene 3 métodos virtuales nuevos, con implementación por defecto.
  - El constructor de `PacketSequence` tiene un parámetro nuevo con valor por defecto.
  - `AbstractPort::kMaxPktSize` pasa a ser público, con el mismo valor.
  - `FrameValueAttrib` tiene un flag nuevo, y `AbstractProtocol` el helper `lcmCount()`.
- **Protobuf, sesiones y PCAP:** sin cambios.
- **Comportamiento:**
  - Una lista que cabe en el tope se construye como hoy: los mismos paquetes, con los mismos tiempos.
  - Una secuencia de 63 paquetes o menos reserva menos memoria. El envío no cambia: `pcap_sendqueue_transmit()` usa `len`, no `maxlen`.
  - Una lista que pasa del tope no se construye, y el puerto no envía nada al pulsar Start, como hoy con "out of buffer memory".
  - Un recuento de variación por encima de `INT_MAX` da `INT_MAX` paquetes distintos en vez de un número truncado; por debajo, nada cambia. Con muchos paquetes distintos, el build puede llegar al tope y avisar, en vez de repetir paquetes sin decir nada.
- **Windows y Linux:** el mismo código. `pcap_pkthdr` ocupa 16 bytes en Windows y 24 en Linux, y el tamaño por paquete usa `sizeof`.

## Dependencias y licencia
Ninguna dependencia nueva. Los archivos nuevos llevan la cabecera GPL del repo.

## Tests (TDD: primero en rojo)
### `tests/tst_packetlistmemory.cpp` (nuevo)
- **Registro:** `ost_add_test(tst_packetlistmemory SOURCES ${PROJECT_SOURCE_DIR}/server/packetlistmemory.cpp INCLUDES ${PROJECT_SOURCE_DIR}/server LIBS Qt6::Core)`, con un comentario de una línea encima, como los demás. Con `QTEST_GUILESS_MAIN`.
- **`sequenceBufferSize_data` / `sequenceBufferSize`** (con `perPacketBytes` 16416 salvo que se diga otra cosa):

  | Paquetes | `perPacketBytes` | Resultado |
  |---|---|---|
  | 1 | 16416 | 16416 |
  | 63 | 16416 | 1 034 208 |
  | 64 | 16416 | 1 048 576 |
  | 0 | 16416 | 1 048 576 |
  | `UINT64_MAX` | 16416 | 1 048 576 |
  | 5 | 0 | 1 048 576 |
  | 2 | `UINT64_MAX` | 1 048 576 |

- **`reserveWithinLimit`:** con tope de 3 MiB, tres `reserve(1 MiB)` dan `true`, `used()` 3 MiB y `limitReached()` falso. Un cuarto da `false`, `used()` sigue en 3 MiB y `limitReached()` es verdadero.
- **`reserveNoLimit`:** sin tope (0), `reserve(UINT64_MAX)` y después `reserve(1)` dan `true`, `used()` es `UINT64_MAX` y `limitReached()` falso.
- **`reserveNeverOverflows`:** con tope 10, `reserve(UINT64_MAX)` da `false` con `used()` 0. Después `reserve(10)` da `true`, y `reserve(1)` da `false`.
- **`releaseAndClear`:** con tope 10:
  1. `reserve(6)` y `release(4)` dejan `used()` en 2;
  2. `release(5)` lo deja en 0;
  3. `reserve(20)` da `false` y marca el tope;
  4. `clear()` deja `used()` en 0, `limitReached()` falso y `limit()` en 10.
- **`limitFromSetting_data` / `limitFromSetting`** (memoria física 16 GiB salvo que se diga otra cosa; la tercera columna es `*settingValid`):

  | Valor | Física | `settingValid` | Resultado |
  |---|---|---|---|
  | `QVariant()` | 16 GiB | verdadero | 8 GiB |
  | `"512"` | 16 GiB | verdadero | 512 MiB |
  | `QVariant(256)` | 16 GiB | verdadero | 256 MiB |
  | `"0"` | 16 GiB | verdadero | 0 |
  | `"abc"` | 16 GiB | falso | 8 GiB |
  | `"-1"` | 16 GiB | falso | 8 GiB |
  | `""` | 16 GiB | falso | 8 GiB |
  | `"1.5"` | 16 GiB | falso | 8 GiB |
  | `"17592186044415"` | 16 GiB | verdadero | 17592186044415 << 20 |
  | `"17592186044416"` | 16 GiB | falso | 8 GiB |
  | `QVariant()` | 0 | verdadero | 0 |
  | `"abc"` | 0 | falso | 0 |

- **`physicalMemoryKnown`:** `physicalMemoryBytes() > 0`.

### `tests/tst_streamcount.cpp` (ampliado)
- **`lcmCount_data` / `lcmCount`:**

  | `u` | `v` | Resultado |
  |---|---|---|
  | 0 | 0 | 1 |
  | -1 | 5 | 5 |
  | 0 | 5 | 5 |
  | 4 | 6 | 12 |
  | 2147483647 | 1 | 2147483647 |
  | 65536 | 65537 | `INT_MAX` |
  | 2147483647 | 2 | `INT_MAX` |
  | 4294967295 | 4294967295 | `INT_MAX` |
  | `LLONG_MAX` | 3 | `INT_MAX` |
  | `LLONG_MAX` | `LLONG_MAX` | `INT_MAX` |

- **`appendVariableFieldUncached`:** a un protocolo recién creado (caché `-1`) se le añade con `appendVariableField()` un campo variable de 3 valores. `protocolFrameVariableCount()` da 3 (hoy, 1 431 655 764).
- **`variableFieldCountSaturates`:**
  - Un protocolo cuyo recuento sale solo de la clase base (sin override de `protocolFrameVariableCount()`) recibe campos variables de 65 536 y 65 537 valores con `appendVariableField()`, después de calcular su recuento una vez. Debe dar `INT_MAX` (hoy, 65 536).
  - Con un tercer campo de 3 valores y `removeVariableField(2)` (el recálculo de `:443`), sigue dando `INT_MAX`.
- **`ip4CountSaturates`:**
  - IPv4 con origen y destino en modo incremento, 65 536 y 65 537 direcciones: `protocolFrameVariableCount()` da `INT_MAX` (hoy, 65 536).
  - Un stream con ese IPv4 da `frameVariableCount() == INT_MAX`.

### Rojo esperado
- Primero, `appendVariableFieldUncached`, `variableFieldCountSaturates` e `ip4CountSaturates`: compilan con el código de hoy y fallan con los valores de arriba (1 431 655 764 y 65 536).
- Después, `lcmCount` y `tst_packetlistmemory`: no compilan, porque faltan los helpers.
- El informe copia la salida real.

### Lo que no cubren los tests unitarios (decirlo en el informe)
- La `PacketSequence` con reserva fallida: no se puede forzar sin el runtime de Npcap ni inyección.
- Lo que une `PcapTxThread`, `AbstractPort` y `MyService`: ningún test construye esas clases, porque necesitan un handle de pcap.

  Lo cubre la prueba en vivo de Opus.

## Criterios de aceptación
- [ ] El rojo real de arriba, en el informe.
- [ ] **Verde en Windows:** build sin avisos nuevos en los archivos tocados, y `ctest --preset msvc-release` con 35/35 (los 34 de hoy más `tst_packetlistmemory`). Opus repite el build y `ctest` en WSL (`linux-release`).
- [ ] **Búsquedas** (con `git grep -n`, sin `git stash`):
  - `"lcm(" -- common server` solo encuentra la definición y la documentación de `common/abstractprotocol.*`, `server/abstractport.cpp:290` y los usos de `lcmCount`;
  - `"new PacketSequence" -- server` solo aparece dentro de `appendPacketSequence()`.
- [ ] **Linter:** `python <qt_review_lint.py>` sobre los archivos tocados, sin hallazgos nuevos en las líneas tocadas.
- [ ] `git diff --check` limpio. Ningún archivo fuera del alcance. Nada del About.
- [ ] El informe trae los comandos exactos y su salida real.

## Riesgos y rollback
- **El tope por defecto puede rechazar una lista que hoy funciona** en un equipo con poca RAM que tira del archivo de paginación. Se evita con `PacketList/MaxMemory=0`, y el README lo dice.
- **Secuencias más pequeñas:**
  - Solo `hasFreeSpace()` y `pcap_sendqueue_queue()` miran `maxlen`.
  - `pcap_sendqueue_transmit()` envía lo que hay en la secuencia.
  - La prueba en vivo construye la lista con el tope por defecto.
- **Recuentos saturados:** donde hoy se repiten paquetes sin avisar, drone puede llegar al tope y avisar.
- **Rollback:** `git revert` del commit de la tarea. `PacketList/MaxMemory=0` quita solo el tope.

## Aprobaciones
- Revisión de Opus: PASS en la segunda ronda (sección "Revisión de Opus").
- Aprobación del usuario: riesgo medio, sin dependencias ni red. Las decisiones están arriba, y la prueba en vivo en el loopback está aprobada ("Sí, sin tráfico (Recomendado)"); la hace Opus.

## Informe del implementer
### Archivos
- **Nuevos:** `server/packetlistmemory.h`, `server/packetlistmemory.cpp`, `tests/tst_packetlistmemory.cpp`.
- **Server:** `server/CMakeLists.txt` (añade `packetlistmemory.cpp` a `drone`), `packetsequence.h`, `pcaptxthread.h/.cpp`, `pcaptransmitter.h/.cpp`, `pcapport.h`, `abstractport.h/.cpp`, `myservice.cpp`, `settings.h`, `portmanager.cpp`.
- **Common:** `framevalueattrib.h` (`MemoryLimitError = 0x8`), `abstractprotocol.h/.cpp` (`lcmCount()`; `appendVariableField()` solo actualiza una caché ya calculada), `streambase.cpp`, `arp.cpp`, `comboprotocol.h`, `dot3.cpp`, `gmp.cpp`, `ip4.cpp`, `ip6.cpp`, `mac.cpp`, `payload.cpp`, `tcp.cpp`, `udp.cpp`, `userscript.cpp` (`lcm()` pasa a `lcmCount()`).
- **Tests:** `tests/tst_streamcount.cpp` (ampliado), `tests/CMakeLists.txt` (registra `tst_packetlistmemory` y actualiza el comentario de `tst_streamcount`).
- **Docs:** `README.md` (punto "Packet list memory (`PacketList/MaxMemory`)"), `docs/next/SECURITY_MODEL.md` (fila nueva en "Attack surface").
- **D52:** `server/abstractport.cpp` ahora hace `nb2.append(_nb2)` y `np2.append(_np2)`.

### Desviaciones del brief
- Ninguna de fondo. El método privado de `AbstractPort` se llama `packetListAppendFailed()`, devuelve `int` y se usa con `FrameValueAttrib::ErrorFlag(...)` en los dos caminos.
- En `StreamBase::frameVariableCount()` el acumulador `frameCount` pasa de `quint64` a `int` (consecuencia de usar `lcmCount()`).

### Decisiones mínimas
- `packetListMemoryLimit()` va inline en el header; solo `physicalMemoryBytes()` está en el `.cpp`, como pedía el brief.
- `loopNextPacketSet()` deja `repeatSize_ = 0` y `packetCount_ = 0` desde el principio; `repeatSize_ = size` solo se fija si la secuencia se creó.
- Por el linter, `std::numeric_limits<T>::max` va entre paréntesis y se usa `std::min` (con `<algorithm>`) en las líneas nuevas, para no chocar con las macros min/max de windows.h.

### Rojo real
1. `tests/tst_streamcount.cpp` con los tres tests (`appendVariableFieldUncached`, `variableFieldCountSaturates`, `ip4CountSaturates`) y el código de hoy. Build de `tst_streamcount` con la línea del encargo (más `--target tst_streamcount`) y después `.\out\build\msvc-release\tst_streamcount.exe -o 'out\tst_streamcount.txt,txt'` (exit 3):
```
FAIL!  : TestStreamCount::appendVariableFieldUncached() Compared values are not the same
   Actual   (proto->protocolFrameVariableCount()): 1431655764
   Expected (3)                                  : 3
FAIL!  : TestStreamCount::variableFieldCountSaturates() Compared values are not the same
   Actual   (proto->protocolFrameVariableCount()): 65536
   Expected (INT_MAX)                            : 2147483647
FAIL!  : TestStreamCount::ip4CountSaturates() Compared values are not the same
   Actual   (ip4Proto->protocolFrameVariableCount()): 65536
   Expected (INT_MAX)                               : 2147483647
Totals: 13 passed, 3 failed, 0 skipped, 0 blacklisted, 6ms
```
2. Añadidos `lcmCount` y `tst_packetlistmemory.cpp`. Con `server/packetlistmemory.cpp` ausente, el configure falla con `CMake Error ... Cannot find source file`; con el archivo vacío (solo para que CMake configure), el build da:
```
tests\tst_streamcount.cpp(238): error C2039: "lcmCount": no es un miembro de "AbstractProtocol"
tests\tst_streamcount.cpp(238): error C2660: 'TestStreamCount::lcmCount': la función no acepta 2 argumentos
tests\tst_packetlistmemory.cpp(21): fatal error C1083: No se puede abrir el archivo incluir: 'packetlistmemory.h': No such file or directory
```

### Verde
Comando: `& '<Launch-VsDevShell.ps1>' -Arch amd64 -HostArch amd64 -SkipAutomaticLocation | Out-Null; $env:PATH = 'C:\Qt\6.12.1\msvc2022_64\bin;' + $env:PATH; Set-Location '<worktree>'; cmake --preset msvc-release; cmake --build --preset msvc-release; ctest --preset msvc-release` (build y ctest en dos llamadas de PowerShell con la misma preparación del entorno).
- Build: exit 0, `[52/53] Linking CXX executable drone.exe`. El log completo no tiene `warning C` ni `error` en ningún archivo (solo los avisos de desarrollo de CMake sobre Protobuf y el mensaje inocuo de `vswhere.exe`).
- ctest: `100% tests passed, 0 tests failed out of 35`, `Total Test time (real) = 26.47 sec`.
- `tst_streamcount.exe`: `Totals: 26 passed, 0 failed, 0 skipped, 0 blacklisted, 5ms` (incluye `lcmCount` con 10 filas y los 3 tests nuevos).
- `tst_packetlistmemory.exe`: `Totals: 26 passed, 0 failed, 0 skipped, 0 blacklisted, 1ms`.

### Búsquedas
```
$ git grep -n "lcm(" -- common server
common/abstractprotocol.cpp:1113:quint64 AbstractProtocol::lcm(quint64 u, quint64 v)
common/abstractprotocol.h:185:    static quint64 lcm(quint64 u, quint64 v);
server/abstractport.cpp:301:                    const quint64 setSize = AbstractProtocol::lcm(
$ git grep -n "new PacketSequence" -- server
server/pcaptxthread.cpp:145:    PacketSequence *seq = new PacketSequence(trackStreamStats_, bufferSize);
$ git diff --check          (sin salida, exit 0)
$ git status --short        (31 modificados y 4 sin seguimiento: los 3 archivos nuevos y este brief; nada fuera del alcance, nada de client/, .proto ni About)
```
La documentación de `lcm()` en `abstractprotocol.cpp` ahora recomienda `lcmCount()`, por eso ya no sale en la búsqueda. El `lcm(` de `server/abstractport.cpp:301` es el que el brief dejaba (antes `:290`; las líneas se corrieron por `packetListAppendFailed()`).

### Linter
`python qt_review_lint.py` sobre los archivos tocados. Quedan, en líneas que toqué:
- `server/packetlistmemory.h:100-102` VAR-3 (inicializadores de miembro `{0}`/`{false}`): el mismo estilo que `pcaptxthread.h`, que ya los usa. Sin cambios.
- `common/abstractprotocol.cpp:418,448,759` DEP-10 (`.count()` de un `VariableField` de protobuf): falso positivo, no es un contenedor Qt.
- Corregidos: HDR-3 de `numeric_limits` en `packetlistmemory.h`, `abstractprotocol.cpp` y el test, y DEP-7 de `qMin` en `packetsequence.h`.
- Preexistentes en líneas no tocadas: `abstractprotocol.h` y `framevalueattrib.h` (ENM-2, VAR-3; en `framevalueattrib.h` solo añadí un enumerador), `streambase.cpp:38,514,515,526,602,618,842`, `portmanager.cpp` (foreach), `abstractprotocol.cpp:1158`, `common/*.cpp` DEP-10.

### No ejecutado / riesgos
- No se ejecutó drone ni la GUI: la prueba en vivo es de Opus. Tampoco se compiló `linux-release` (WSL): `physicalMemoryBytes()` usa `sysconf` en esa rama, no probada.
- Los tests no cubren `PacketSequence` con reserva fallida ni la unión `PcapTxThread`/`AbstractPort`/`MyService` (necesitan un handle de pcap).
- Caso límite que dejo como está: si `loopNextPacketSet()` falla pero luego no se añade ningún paquete (todas las longitudes `<= 0`), el error no se informa y la lista queda vacía.
- Un `PacketList/MaxMemory` menor que lo que necesita una lista legítima la rechazará; `0` quita el tope.
- Las líneas citadas en la fila nueva de `SECURITY_MODEL.md` (`packetlistmemory.h:67`, `pcaptxthread.cpp:134`, `portmanager.cpp:72`) se comprobaron con el código final; habrá que actualizarlas si esos archivos cambian.

### Corrección de la revisión
- `README.md`, punto "Packet list memory": la última frase pasa de "A value that is not a whole number is ignored with a warning." a "A value that is not a whole number is ignored and the default is used; drone says so in its log when it runs with `-d`." (drone descarta `qWarning` sin `-d`).
- Sin build ni tests: solo texto. `git diff --check`: sin salida, exit 0.

## Revisión de Opus
**Veredicto: PASS en la segunda ronda.** La primera ronda solo pidió cambiar una frase del README: el aviso de un `MaxMemory` no válido solo se ve con `-d`.

### Lo que ejecutó Opus
- **Windows:**
  - `touch` de los 20 `.cpp` tocados (los de `server/` y `common/`, y los dos tests).
  - `cmake --build --preset msvc-release`: `build=0`, 47 pasos, sin ningún `warning C` ni `error`.
  - `ctest --preset msvc-release`: 35/35.
- **WSL** (`wsl-review.sh` del scratchpad de la sesión):
  - `cmake --preset linux-release`: `configure=0`.
  - Con los mismos archivos tocados, `build=0` y 111 objetos compilados.
  - 7 avisos, ninguno en líneas tocadas:
    - `-Wformat` con `qsizetype` en `common/abstractprotocol.cpp:634`, `:636` y `:1164`, los de D39 (antes `:630`, `:632` y `:1142`);
    - `common/pdmlreader.cpp:271` (D39);
    - `client/packetmodel.cpp:189`, nuevo para D39: sale al recompilar por `abstractprotocol.h`.
  - `ctest --preset linux-release`: 35/35. `tst_streamcount` 26/26 y `tst_packetlistmemory` 26/26; el segundo prueba también la rama `sysconf` de `physicalMemoryBytes()`.
- **Linter**, en líneas tocadas:
  - VAR-3 en `server/packetlistmemory.h:100-102`: es el estilo de `server/pcaptxthread.h`.
  - DEP-10 en `common/abstractprotocol.cpp:418`, `:448` y `:759`: es el `count()` de un mensaje protobuf, un falso positivo.
- **Búsquedas:**
  - `git diff --check` limpio.
  - `git grep -n "lcm(" -- common server`, sin contar `lcmCount`: la definición, la declaración y `server/abstractport.cpp:301`.
  - `git grep -n "new PacketSequence" -- server`: solo `server/pcaptxthread.cpp:145`.

### Revisión del diff (`qt-cpp-review`)
- **Propiedad:**
  - Si la reserva de pcap falla, `appendPacketSequence()` borra la secuencia y devuelve la memoria. Las secuencias válidas las borra `clearPacketList()`.
  - `~PacketSequence()` ya no llama a `pcap_sendqueue_destroy(NULL)`.
- **Hilos:**
  - `packetListMemory_` solo se toca al construir la lista. Eso pasa en el hilo del RPC, con el `portLock` de escritura y la TX parada (`Q_ASSERT(!isRunning())` en `clearPacketList()`).
  - El tope se fija al arrancar, en `PortManager`; `frameValueErrorNotes()` solo lo lee.
- **Corrección:**
  - `lcmCount()` comprueba `v > INT_MAX / (u/gcd)` antes de multiplicar. Para enteros es exacto, y `u/gcd` vale al menos 1.
  - `reserve()` y `packetSequenceBufferSize()` comparan sin sumar ni multiplicar.
  - La secuencia que se crea cuando otra se llena se dimensiona con los paquetes que le quedan al conjunto, y siempre caben: un conjunto nunca recibe más de `repeatSize_` paquetes, porque al llegar `currentPacketSequence_` pasa a `NULL`.
- **Sin hallazgos confirmados.**
- **Para verificar a mano** (confianza 65): en Interleaved, el bucle que cuenta los paquetes (`server/abstractport.cpp:724-773`) y el que los construye (`:801-861`) solo coinciden si ningún paquete tiene longitud `<= 0`. Si alguno la tiene, el `continue` de `:825` no avanza el horario, y puede haber más paquetes que `totalPkts`. Antes eso tumbaba drone (puntero `NULL`); ahora da "out of buffer memory". Es de upstream.
- **Hallazgo nuevo de upstream (D53):** `AbstractProtocol::protocolFramePayloadVariableCount()` (`common/abstractprotocol.cpp:821-839`) calcula `count` pero devuelve `false` (`:838`; ya estaba en el baseline `0b45670`).
  - Por eso los checksums de UDP y TCP, y la longitud de 802.3, no suman la variación de su payload.
  - No hace caer nada: el recuento del stream ya incluye el payload.
  - Se anota en el plan.

## Prueba en vivo
**PASS (V1 a V3).** La hizo Opus el 2026-12-07 en el adaptador de loopback de Npcap, sin tráfico (ni Start ni Capture), con la aprobación del usuario: "Sí, sin tráfico (Recomendado)".

### Preparación
- **Instalación:** `cmake --install out/build/msvc-release --prefix out/live-test/ost032` (fuera de git).
- **`bin/drone.ini`:** `[PortList] Include=Adapter for loopback traffic capture`; la sección `[PacketList]` cambia en cada paso.
- **`bin/ostinato.ini`:** `[RpcClient] CallTimeout=0`. Con `-d`, drone recorre y registra cada trama en `resolveDeviceNeighbors` antes del build. En el primer intento de V1, la GUI cortó la conexión a los 30 s, como avisa el README desde OST-022b.
- **drone:** `drone.exe -a 127.0.0.1`, solo escucha en `127.0.0.1:7878`, con `-d` en V1 y V3, y stderr a `out/live-test/drone-ost032-*.log`.
- **GUI:** `ostinato.exe -c -d <sesión>`, con una sesión generada (`.ossn`): un stream Mac/Eth2/IPv4/UDP/Payload Random, 1000 bytes fijos, 10 000 paquetes a 10 paquetes/s, sin estadísticas por stream, en el puerto de loopback. Con `-c` abre la sesión y hace el Apply.
- **Manejo de la GUI:** solo UIA, sin teclas ni ratón. Se cerró con `WindowPattern.Close`, porque File → Exit con `-NoWait` no la cerró esta vez.

### V1: tope de 1 MiB (`MaxMemory=1`)
- drone al arrancar: `Packet list memory limit per port: 1 MiB`.
- **Build:** drone construyó los paquetes 0 a 1035 y falló en el 1036 (`q(0, 1036)`).
  - Cuadra con la primera secuencia de 1 MiB: 1 048 576 / (996 + 16) = 1036 paquetes.
  - La segunda secuencia no cabía en el tope.
- **Respuesta:**
  - `PacketListAttrib = 8` (`MemoryLimitError`).
  - `status: kRpcError` con la nota `Port 0: Error building packet buffers - more than 1 MiB needed, the packet list memory limit (PacketList/MaxMemory in drone.ini)`.
  - La nota sale en el log de drone y en el de la GUI.
- **GUI:**
  - La pestaña Logs pasa a "Logs - Error(s)", con una entrada Error del puerto `0-*` en ese momento.
  - UIA no expone la columna Message de la tabla, así que el texto se leyó en el log de la GUI.
- **drone después:** siguió vivo y respondiendo, con 18 MB: la lista rechazada se liberó.

### V3: valor no válido (`MaxMemory=abc`)
- drone con `-d`, sin GUI.
- Al arrancar registra `PacketList/MaxMemory is not a whole number of MiB; using the default` y `Packet list memory limit per port: <N> MiB`.
- `<N>` es la mitad de la RAM física: se comparó con `Win32_ComputerSystem.TotalPhysicalMemory` sin anotar la cifra.

### V2: tope por defecto (sin `[PacketList]`)
- drone sin `-d`, para no esperar casi una hora con el registro de cada trama. La GUI sí lleva `-d`.
- **Build de las 10 000 tramas:** `status: kRpcSuccess`, sin nota.
- **GUI:** la pestaña Logs se queda en "Logs", sin entradas. Ningún `kRpcError` ni timeout en el log de la GUI.
- **Memoria de drone:** 27,5 MB con la lista construida, unos 9 MB más que en reposo. Son los 10 000 paquetes de 1012 bytes en secuencias a su medida.

### No probado en vivo
- Una reserva de pcap que falla (`PacketSequence::isValid()` falso): no se puede provocar.
- El modo Interleaved y los recuentos saturados de los protocolos: solo con tests.
- Linux: la rama `sysconf` de `physicalMemoryBytes()` solo se probó en `tst_packetlistmemory`.

### Limpieza
- No queda ningún proceso `ostinato` ni `drone`, y nada escucha en el 7878.
- `out/live-test/ost032` y sus logs quedan fuera de git.
