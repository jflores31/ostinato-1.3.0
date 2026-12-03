# Brief de implementación — OST-001: kit de agentes adaptado

- **Plan:** Ostinato Next Plan Maestro, Fase 1, Tarea 1.
- **Riesgo (§34.7):** bajo. Solo documentación y definición de agentes; no toca código, build ni dependencias.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `7132b35`.
- **Origen:** kit v1.5.0 en `D:\Proyectos\ostinato-1.3.0\ostinato next-orchestrator-kit\` (solo lectura para el implementer).

## Objetivo
Dejar en el repo el flujo de agentes del kit adaptado a este proyecto (Windows y PowerShell, Qt Test, sin hook). Incluye los agentes scout e implementer, la plantilla de brief, el checklist de revisión, el log del orquestador y una sección "AI workflow" en `CLAUDE.md`.

## Comportamiento actual (evidencia del scout)
- En el worktree no existen `.claude/agents/`, `docs/ai/` (salvo este brief) ni `.claude/orchestrator-log.md`.
- `CLAUDE.md` tiene secciones `##` en las líneas 5, 11, 27 (`## Release`), 35 (`## Toolchain`), 47, 83, 95, 102, 126 y 135. No hay sección de flujo de IA.
- Kit, `.claude/agents/ostinato-scout.md:1-9`: frontmatter `model: haiku`, `effort: low`, `tools: Read, Grep, Glob`, `maxTurns: 24`. El formato de respuesta está en `:31-47`.
- Kit, `.claude/agents/ostinato-implementer.md:1-9`: `model: sonnet`, `effort: high`, `tools: Read, Edit, Write, Grep, Glob, Bash`, sin PowerShell ni Skill. El informe final está en `:46-55`.
- Kit: `docs/ai/TASK_BRIEF_TEMPLATE.md` (51 líneas), `docs/ai/REVIEW_CHECKLIST.md` (68 líneas) y `.claude/orchestrator-log.md:5-6` (cabecera de la tabla).
- **No se adaptan:**
  - El hook `orchestrator_guard.py` y `settings.*.example.json`: en Claude Code 2.1.185 no existe `onFailure`, así que el hook falla abierto. Además bloquearía cmake, ctest y git en la sesión principal.
  - El perfil `ostinato-orchestrator.md`: el orquestador es la sesión principal.
  - La skill `ostinato-orchestrator`: su contenido útil pasa a `CLAUDE.md` y a los agentes.

## Comportamiento deseado: archivos (alcance permitido)
Idioma: los archivos que Claude lee como instrucciones (agentes y `CLAUDE.md`) van en **inglés**, como el `CLAUDE.md` actual. Los documentos para personas (plantilla, checklist y log) van en **español**, como `docs/superpowers/plans/`.

1. **Crear `.claude/agents/ostinato-scout.md`.**
   - Frontmatter exacto: `name: ostinato-scout`, `description:` (en inglés: read-only reconnaissance before every task brief or review; maps code, call paths, tests and build rules with file:line evidence; never modifies files), `model: haiku`, `effort: low`, `tools: Read, Grep, Glob`, `maxTurns: 24`.
   - Cuerpo, partiendo del kit:
     - misión;
     - restricciones: nunca Bash, PowerShell, Edit ni Write; no propone código salvo que se le pida; toda afirmación con `path:line`; lo no comprobado se marca como "unverified";
     - método adaptado a la estructura del repo: `client/`, `server/`, `common/`, `rpc/`, `tests/` (tests registrados con `ost_add_test()` en `tests/CMakeLists.txt`), `CMakeLists.txt` y `CMakePresets.json`;
     - formato de respuesta con las secciones del kit (Findings, Call path, Existing tests and build validation, Dependencies and compatibility, Gaps / unknowns, Recommended next step);
     - los informes se escriben en español.
2. **Crear `.claude/agents/ostinato-implementer.md`.**
   - Frontmatter exacto: `name: ostinato-implementer`, `description:` (en inglés: implements exactly one approved brief from `docs/ai/implementation-briefs/`, test first, and reports exact commands and results; does not set architecture, dependency or licensing policy), `model: sonnet`, `effort: high`, `tools: Read, Edit, Write, Grep, Glob, Bash, PowerShell, Skill`, `maxTurns: 60`.
   - **Before editing:**
     - leer el brief entero y los archivos afectados;
     - confirmar la ruta del worktree y la rama con `git status`;
     - si el brief es ambiguo o exige tocar archivos fuera de su alcance, parar y devolver BLOCKED.
   - **Scope discipline:**
     - solo los archivos del brief;
     - nada de versiones o dependencias nuevas, cambios de esquema protobuf ni descargas, salvo que el brief lo diga;
     - nada de refactors ajenos.
   - **Repo-specific:**
     - Qt 6, MSVC y CMake presets: entorno, build y tests con la skill `ostinato-build-windows`, con el devshell en el mismo comando de PowerShell que el build y el `bin` de Qt en `PATH`;
     - archivos nuevos con la cabecera GPL del repo (como `client/themedlogo.h`);
     - tests en `tests/tst_<name>.cpp` con `ost_add_test()`, offscreen;
     - TDD (`superpowers:test-driven-development`): test que falla, verlo fallar, implementar, verlo pasar;
     - sin avisos nuevos del compilador.
   - **Git:**
     - nunca `git add`, commit, push, tag, rebase, reset, stash ni cambio de rama: Opus hace el commit;
     - nunca escribir fuera del worktree;
     - nunca escribir secretos ni datos personales (el repo es público).
   - **Network safety:**
     - sin tráfico real;
     - tests offline, con fixtures generados por el propio test;
     - el adaptador de loopback de Npcap solo si el brief lo dice.
   - **Verification:**
     - build y ctest completos (`superpowers:verification-before-completion`);
     - comandos exactos con su resultado real.
   - **Completion report to Opus:** los 7 puntos del kit (`ostinato-implementer.md:46-55`), en español, y "Do not declare the task accepted; Opus performs the independent review".
3. **Crear `docs/ai/TASK_BRIEF_TEMPLATE.md`,** adaptado de la plantilla del kit.
   - Cabecera:
     - Plan y tarea;
     - riesgo según §34.7 (bajo, medio, alto o crítico);
     - worktree, rama y base.
   - Secciones del kit:
     - Objetivo;
     - Comportamiento actual (evidencia del scout);
     - Comportamiento deseado;
     - Alcance permitido;
     - Fuera de alcance;
     - Interfaces y compatibilidad: C++/Qt/API, protobuf, sesiones y PCAP, Windows, Linux, compatibilidad hacia atrás;
     - Dependencias y licencia;
     - Tests: unitarios con Qt Test, regresión, Windows, Linux, fixtures offline o laboratorio aislado;
     - Criterios de aceptación;
     - Riesgos y rollback.
   - **Aprobaciones:**
     - revisión de Opus;
     - aprobación del usuario cuando el riesgo es alto o crítico, o la tarea toca dependencias, descargas, `sudo`, red real, push o release.
   - Una nota: la sección de Rust y FFI se añade en la Fase 2.
4. **Crear `docs/ai/REVIEW_CHECKLIST.md`,** adaptado del checklist del kit.
   - **Se quitan:**
     - las casillas del perfil de lanzamiento, el hook y la shell mutante;
     - la sección Rust/CXX, que se añade en la Fase 2.
   - **Se conservan:** alcance y corrección; C++/Qt; captura y formatos de paquete; backends de tráfico y seguridad de red; seguridad, licencias y distribución; multiplataforma y evidencias; veredicto PASS, FAIL o BLOCKED.
   - **Se añaden:**
     - Opus leyó el diff completo y las salidas reales, no el resumen;
     - `qt-development-skills:qt-cpp-review` en todo cambio de C++/Qt;
     - `qt-development-skills:qt-ui-design` y la app real en cambios de interfaz o temas;
     - `ecc:security-review` en entradas externas (archivos, red, RPC, scripts);
     - en el diff no hay datos personales ni los cambios locales del About;
     - la entrada en `.claude/orchestrator-log.md` está hecha.
5. **Crear `.claude/orchestrator-log.md`** (en español).
   - Título y nota "append-only": no se registran secretos ni datos personales.
   - Tabla con cabecera `| Fecha | Tarea | Brief | Scout (Haiku) | Implementer (Sonnet) | Archivos | Tests / evidencias | Veredicto de Opus | Notas |`, **sin filas**: Opus añade la de OST-001 al cerrar.
6. **Modificar `CLAUDE.md`:** sección nueva `## AI workflow`, insertada justo antes de `## Toolchain` (después del bloque `## Release`). En inglés y en unas 20-30 líneas:
   - **Roles:** la sesión principal (Opus) orquesta; `ostinato-scout` (Haiku) solo lee; `ostinato-implementer` (Sonnet) implementa un brief.
   - **Ciclo por tarea:** preparación y riesgo; scout; brief en `docs/ai/implementation-briefs/OST-NNN-<topic>.md` a partir de `docs/ai/TASK_BRIEF_TEMPLATE.md`; aprobación del usuario cuando corresponde; implementer; revisión independiente de Opus del diff y las salidas reales con `docs/ai/REVIEW_CHECKLIST.md`; PASS, FAIL o BLOCKED; commit y entrada en `.claude/orchestrator-log.md` (append-only).
   - **Reglas:**
     - un implementer cada vez;
     - un test que nunca se ejecutó no cuenta como pasado;
     - aprobación del usuario para riesgo alto o crítico, dependencias, descargas, `sudo`, red real, push o release.
   - **Sin hook:** el guard PreToolUse del kit no se instala, porque Claude Code 2.1.185 no tiene `onFailure` y fallaría abierto. Las reglas son instrucciones, no una barrera técnica.
   - **El kit y el Plan Maestro v1.8** viven fuera del repo, en `D:\Proyectos\ostinato-next-orchestrator-kit\`.

## Fuera de alcance
- Hook, `.claude/settings.json`, el perfil `ostinato-orchestrator` y la skill `ostinato-orchestrator`.
- Cualquier cambio de código, CMake, tests o dependencias.
- Mover la carpeta del kit: lo hace Opus en el cierre, porque está fuera del worktree.
- `git add` y commit (los hace Opus).
- Este brief: no se modifica.

## Interfaces y compatibilidad
- Ninguna en C++, Qt, protobuf, sesiones o PCAP.
- Windows y Linux: sin impacto.
- Claude Code carga `.claude/agents/*.md` al iniciar sesión.

## Dependencias y licencia
Ninguna nueva.

## Tests y verificación
Es una tarea de documentación: no hay build ni ctest que ejecutar. Ejecutar y copiar la salida en el informe:
1. `git status --short -uall`: exactamente `.claude/agents/ostinato-scout.md`, `.claude/agents/ostinato-implementer.md`, `.claude/orchestrator-log.md`, `docs/ai/TASK_BRIEF_TEMPLATE.md`, `docs/ai/REVIEW_CHECKLIST.md`, `docs/ai/implementation-briefs/OST-001-kit.md` (lo creó Opus) y ` M CLAUDE.md`.
2. `git --no-pager diff --check` sin salida, y ninguna línea con espacios finales en los archivos nuevos (por ejemplo con `Select-String -Pattern '\s+$'`).
3. Las primeras 10 líneas de cada agente, para comprobar el frontmatter.
4. Buscar datos personales (números de teléfono, direcciones de correo, rutas de carpetas personales) en los archivos nuevos y modificados: sin resultados.

## Criterios de aceptación
- [ ] Los 5 archivos creados y la sección de `CLAUDE.md`, con el contenido descrito; nada más modificado.
- [ ] Frontmatter de los agentes exactamente como se especifica.
- [ ] Ninguna referencia al hook, Catch2, protobuf 36 o QuickJS como requisito actual; Rust solo como "Fase 2".
- [ ] Sin espacios finales ni datos personales.
- [ ] Informe con los 7 puntos, los comandos exactos y su salida real.

## Riesgos y rollback
- **Riesgo:** un campo del frontmatter (`effort`, `maxTurns`) que Claude Code no reconozca. Se comprueba en el cierre al delegar al scout en una sesión nueva.
- **Rollback:** `git checkout -- CLAUDE.md` y borrar los archivos creados.

## Aprobaciones
- Revisión del plan por Opus: aprobada.
- Aprobación del usuario: no hace falta (riesgo bajo; plan aprobado por el usuario el 2026-12-02).
