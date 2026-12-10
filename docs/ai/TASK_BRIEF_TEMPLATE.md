# Brief de implementación — OST-NNN: <tema>

- **Plan:** <plan y tarea>
- **Riesgo (§34.7):** <bajo | medio | alto | crítico> — <motivo en una frase>
- **Worktree:** `<ruta>`, rama `<rama>`, base `<commit>`

## Objetivo
<Un resultado medible.>

## Comportamiento actual (evidencia del scout)
- `ruta/archivo.cpp:línea`: <comportamiento observado>
- Reproducción o test: <pasos exactos>

## Comportamiento deseado
<Qué debe cambiar.>

## Alcance permitido
- <archivos o módulos>

## Fuera de alcance
- <lo que no debe cambiar>

## Interfaces y compatibilidad
- C++/Qt/API:
- Protobuf:
- Sesiones y PCAP:
- Windows:
- Linux:
- Compatibilidad hacia atrás:

## Dependencias y licencia
- Dependencia nueva o cambiada:
- Versión y origen:
- Licencia y licencias transitivas:
- Aprobación:

## Tests
- Unitarios (Qt Test, `tests/tst_<nombre>.cpp` con `ost_add_test()`):
- Regresión:
- Windows:
- Linux:
- Fixtures offline o laboratorio aislado:

## Criterios de aceptación
- [ ] Criterio 1
- [ ] Criterio 2
- [ ] No se modificó ningún archivo fuera del alcance
- [ ] Comandos de test exactos y resultados reales en el informe

## Riesgos y rollback
<Modos de fallo y cómo deshacer.>

## Aprobaciones
- Revisión de Opus: <pendiente | aprobada>
- Aprobación del usuario: <pendiente | aprobada | no hace falta>. Hace falta cuando el riesgo es alto o crítico, o cuando la tarea toca dependencias, descargas, `sudo`, red real, push o release.

## Rust y FFI (si la tarea toca rust/, cmake/OstRust.cmake o el bridge)
- Crates y versiones (fijadas con `=`), y el `Cargo.lock` revisado:
- Licencias nuevas, también las transitivas, y resultado de `cargo deny check`:
- Superficie del bridge: funciones, tipos compartidos, propiedad y errores (`Result` → `rust::Error`):
- `unsafe`: dónde y por qué (por defecto, ninguno):
- Límites de memoria y de tamaño de lo que cruza el bridge:
- Comandos cargo, con `CARGO_TARGET_DIR` por plataforma (`out/cargo/windows`, `out/cargo/linux`):
- Builds: Windows Debug y Release sin LNK2038 ni LNK4098, y las tres configuraciones de Linux:
