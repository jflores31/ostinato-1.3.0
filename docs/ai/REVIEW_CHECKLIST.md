# Checklist de revisión independiente de Opus

## Alcance y corrección
- [ ] Opus leyó el diff completo y las salidas reales de los comandos, no el resumen del implementer.
- [ ] No hay cambios fuera del alcance del brief.
- [ ] El cambio cumple el brief y los criterios de aceptación.
- [ ] La lógica nueva está cubierta por tests.
- [ ] El comportamiento existente sigue siendo compatible, o la migración es explícita.

## C++ / Qt
- [ ] Propiedad, tiempo de vida y rutas de error son correctos.
- [ ] No hay acceso inseguro a QObject entre hilos.
- [ ] No hay asignaciones ni copias sin límite en rutas calientes.
- [ ] APIs de Qt 6 en el código nuevo; sin QtScript ni qmake nuevos.
- [ ] `qt-development-skills:qt-cpp-review` ejecutada en todo cambio de C++/Qt.
- [ ] Cambios de interfaz o temas: `qt-development-skills:qt-ui-design` y comprobación en la app real.
- [ ] Entradas externas (archivos, red, RPC, scripts): `ecc:security-review` ejecutada.

## Captura y formatos de paquete
- [ ] Los fixtures PCAP/PCAPNG cubren endianness, versión, secciones e interfaces.
- [ ] Se conservan el valor y la resolución de las marcas de tiempo.
- [ ] La longitud capturada y la longitud original se guardan por separado, sin confundirlas.
- [ ] Se conserva el tipo de enlace y los no soportados fallan con claridad.
- [ ] Los archivos truncados o mal formados no se leen fuera de límites.
- [ ] Hay comparación diferencial con el importador existente.

## Backends de tráfico y seguridad de red
- [ ] Las capacidades del backend se informan con honestidad.
- [ ] Las estadísticas TX/RX y sus unidades están definidas.
- [ ] No se envió tráfico fuera del laboratorio aislado aprobado.
- [ ] Toda prueba en vivo tiene tasa, duración, interfaces, condición de parada y rollback acotados.
- [ ] En benchmarks se registra la configuración de NIC, driver, firmware y kernel.

## Seguridad, licencias y distribución
- [ ] Las entradas se validan y tienen límites.
- [ ] No se añadieron secretos, interpolación insegura en shell ni deserialización insegura.
- [ ] Versión, origen y licencia de las dependencias (y las transitivas) revisadas.
- [ ] Avisos GPL y de terceros conservados.
- [ ] Inventario de dependencias actualizado cuando corresponde.
- [ ] En el diff no hay datos personales ni los cambios locales del About.

## Multiplataforma y evidencias
- [ ] Estado de build y tests en Linux registrado.
- [ ] Estado de build y tests en Windows registrado.
- [ ] Ninguna plataforma se marca como soportada sin CI o validación real.
- [ ] Los comandos de test y sus resultados reales son visibles.
- [ ] Las afirmaciones de rendimiento llevan datos brutos antes y después.
- [ ] Un test que nunca se ejecutó no cuenta como pasado.
- [ ] La entrada en `.claude/orchestrator-log.md` está hecha.

## Rust y CXX
- [ ] Versiones fijadas, `Cargo.lock` versionado y órdenes con `--locked`.
- [ ] `cargo fmt --check`, clippy con `-D warnings`, `cargo test` y `cargo deny check`, con su salida real.
- [ ] Nada de `unsafe` nuevo, o justificado solo donde lo exige la macro de CXX.
- [ ] Nada de `unwrap`, `expect`, indexación ni aritmética sin comprobar fuera de los tests.
- [ ] Ningún pánico cruza el bridge: lo que puede fallar devuelve `Result`, y C++ captura `rust::Error`.
- [ ] Por el bridge no cruzan tipos Qt ni Protobuf ni punteros crudos, y se hace una llamada por lote.
- [ ] Windows Debug sin LNK2038 ni LNK4098, y `drone.exe` sin Rust.
- [ ] `ecc:rust-review` ejecutada.
- [ ] Licencias de los crates en `docs/next/DEPENDENCIES.md`.

## Veredicto
- [ ] PASS
- [ ] FAIL — correcciones devueltas al implementer
- [ ] BLOCKED — falta toolchain, hardware, aprobación o evidencia

Evidencia y riesgos sin resolver:
