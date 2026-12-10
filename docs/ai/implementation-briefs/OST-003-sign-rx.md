# Brief de implementación — OST-003: parser de firma y estadísticas de RX

- **Plan:** Ostinato Next Plan Maestro, Fase 1, Tarea 3 (§28 F-10; Review Focus 2).
- **Riesgo (§34.7):** medio. Es el parser de los bytes recibidos de la red en drone (ruta RX). El cambio está localizado y no toca dependencias, red real ni release; los tests son offline.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `6be5dab`.

## Objetivo
Que `SignProtocol::packetGuid()` y `SignProtocol::packetTtagId()` nunca lean fuera de `[pkt, pkt + pktLen)`, sea cual sea la longitud o el contenido del paquete. Y que un paquete sin firma válida deje `guid` en `kInvalidGuid`. Los paquetes con firma válida deben dar exactamente los mismos valores que hoy.

## Comportamiento actual (evidencia del scout, verificada por Opus)
- **`common/sign.cpp:253-269` (`packetGuid`) y `:271-295` (`packetTtagId`):**
  - `p = pkt + pktLen - sizeof(kSignMagic)` sin mirar `pktLen`: con `pktLen < 4`, la lectura del magic (`:256`, `:275`) empieza antes de `pkt`.
  - Tras `p--`, `while (*p != kTypeLenEnd)` no tiene cota inferior (`:261`, `:281`): si no aparece un `0x00`, sigue hacia atrás por memoria ajena.
  - `qFromBigEndian<quint32>(p - 3)` (`:263`, `:286`) y `*(p - 1)` (`:283`, `:289`) no comprueban que sigan dentro del paquete.
  - `p -= 1 + (*p >> 5)` (`:266`, `:292`): un Len falsificado (hasta 7) salta hasta 8 bytes, también antes de `pkt`. Formar un puntero anterior al inicio del buffer ya es comportamiento indefinido en C++.
  - `packetTtagId` solo asigna `*guid = kInvalidGuid` después de comprobar el magic (`:279`). Si el magic no coincide, devuelve false sin tocar `*guid`. `*ttagId` solo se asigna si hay un TLV T-Tag; en Windows, el TxPort le aplica un `|=` (`:289`).
- **`server/pcaprxstats.cpp:146`:** `uint ttagId, guid;` sin inicializar. `:164-167` usa `guid` aunque `packetTtagId` haya devuelto false. Sin magic, el valor es indeterminado y puede incrementar una entrada cualquiera de `streamStats_`.
- **Qué llega a RX:**
  - El filtro BPF `(ether[len - 4:4] == magic)` (`:56`) solo deja pasar paquetes que acaban en el magic.
  - Pero el filtro se puede sustituir desde el `.ini` (`kInternalRxStatsFilterKey`, `:85-87`).
  - Si fallan `pcap_compile` o `pcap_setfilter`, el bucle sigue sin filtro (`:121-132`).
  - Además, el filtro usa `len` (la longitud en el cable) y el código usa `caplen`.

  Por tanto, `packetTtagId` tiene que tolerar cualquier entrada.
- **Otros llamadores**, con paquetes que genera el propio drone: `server/pcaptxthread.cpp:632`, `server/pcaptxttagstats.cpp:108` y `server/packetsequence.h:69`. Sus paquetes válidos deben dar el mismo resultado que hoy.
- **Trailer** que escribe el protocolo (`sign.cpp:111-206`, `server/pcaptxthread.cpp:457-458`). Son 13 bytes, del principio al final: `00 | pp 24 | g2 g1 g0 61 | tt 23 (o 00 22) | 1D 10 C0 DA`. El formato TLV está en `sign.h:36-56`: Len en los 3 bits altos, Type en los 5 bajos; el valor va antes del byte TypeLen y Len no lo incluye.
- **Constantes** (`sign.h:104-112`): las públicas son `kMaxGuid`, `kInvalidGuid`, `kTypeLenTtagPlaceholder` (0x22) y `kTypeLenTtag` (0x23). Las privadas son `kSignMagic` (0x1d10c0da, accesible con `SignProtocol::magic()`), `kTypeLenEnd` (0x00), `kTypeLenGuid` (0x61) y `kTypeLenTxPort` (0x24).
- **Tests:** ninguno cubre la firma. `sign.cpp` está en la biblioteca estática `ostproto` (`common/CMakeLists.txt:47`, `:116`). Las dos funciones son `static` y no necesitan instancia (`sign.h:99-100`).

## Comportamiento deseado
1. **`common/sign.cpp`, `packetGuid` y `packetTtagId`:** el recorrido usa un índice `int` sobre `pkt`, nunca punteros que puedan salir del buffer.
   - **a.** Al principio de las dos, si `pktLen < 5` (4 de magic y 1 de TypeLen), devuelven false. En `packetTtagId`, antes que nada (también antes de comprobar el magic): `*guid = kInvalidGuid;` y `*ttagId = 0;`. `packetGuid` solo escribe `*guid` cuando devuelve true, como hoy.
   - **b.** Magic: `qFromBigEndian<quint32>(pkt + pktLen - 4)`. Si no es `kSignMagic`, devuelven false.
   - **c.** Recorrido: `int i = pktLen - 5;` (el TypeLen del último TLV). Mientras `i >= 0`:
     - `t = pkt[i]`; si `t == kTypeLenEnd`, fin de los TLV: recorrido correcto;
     - `int len = t >> 5`; si `i - len < 0`, el valor empezaría antes del paquete: TLV mal formado;
     - según el tipo, como hoy:
       - GUID: `*guid` = los 3 bytes `pkt[i-3]`, `pkt[i-2]` y `pkt[i-1]` en big endian, el mismo valor que hoy da `qFromBigEndian<quint32>(p - 3) >> 8`; `packetGuid` devuelve true en ese momento, como hoy;
       - T-Tag (0x23): `*ttagId = pkt[i-1]` y se recuerda que se encontró;
       - TxPort (0x24), solo `#ifdef Q_OS_WIN32`: `*ttagId |= uint(pkt[i-1]) << 8`;
     - `i -= 1 + len`.
   - **d.** Si el recorrido termina sin encontrar el End (`i < 0`), o con un TLV mal formado, el trailer no vale: las dos devuelven false, y en `packetTtagId` se vuelve a poner `*guid = kInvalidGuid`. Con End, `packetTtagId` devuelve si encontró un T-Tag (como hoy), y `packetGuid` devuelve false si no había GUID (como hoy).
   - **e.** Ni reservas ni `qDebug` en el recorrido: va por cada paquete recibido.
   - **f.** Un comentario breve encima de cada función: qué devuelve y que nunca lee fuera de `[pkt, pkt + pktLen)`.
2. **`server/pcaprxstats.cpp:146`:** `uint ttagId = 0, guid = SignProtocol::kInvalidGuid;`. Ningún otro cambio en RX.
3. Comentarios en inglés, con el estilo del archivo.

## Alcance permitido
- `common/sign.cpp`
- `server/pcaprxstats.cpp` (solo la línea 146)
- `tests/tst_sign.cpp` (nuevo)
- `tests/CMakeLists.txt` (registro del test)

## Fuera de alcance
- `common/sign.h`: constantes, visibilidad y firmas no cambian. El test copia los valores privados que necesite.
- Los demás llamadores (`pcaptxthread.cpp`, `pcaptxttagstats.cpp`, `packetsequence.h`) y `streamtiming`.
- El filtro BPF y su `len` frente a `caplen`.
- La lógica de Windows que descarta los paquetes TX propios (`pcaprxstats.cpp:147-158`), incluido que un paquete TX devuelto por Npcap con un placeholder de T-Tag cuente su GUID en RX. Se anota para más adelante.
- `server/device.cpp:251-303` (otros parsers; la Tarea 5b cubre la ARP) y la escritura de la T-Tag en `pcaptxthread.cpp` (Tarea 5).
- Cualquier otro archivo.

## Interfaces y compatibilidad
- **C++/Qt/API:** las firmas no cambian. `packetTtagId` ahora escribe siempre `*guid` (`kInvalidGuid` si no hay GUID válido) y `*ttagId` (0 si no hay T-Tag).
- **Protobuf, sesiones y cable:** sin cambios; los bytes de la firma son los mismos.
- **Windows y Linux:** código portable; se conserva el `#ifdef Q_OS_WIN32` del TxPort.
- **Rendimiento:** O(número de TLV), sin reservas.

## Dependencias y licencia
Ninguna nueva.

## Tests: `tests/tst_sign.cpp` (Qt Test)
**Formato:** como `tests/tst_pcapimport.cpp`:
- un comentario inicial que dice qué cubre;
- clase `TestSign`;
- `QTEST_GUILESS_MAIN` (o `QTEST_APPLESS_MAIN` si basta);
- `#include "tst_sign.moc"`.

Las funciones son estáticas: no hace falta `OstProtocolManager`. Si el enlace lo exige, explícalo en el informe.

**Constantes en el test:**
- el magic, con `SignProtocol::magic()`;
- `SignProtocol::kTypeLenTtag`, `kTypeLenTtagPlaceholder` y `kInvalidGuid`, que son públicas;
- las privadas (End 0x00, GUID 0x61, TxPort 0x24), como constantes del test con un comentario que cite `sign.h:110-112`.

**Buffer guardia:** en los casos de fuera de límites, el paquete va al final de un `QByteArray` mayor (`buf = guarda + paquete`). La llamada pasa `pkt = reinterpret_cast<const uchar *>(buf.constData()) + guarda.size()` y `pktLen = paquete.size()`. La guarda contiene bytes que el código actual, al leerlos, toma por una firma válida (un TLV GUID 0x123456, el magic o un End). Así, el código actual devuelve true o un GUID sacado de la guarda, y el nuevo debe devolver false. Las lecturas no salen de la reserva del `QByteArray`, así que el test también es determinista en rojo.

**Casos** (nombres exactos):
1. **`validGuidAndTtag`:**
   - 60 bytes de payload más el trailer `00 | 00 24 | 12 34 56 61 | 07 23 | magic` (puerto 0);
   - `packetGuid`: true, `guid == 0x123456`;
   - `packetTtagId`: true, `ttagId == 7`, `guid == 0x123456`.
2. **`txPortByte`:**
   - el mismo trailer con puerto 3 (`03 24`);
   - `packetTtagId`: true;
   - `#ifdef Q_OS_WIN32`, `ttagId == 0x0307`; si no, `ttagId == 7`.
3. **`ttagPlaceholder`:**
   - el trailer con `00 22` en lugar de `07 23`;
   - `packetTtagId`: false, `guid == 0x123456`;
   - `packetGuid`: true, 0x123456.
4. **`noMagic`:**
   - 60 bytes sin magic;
   - `packetGuid`: false;
   - `packetTtagId`, con `guid = 42` antes de llamar: false, y `guid == SignProtocol::kInvalidGuid`.
5. **`shortPackets`:**
   - `P` = el paquete válido del caso 1;
   - para `k` de 0 a 4: `pkt = P.constData() + P.size() - k` y `pktLen = k`; el resto de `P` hace de guarda, con el magic y los TLV que leería el código actual;
   - `packetGuid`: false;
   - `packetTtagId`: false y `guid == kInvalidGuid`;
   - usa `QTest::addColumn` o un bucle con mensajes que identifiquen `k`.
6. **`forgedLenJumpsBeforePacket`:**
   - paquete `E5 | magic` (5 bytes; 0xE5 es Len 7 con un tipo desconocido, el 5);
   - guarda de 16 bytes con `12 34 56 61` donde cae hoy el salto (`pkt - 8` = 0x61, de `pkt - 11` a `pkt - 9` = `12 34 56`);
   - `packetGuid`: false;
   - `packetTtagId`: false y `guid == kInvalidGuid`.
7. **`guidValueBeforePacket`:**
   - paquete `56 61 | magic` (6 bytes): el GUID necesitaría `pkt[-2]` y `pkt[-1]`;
   - la guarda acaba en `12 34`;
   - `packetGuid`: false;
   - `packetTtagId`: false y `guid == kInvalidGuid`.
8. **`missingEnd`:**
   - paquete `01 24 07 23 | magic` (8 bytes, sin End): el recorrido sale por el principio del paquete;
   - la guarda acaba en `00` precedido de `12 34 56 61`, de modo que el código actual encontraría un End y un GUID fuera del paquete;
   - `packetTtagId`: false y `guid == kInvalidGuid`;
   - `packetGuid`: false (en otro paquete sin End: `01 24 01 24 | magic`, con una guarda que acabe en `12 34 56 61`).

**Registro en `tests/CMakeLists.txt`**, después de `tst_pcapimport`:
```cmake
ost_add_test(tst_sign
    SOURCES linkstubs.cpp
    LIBS ostproto ostversion)
```
Ajusta `SOURCES` y `LIBS` solo si el enlace lo exige, y explícalo en el informe.

**TDD:**
1. Escribir el test, compilarlo y ejecutarlo contra el código actual. Copiar en el informe qué casos fallan. Se espera que fallen al menos 4, 5, 6, 7 y 8, y que pasen 1, 2 y 3, que fijan el comportamiento actual. Si algo se cuelga o cae, anotarlo.
2. Implementar.
3. Volver a ejecutar. El exe de Qt Test se ejecuta con `-o <archivo>,txt` para tener la salida.

## Criterios de aceptación
- [ ] Los 8 casos de `tst_sign` pasan.
- [ ] `ctest --preset msvc-release --timeout 60` en verde: 15 tests.
- [ ] `drone` compila: `pcaprxstats.cpp` es suyo.
- [ ] Sin avisos nuevos del compilador. Hay que filtrar la salida del build por `warning C`; `sign.cpp` y `pcaprxstats.cpp` se recompilan.
- [ ] Solo cambian los 4 archivos del alcance.
- [ ] El informe incluye la salida en rojo (antes) y en verde (después).

## Riesgos y rollback
- **Riesgo:** un trailer firmado sin End (de otra implementación) se rechazaría ahora. Todas las versiones de Ostinato escriben el End (`sign.cpp:206`), así que es aceptable.
- **Riesgo:** cambiar sin querer el valor de Windows (`ttagId` con el puerto en el byte 1). Lo fija el caso 2.
- **Rollback:** `git checkout -- common/sign.cpp server/pcaprxstats.cpp tests/CMakeLists.txt` y borrar `tests/tst_sign.cpp`.

## Aprobaciones
- Revisión de Opus: aprobada.
- Aprobación del usuario: no hace falta (riesgo medio, sin dependencias, red ni release; plan aprobado el 2026-12-02).

## Ronda 2: corrección tras la revisión de Opus (FAIL)
La ronda 1 pasa build y ctest (15/15), el linter no da nada y `qt-cpp-review` demuestra los límites. Esta ronda solo corrige lo que sigue; no rehagas lo demás.

1. **Mismo contrato en las dos funciones** (`common/sign.cpp`). Hoy `packetGuid` devuelve true en cuanto encuentra un GUID, aunque falte el End más atrás, y `packetTtagId` exige el End. Con `12 34 56 61 | magic`, la primera da true y la segunda false. Esto sustituye lo que decía el punto 1c para `packetGuid` ("devuelve true en ese momento, como hoy"):
   - `packetGuid` guarda el **primer** GUID que encuentra y sigue el recorrido;
   - devuelve true solo si llega al End y había GUID, y solo entonces escribe `*guid`;
   - ante un TLV mal formado o sin End, false, como `packetTtagId`;
   - actualiza su comentario: un trailer válido termina en End, igual que en `packetTtagId`.

   Para los trailers válidos el resultado no cambia (el protocolo siempre escribe el End, `sign.cpp:206`).
2. **Uso ODR en el test** (`tests/tst_sign.cpp`). `QCOMPARE(..., SignProtocol::kInvalidGuid)` liga una referencia constante a un `static const` sin definición fuera de la clase. MSVC lo enlaza, pero GCC o Clang en Debug pueden dar `undefined reference`. Corrección:
   - en el espacio de nombres anónimo, `const uint kInvalidGuid = SignProtocol::kInvalidGuid;`;
   - usarla en todos los `QCOMPARE`;
   - `sign.h` no se toca.
3. **Comentario de las constantes privadas del test:** cítalas por nombre ("private constants kTypeLenEnd, kTypeLenGuid, kTypeLenTxPort of SignProtocol in sign.h; keep in sync"), no por número de línea.
4. **Tests nuevos**, con los mismos helpers (los 8 casos existentes no cambian salvo el punto 5):
   - **`endOnlyPacket`:** paquete `00 | magic` (5 bytes, el mínimo aceptado); `packetGuid` false; `packetTtagId` false, `guid == kInvalidGuid`, `ttagId == 0`.
   - **`ttagValueBeforePacket`:**
     - paquete `23 | magic` (5 bytes): el valor del T-Tag estaría en `pkt[-1]`;
     - guarda de 16 bytes `0xaa` que acaba en `00 07`, de modo que el código original leería el T-Tag 7 de la guarda y después un End;
     - `packetTtagId`: false, `guid == kInvalidGuid`, `ttagId == 0`;
     - `packetGuid`: false.
   - **`guidWithoutEnd`:**
     - paquete `12 34 56 61 | magic` (8 bytes, sin End);
     - guarda que acaba en `00`;
     - `packetGuid`: false;
     - `packetTtagId`: false y `guid == kInvalidGuid`.
5. **`missingEnd`:** en el segundo bloque, un comentario que explique el caso y `QCOMPARE(r.ttagId, 0u)`.

**TDD:**
1. Primero los puntos 2 a 5 (tests).
2. Ejecutar contra el código de la ronda 1 y copiar la salida: debe fallar `guidWithoutEnd`, porque `packetGuid` aún da true; los demás pueden pasar, y entonces lo dices.
3. Después, el punto 1.
4. Verde.

**Aceptación de la ronda 2:**
- [ ] Los 11 casos de `tst_sign` pasan.
- [ ] `ctest --preset msvc-release --timeout 60` en verde: 15 tests.
- [ ] `drone` compila.
- [ ] Sin `warning C` en `sign.cpp` ni en `tst_sign.cpp`.
- [ ] Solo cambian `common/sign.cpp` y `tests/tst_sign.cpp` (y lo ya cambiado en la ronda 1).
- [ ] El informe incluye la salida en rojo y en verde.
