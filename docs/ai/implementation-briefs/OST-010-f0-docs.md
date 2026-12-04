# Brief de implementación — OST-010: documentos F0, SBOM SPDX, plantilla de PR y auditoría de hhubb22

- **Plan:** Ostinato Next Plan Maestro, Fase 1, Tarea 10 (§16.1 pasos 1-3, §16.2, §32.4; grupo B puntos 15, 16 y 17).
- **Riesgo (§34.7):** medio. Documentación, un script de empaquetado nuevo y un cambio en `make_release.py` (cambia el proceso de release, pero no se publica nada). No toca código del producto. Las descargas (clones de upstream y hhubb22) ya están hechas con aprobación.
- **Worktree:** `D:\Proyectos\ostinato-1.3.0\.claude\worktrees\next-fase1`, rama `worktree-next-fase1`, base `61c49b8`.
- **Ejecución:** dos rondas del implementer, una detrás de otra: **Parte A** (SBOM y release) y **Parte B** (documentos F0 y auditoría). Opus revisa cada parte. Al final hay un solo commit.

## Objetivo
1. `docs/next/` con los documentos de §16.2 que tocan en esta fase y un índice. Cada afirmación lleva su evidencia.
2. `packaging/make_sbom.py` genera un SBOM SPDX 2.3 de la distribución de Windows. `make_release.py` lo deja en `out_dir` y lo añade a `SHA256SUMS`. Hay una copia en `docs/next/sbom/ostinato.spdx.json`.
3. `.github/pull_request_template.md` con los gates G1-G8 de §32.4, adaptados.
4. README y CLAUDE.md al día: badges de CI, Linux, aviso de seguridad de drone, release con SBOM, y la procedencia real del primer commit.

## Comportamiento actual (evidencia del scout y de Opus)

**Procedencia** (clon desnudo `out/audit/ostinato-upstream.git`, con los remotos `origin` = pstavirs/ostinato y `hhubb22`; nuestra `main` está en `refs/ours/main`):
- El tag `v1.3.0` es anotado (objeto `a329dbe`) y apunta a `eb9d5eaf1ac00b446ec13fdcf605959c5d78194b`:
  - fecha del commit 2023-10-19, tag del 2023-10-25;
  - autor: Srivats P.
- **La base `0b45670` no es el árbol de upstream sin cambios.** Frente a `v1.3.0` difieren 211 archivos:
  - 122 añadidos, 89 modificados y 0 borrados;
  - 204 con cambios de contenido;
  - 7 solo de modo, entre ellos `common/gmp.proto`, `igmp.proto`, `mld.proto`, `gmp.h` y `gmp.cpp`.
- Contenido de esos cambios:
  - 173 iconos, más los PNG originales en `client/icons/_original_png/`;
  - `CLAUDE.md`, `.gitattributes` y `.gitignore`;
  - `.ui`/`.cpp` del cliente y `common/macedit.h`;
  - **una línea de `common/streambase.cpp`**;
  - `server/drone.pro`, `server/drone.rc`, `server/winhostdevice.h` y `server/winpcapport.h`;
  - el plan de migración y `extra/modeltest/target_wrapper.sh`.

  Ningún `.proto` cambia de contenido. Listado completo: `<scratchpad>/ost010/audit-baseline-vs-v130.txt`.

  `CLAUDE.md:7` dice "the first commit is the upstream tree", y no es exacto.
- **ZIP de §18:** `ostinato-1.3.0 (1).zip`, 1 511 189 bytes, SHA-256 `cef434c25feb1b724024bef953065e33136099a671e2da7eb2fecdb2f682de4d`.
  - No está en el repo ni en este equipo, así que su hash queda "documentado, no verificado".
- **Upstream** (repositorio archivado el 2024-04-14):
  - `master` es `9460b06`; sus dos últimos commits borran el código.
  - Hay 15 commits reales después de `v1.3.0`, listados en `<scratchpad>/ost010/audit-upstream-after-v130.txt`:
    - `318fe12`;
    - `b3ac5f8` (RARP);
    - `f185ceb` y `cf84060` (hilos de txStats);
    - nueve de la refactorización `libostfile`;
    - `483f7fb` (estadísticas vacías en puertos reservados);
    - `d067019` (versión 1.4.0-dev).
- **hhubb22:**
  - `master` es `e9ef0e8` y su merge-base con upstream es `318fe12`;
  - tiene 45 commits propios (`audit-hhubb22-own.txt`) y un diffstat de 178 archivos, +18616/−807 (`audit-hhubb22-diffstat.txt`, `audit-hhubb22-summary.txt`);
  - no tiene tags, la licencia es GPL-3.0 y no es un fork en GitHub;
  - contenido de sus commits:
    - CI y BUILDING.md;
    - CMake y líneas base de CTest;
    - QuickJS en lugar de QtScript, más correcciones de semántica de scripts;
    - Docker;
    - tests (control de versión RPC, smoke tests);
    - un núcleo, drone y cliente sin Qt;
    - un escritorio Electron/Svelte.

**Hallazgos** (§28 F-01…F-17 y §25.5), según el scout. **Hay que verificar cada `ruta:línea` antes de escribirla:**

| ID | Estado | Evidencia |
|---|---|---|
| F-01 | parcial | `common/pcapfileformat.cpp:236-243`, TShark `:196-212`, `:612-640` |
| F-02 | abierto | gzip con `QProcess` `:120-153`, `waitForFinished(-1)` |
| F-03 | corregido | `:500-501`, `:660-666`, `kMaxImportSnapLen` 262144 en `pcapfileformat.h:63` |
| F-04 | parcial | `pdmlreader.cpp:237` ignora el resultado de `readPacket` |
| F-05 | corregido | `:522-530` |
| F-06 | abierto | `:515`; `save` `:736-737` (FIXME) |
| F-07 | corregido | `pcaptxthread.cpp:573-596`, `txpacket.h` |
| F-08 | parcial | — |
| F-09 | parcial | restauración RAII de la T-Tag en `txpacket.h:57-71`; checksum L4 bajo `#if 0` en `pcaptxthread.cpp:521-545` y `:599-607` (brief OST-005, línea 47) |
| F-10 | corregido | `sign.cpp:260-343`, `pcaprxstats.cpp:146` |
| F-11 | abierto | `streamtiming.cpp:83-85` |
| F-12 | parcial | — |
| F-13 | abierto | `streambase.cpp:586-590` |
| F-14 | abierto | `streambase.cpp:621-622` |
| F-15 | parcial | QJSEngine (`userscript.cpp:37`), sin límite de tiempo ni de memoria |
| F-16 | parcial | 18 tests; ninguno de formatos de sesión o stream ni de RPC |
| F-17 | abierto | `protocol.proto:21` (`cc_generic_services`), `:24-34`; `myservice.cpp:801-802`; `rpcconn.cpp:328-335`; `fileformat.proto:31-37`; `nativefileformat.cpp:157-162` |

Filas de §25.5 que comentó el scout:
- **Más de 35 minutos:** corregido en OST-004; quedan `usecDelay_`/`loopDelay_` de 32 bits.
- **MAC de broadcast IPv4:** abierto (`device.cpp:309-310`).
- **Cancelar la importación:** parcial; `StreamFileFormat::cancel()` no tiene llamadores. Solo se declara en `sessionfileformat.h:69` y `streamfileformat.h:70` (comprobado por Opus).

Las 12 filas de §25.5 están en `<scratchpad>/ost010/plan-maestro.txt`, hacia la línea 895.

Commits de cada OST:

| OST | Commit |
|---|---|
| OST-002 | `6be5dab` |
| OST-003 | `7d77fde` |
| OST-004 | `474157d` |
| OST-005 | `7ffd90f` |
| OST-005b | `4dec910` |
| OST-006 | `d57e307` |
| OST-007 | `5ba6842` |
| OST-008 | `33a34e5` |
| OST-009 | `6dfbddb` |
| OST-011 | `8c924fe` |
| Port a QJSEngine | `907649e` |

**Seguridad:**
- **RPC en TCP 7878:** `client/portgroup.h:38`, `server/params.cpp:33`.
  - drone escucha en `QHostAddress::Any` si `RpcServer/Address` está vacía (`server/drone.cpp:61-63`).
  - **Si la dirección no es válida, también vuelve a `Any`**; solo lo avisa con un `qWarning` (`:69-73`).
  - No hay opción de línea de comandos para la dirección; solo `-d -h -p -v` (`server/params.cpp:48-52`).
  - No hay autenticación ni límite de conexiones.
  - Límites de mensaje: 64 KiB antes de comprobar la versión y 64 MiB después (`rpc/rpcmsglimit.h:31-35`).
  - El cliente no limita la longitud (`client/pbrpcchannel.cpp:195`).
- **Archivo nativo:** `buf.resize(file.size())` sin tope (`common/nativefileformat.cpp:94`, comprobado por Opus).
- **Procesos externos:** gzip y TShark con `QProcess`, sin shell y sin timeout.
- **`drone.ini`:** entre sus claves está el filtro BPF `Internal/RxStatsFilter`.
- **Privilegios en Linux:** drone necesita `CAP_NET_RAW`, y no está documentado.

**Dependencias:**
- **protobuf 3.21.12#4**, estático (triplet `x64-windows-static-md`).
  - `vcpkg_installed/x64-windows-static-md/share/protobuf/vcpkg.spdx.json`: SPDX-2.3;
  - port `BSD-3-Clause`, de `git+https://github.com/microsoft/vcpkg@7a874adf6e222ee14c665bd62a2b04a0d65ea1b1`;
  - recurso `git+https://github.com/protocolbuffers/protobuf@v3.21.12`.
- **Qt 6.12.1** trae SBOM SPDX 2.3 en `C:\Qt\6.12.1\msvc2022_64\sbom\<repo>-6.12.1.spdx.json` (qtbase, qtsvg, qtdeclarative, qttools, qttranslations, qtdoc).
  - Lista los archivos empaquetados con su SHA1 (p. ej. `./bin/Qt6Core.dll`, `./plugins/platforms/qwindows.dll`).
  - Una relación `CONTAINS` los une al paquete del módulo o plugin (p. ej. `SPDXRef-Package-qtsvg-qt-module-Svg-...`).
  - Las licencias de los módulos son `LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only`.
- **Npcap SDK 1.17:** URL y SHA-256 en `.github/scripts/install-npcap-sdk.ps1:13-14`. Solo se usa para compilar; el runtime no se redistribuye.
- **Inter 4.1:** OFL 1.1. Origen y SHA-256 del zip en `client/CMakeLists.txt:94-97`; licencia en `client/fonts/OFL.txt`.
- **qhexedit2:** biblioteca estática (`extra/qhexedit2/CMakeLists.txt:3`) con el texto de la LGPL 2.1 (`extra/qhexedit2/src/license.txt`). Si es "only" u "or later" lo dice la cabecera de sus fuentes.
- **modeltest:** solo en Debug.
- **Temas `material-*`:** de qt-material, según `material-dark.qss:2-3`.
- **Temas `qds-*`:** sin atribución en los archivos.
- Ningún tema trae su licencia en el repo. Probablemente vienen de upstream 1.3.0 (verificar con `git --git-dir=out/audit/ostinato-upstream.git ls-tree -r v1.3.0 client/themes`).
- **Iconos:** origen no registrado.
- **Runtime de MSVC:** `InstallRequiredSystemLibraries` (`CMakeLists.txt:82-83`).
- **Avisos de licencia:** solo se instalan `COPYING` y `OFL.txt`.

**Release:**
- `packaging/make_release.py` (138 líneas):
  - argumentos posicionales `<dist> <version> <commit> <out>`;
  - `dist_files()` deja fuera `bin/streams/`, `*.ini` y `*.log` (`:26-36`);
  - `SHA256SUMS` en `:130-132`.
- README, pasos de "Releasing" 2 y 3.

**README:**
- título en la línea 1, sin badges;
- sin build de Linux;
- la fila de `Drone.exe` (tabla "Use") no avisa de la falta de autenticación.

**Plantilla de PR:** no existe.

## Comportamiento deseado

### Reglas para todo lo que se escribe en `docs/next/`
- Inglés, ASCII y LF.
- Sin rutas personales, nombres de usuario locales ni correos. Los nombres de autores de commits públicos (upstream, hhubb22) sí, sin correo: son atribución.
- Primera línea tras el título: `Status: Phase 1 (OST-010), base commit 61c49b8, 2026-12-04.`
- Cada dato lleva su evidencia en una columna o entre corchetes:
  - **[observed]**: comprobado en este repo o en el clon de auditoría, con `ruta:línea` o el comando git;
  - **[documented]**: viene del Plan Maestro o de documentación pública, citando la sección;
  - **[not verified]**.
- Antes de escribir un `ruta:línea`, se abre el archivo y se comprueba.
- Diagramas en Mermaid o ASCII.

### Parte A: SBOM y release

**A1. Crear `packaging/make_sbom.py`.**
- **Estilo y dependencias:**
  - solo biblioteca estándar;
  - cabecera GPL del repo en comentarios `#` (como la de `client/applymsg.h`) y un docstring de uso, como en `make_release.py`.
- **CLI:** `python packaging/make_sbom.py <dist_dir> <version> <commit> <out_file> --qt-prefix <dir> --vcpkg-installed <dir> [--created <YYYY-MM-DDTHH:MM:SSZ>]`.
  - Si falta `--created`, se usa la hora UTC actual.
  - `--vcpkg-installed` es el directorio del triplet de destino (p. ej. `vcpkg_installed/x64-windows-static-md`).
- **API que usa `make_release.py`:**
  - `build_sbom(dist, version, commit, qt_prefix, vcpkg_installed, created) -> dict`;
  - `write_sbom(dist, version, commit, qt_prefix, vcpkg_installed, created, out_file) -> tuple[str, int, int]` (ruta, archivos, paquetes).
- **`dist_files()`** se mueve aquí sin cambiar su código, y `make_release.py` la importa de aquí: un solo filtro para el zip, el nupkg y el SBOM.
- **Documento:**
  - `spdxVersion` `SPDX-2.3`, `dataLicense` `CC0-1.0`, `SPDXID` `SPDXRef-DOCUMENT`;
  - `name` `ostinato-<version>-windows-x64`;
  - `documentNamespace` `https://github.com/jflores31/ostinato-1.3.0/spdx/ostinato-<version>-windows-x64-<uuid5(NAMESPACE_URL, REPO + "@" + commit + "/" + version)>`;
  - `creationInfo.creators` solo `["Tool: make_sbom.py"]`, sin `Person:`.
- **`externalDocumentRefs`:** una por cada SBOM de Qt que se use (`DocumentRef-qtbase`, etc.), con su `documentNamespace` y el SHA1 del archivo.
- **Archivos:** uno por cada archivo de `dist_files()`.
  - `SPDXRef-File-<ruta normalizada>`, `fileName` `./<ruta>`, checksums SHA1 y SHA256, `copyrightText` `NOASSERTION`.
  - `licenseConcluded` según su componente:
    - los propios, `GPL-3.0-or-later`;
    - los de Qt, el de su entrada en el SBOM de Qt;
    - Inter, `OFL-1.1`;
    - el resto, `NOASSERTION`.
  - `comment` con el componente.
- **Paquetes y relaciones:**
  1. **`SPDXRef-Package-ostinato`:**
     - `name` `Ostinato`, `versionInfo` `<version>`;
     - `downloadLocation` `git+https://github.com/jflores31/ostinato-1.3.0@<commit>`;
     - licencias `GPL-3.0-or-later` (citar la cabecera de un fuente que diga "or later");
     - `copyrightText` `Copyright (C) 2010-2024 Srivats P.`;
     - `primaryPackagePurpose` `APPLICATION`;
     - `filesAnalyzed` true, `hasFiles` con todos los archivos y `packageVerificationCode` (SPDX 2.3 §7.9: SHA1 de la concatenación de los SHA1 ordenados);
     - `SPDXRef-DOCUMENT DESCRIBES` este paquete.
  2. **`SPDXRef-Package-ostinato-upstream`:**
     - `downloadLocation` `git+https://github.com/pstavirs/ostinato@eb9d5eaf1ac00b446ec13fdcf605959c5d78194b`, `versionInfo` `1.3.0`, licencias `GPL-3.0-or-later`;
     - relación `ostinato DESCENDANT_OF ostinato-upstream`.
  3. **vcpkg:** por cada `<vcpkg_installed>/share/*/vcpkg.spdx.json`, un paquete con:
     - `name` y `versionInfo` del paquete `SPDXRef-port` (p. ej. `3.21.12#4`);
     - `downloadLocation` del recurso (`SPDXRef-resource-*`);
     - `licenseConcluded` del port;
     - `comment` con el port y el commit de vcpkg.

     Relación `ostinato STATIC_LINK <paquete>`. Si no hay ninguno, error.
  4. **Qt:**
     - **Correspondencia de rutas:** `bin/<x>` de la distribución corresponde a `./bin/<x>` de Qt, y `bin/<dir>/<x>` a `./plugins/<dir>/<x>`.
     - **Requisito:** cada archivo así tiene que estar en algún SBOM de Qt con **el mismo SHA1**, o con el mismo SHA1 tras quitarle la firma Authenticode (ver "Decisiones durante la ejecución").
     - **Relación:** `ostinato DYNAMIC_LINK DocumentRef-<repo>:<SPDXID del paquete de Qt que CONTAINS ese archivo>`, una sola vez por paquete. El `comment` del archivo nombra el elemento de Qt.
     - **Falla cerrado:** se sale con error si un `Qt6*.dll`, o un archivo en un subdirectorio de plugins de `bin/` (`platforms`, `styles`, `imageformats`, `iconengines`, `tls`, `networkinformation`, `generic`), no aparece en el SBOM de Qt o su SHA1 no coincide.
  5. **Runtime de MSVC** (`msvcp140*.dll`, `vcruntime140*.dll`, `concrt140.dll`, `vccorlib140.dll` en `bin/`):
     - `name` `Microsoft Visual C++ Redistributable`;
     - `versionInfo` = FileVersion de `vcruntime140.dll`, leída de `VS_FIXEDFILEINFO` (firma `0xFEEF04BD`), sin dependencias; si los DLL tienen versiones distintas, se listan en `comment`;
     - licencias y `downloadLocation` `NOASSERTION`;
     - `ostinato CONTAINS` este paquete.
  6. **Inter:**
     - `versionInfo` `4.1`, `downloadLocation` `https://github.com/rsms/inter`;
     - checksum SHA256 del zip;
     - `OFL-1.1`;
     - `ostinato CONTAINS` este paquete.

     El SHA-256 se lee de `client/CMakeLists.txt` con una expresión regular estricta; si no aparece exactamente una vez, error.
  7. **qhexedit2:**
     - versión si las fuentes la declaran, o `NOASSERTION`;
     - licencia según la cabecera de sus fuentes (`LGPL-2.1-only` o `LGPL-2.1-or-later`);
     - `downloadLocation` `NOASSERTION`, con `comment` "vendored in upstream Ostinato 1.3.0 (extra/qhexedit2)";
     - `ostinato STATIC_LINK` este paquete.
  8. **Temas:** paquetes `material themes (qt-material)` y `qds themes (QDarkStyle)` con sus archivos de `bin/themes/`.
     - Licencias `NOASSERTION` y `comment` con el origen y "license notice not shipped, see docs/next/DEPENDENCIES.md";
     - `ostinato CONTAINS` estos paquetes;
     - los temas `fluent-*` son propios.
  9. **Npcap:**
     - `npcap-sdk`: URL y SHA256 leídos de `install-npcap-sdk.ps1` (misma regla del exactamente una vez), licencia `NOASSERTION`, relación `npcap-sdk BUILD_DEPENDENCY_OF ostinato`;
     - `npcap`, el runtime: `NOASSERTION` y `comment` "not included, installed separately", relación `ostinato DEPENDS_ON npcap`.
- **Salida:**
  - `json.dumps(..., indent=2, ensure_ascii=True)` más un salto de línea final, con LF;
  - con las mismas entradas y el mismo `--created`, la salida es idéntica byte a byte.
- **Errores:** código distinto de 0 y mensaje claro cuando:
  - la distribución no tiene `bin/ostinato.exe`;
  - falta `<qt-prefix>/sbom`;
  - no hay ningún SPDX de vcpkg;
  - hay un archivo de Qt sin correspondencia;
  - alguna lectura con expresión regular no da exactamente un resultado.

**A2. `packaging/make_release.py`:**
- `argparse` con los 4 posicionales de hoy, más `--qt-prefix` y `--vcpkg-installed` obligatorios;
- importa `make_sbom` **por ruta** (`importlib.util.spec_from_file_location`, junto a `__file__`), para que también funcione con `python -I`;
- escribe `ostinato-<version>-windows-x64.spdx.json` en `out_dir`, con `created` = hora UTC actual;
- `SHA256SUMS` lista el zip, el nupkg y el SPDX;
- imprime una línea por cada uno;
- docstring de uso al día;
- nada más cambia: el contenido del zip y del nupkg es el mismo.

**A3. Copia de referencia `docs/next/sbom/ostinato.spdx.json`:**
- se genera de la distribución del árbol base;
- `version` `1.3.0-custom.dev`, `commit` = SHA completo de `61c49b8`;
- `--created` = fecha del commit `61c49b8` en UTC (`git show -s --format=%cI 61c49b8`, convertida a `Z`).

**A4. `docs/next/DEPENDENCIES.md`:** inventario según §16.2. Una tabla con:
- componente;
- versión fijada;
- directo o transitivo;
- enlace (static, dynamic, bundled, build-only, not distributed);
- licencia (id SPDX);
- origen y hash;
- plataforma;
- para qué se usa;
- riesgo;
- evidencia.

Incluye además:
- las herramientas de build (MSVC 14.51, CMake, Ninja, vcpkg, Python, protoc);
- las acciones de la CI con su SHA;
- los paquetes de apt de Linux (no se redistribuyen).

Una sección "License gaps (G7)" recoge, cada uno con su follow-up propuesto (que necesitará aprobación para descargar los textos de licencia):
- los temas material/qds sin aviso;
- el origen de los iconos sin registrar;
- la licencia del Npcap SDK sin determinar;
- el texto de la licencia del runtime de MSVC, que no se incluye;
- qhexedit2: que su aviso no se instala.

Además explica cómo se genera el SBOM y por qué la copia de `docs/next/sbom/` es de referencia.

**A5. `docs/next/RELEASE_CHECKLIST.md`:** el proceso del README hecho checklist. Cubre:
- CI verde en Windows y Linux, ctest local y árbol limpio;
- una distribución limpia sin borrar los archivos del usuario: instalar con `--prefix` en un directorio nuevo, o guardar antes `bin/streams`;
- `make_release.py` con las opciones nuevas;
- comprobar `SHA256SUMS`;
- revisar el SBOM y que no haya "License gaps" nuevos;
- tag anotado, `gh release create` con el SPDX y el NuGet;
- verificar las descargas;
- firma: no disponible, porque no hay certificado;
- rollback: borrar el release y el tag; la versión del paquete se borra en GitHub Packages.

**A6. README:**
- "Releasing" pasos 2 y 3: las opciones nuevas y el `.spdx.json` en `gh release create`.
- "License": una frase que dice que cada release lleva un SBOM SPDX 2.3 y que `docs/next/DEPENDENCIES.md` lista los componentes.

**A7. CLAUDE.md, sección "Release":** `make_release.py` con `--qt-prefix`/`--vcpkg-installed`, que escribe el SPDX mediante `packaging/make_sbom.py`, y `gh release create` con el `.spdx.json`.

### Parte B: documentos F0 y auditoría

**B1. `docs/next/SOURCE_PROVENANCE.md`:**
- **Upstream:** URL, objeto del tag, commit, fechas, autor y licencia (con `ruta:línea` de una cabecera).
- **ZIP de §18:** hash documentado, no verificado.
- **Base `0b45670` frente a `v1.3.0`:** resumen por categorías, el diff real de la línea de `common/streambase.cpp` y los 7 archivos que solo cambian de modo.
- **Componentes externos:** tabla con nombre, versión, origen, licencia, ubicación en el árbol, hash y modificaciones.
- **Reproducción:** los comandos (Anexo A) con el clon de auditoría.

**B2. `docs/next/REPOSITORY_DIFF.md`:**
- **Datos generales:**
  - merge-base y ancestro común;
  - los 15 commits de upstream posteriores a `v1.3.0`;
  - los 45 de hhubb22;
  - resumen de archivos añadidos, borrados y renombrados de hhubb22 frente a `v1.3.0`.
- **Una fila por commit:** SHA corto, fecha, autor, asunto, archivos tocados, clase y motivo. Las clases:
  - `port-candidate`: corrige algo que también falla aquí. Se comprueba en nuestro código con `ruta:línea` y se propone la fase o tarea;
  - `phase-reference`: sirve de referencia para una fase planificada (p. ej. QuickJS para S2, los tests para F-16/S3);
  - `equivalent`: ya está hecho aquí de otra forma, citando nuestro commit;
  - `not-applicable`: específico de Qt 5, Electron/Svelte, Docker, archivos de bots, cambios de versión o borrados.
- **Recuentos** por clase.
- **Método:** cada commit se mira con `git --git-dir=out/audit/ostinato-upstream.git show --stat <sha>` y, si hace falta, el diff.
- No se trae ningún commit.

**B3. `docs/next/ADR-0001-base.md`:**
- Estado Accepted, 2026-12-02, decisión del responsable del proyecto. Secciones Context, Decision, Consequences y Alternatives.
- **Decisión:** este repo es la base. hhubb22 y el upstream posterior a 1.3.0 solo aportan commits concretos, que entran por el ciclo de tareas con atribución: "Based on <repo> commit <sha> by <author>" en el mensaje, más una fila en SOURCE_PROVENANCE.
- **Alternativas rechazadas:**
  - hhubb22 como base: Qt 5 y Windows sin validar (§17, R60);
  - upstream `master`: su código está borrado y el repo, archivado.

**B4. `docs/next/ADR-0002-stack.md`:** Accepted, 2026-12-02. Cada decisión con su estado (ya, o la fase en que entra) y su motivo, citando §9, §17.2 y §24.3:
- Qt 6.12.1 LTS y C++20 ya;
- CMake ≥ 3.25 con presets, sin fijar 4.5.1;
- protobuf 3.21.12 hasta S3, porque la 36.x quita `cc_generic_services`;
- QJSEngine hasta S2 (QuickJS-NG 0.18 con sandbox);
- Qt Test + CTest en lugar de Catch2;
- `qDebug`/`QLoggingCategory` en lugar de spdlog;
- `QJsonDocument` en lugar de nlohmann;
- libpcap de la distro en Linux y Npcap SDK 1.17 en Windows;
- núcleo de captura en Rust en la Fase 2;
- versiones `1.3.0-custom.N`.

**B5. `docs/next/FINDINGS-1.3.0.md`:** F-01…F-17 y las 12 filas de §25.5. Cada una con:
- el hallazgo en una línea;
- el estado (fixed, partial u open);
- la evidencia `ruta:línea` verificada ahora;
- dónde se corrigió (OST y commit);
- lo que queda y su fase:
  - F-02, F-06 y F-17: Fase 2;
  - F-08, F-11 y F-12: Fase 3;
  - F-13 y F-14: Fase 3/4;
  - F-15: S2.

**B6. `docs/next/ARCHITECTURE.md`:**
- **Procesos:** `ostinato` (GUI) y `drone` (agente).
- **Targets de CMake:** con sus `ruta:línea` y quién enlaza a quién.
- **Flujo de datos:** GUI ↔ RPC protobuf por TCP 7878 ↔ drone ↔ pcap/Npcap.
- **Ruta de TX:** de los streams a la lista de paquetes y a `PcapTxThread`.
- **Ruta de RX y estadísticas.**
- **Formatos de archivo:** `.ossn`/`.ostm` en protobuf, importar y exportar PCAP, PDML con TShark.
- **Hilos:** los `QThread`.
- **Invariantes de CLAUDE.md:** `statsDock`, versión del layout.
- **Decisiones:** enlaces a los ADR.
- **Diagramas.**

**B7. `docs/next/SECURITY_MODEL.md`:**
- **Superficie de ataque:** tabla de entradas:
  - RPC;
  - archivos nativos;
  - PCAP;
  - PDML/TShark;
  - gzip;
  - paquetes recibidos (firma, ARP);
  - userscripts;
  - `drone.ini`.

  Cada una con los límites que ya se aplican (y el OST que los puso) y lo que falta, con su fase.
- **Encabezados de §16.2:** permisos, roles, TLS, rate limit, allowlist de interfaces, audit log y límites de parser. Se dice qué existe (casi nada) y cuándo llega (Fase 4: AUT-007, SEC-001…006; S2: SEC-004).
- **Guía de operación:**
  - drone sin autenticación;
  - red aislada;
  - cómo fijar la dirección de escucha (comprobar de dónde lee drone `appSettings`: `drone.ini` portable o registro, y escribirlo exacto);
  - una dirección no válida vuelve a `Any` (hallazgo nuevo, `server/drone.cpp:69-73`).
- **Privilegios:** Npcap en Windows (opción de solo administradores), y en Linux `CAP_NET_RAW` o root.

**B8. `docs/next/README.md`:** índice de los documentos, con una línea cada uno. Se cita la sección de §16.2 a la que responde cada documento y se nombran los que llegan en fases futuras: `FFI_CONTRACT`, `CAPTURE_FORMAT_SUPPORT`, `IMPORT_COMPATIBILITY_REPORT` y `PERFORMANCE_BASELINE`.

**B9. `.github/pull_request_template.md`:** resumen, brief `OST-NNN`, riesgo, "How tested" (comandos y resultados reales), y casillas G1-G8:
- **G1 Source:** procedencia y atribución de código externo con el SHA de upstream.
- **G2 Build:** presets `msvc-release` y de Linux limpios; CI verde.
- **G3 Test:** ctest, tests nuevos para los cambios de comportamiento, y fixtures de sesión/stream si se tocan los formatos.
- **G4 Safety:** job de ASan/UBSan verde, límites en las entradas externas, sin secretos ni datos personales.
- **G5 Performance:** solo si se toca una ruta crítica; si no, N/A con el motivo.
- **G6 Docs:** CLAUDE.md, README y `docs/next/` al día.
- **G7 License:** licencia de las dependencias nuevas, SBOM regenerado y avisos.
- **G8 Review:** veredicto de la revisión de Opus, y un ADR si cambian la arquitectura o un contrato.

En inglés y con ASCII.

**B10. README:**
- tras la línea 1, los badges de `windows.yml` y `linux.yml` (`?branch=main`, enlazando a la página de cada workflow);
- en "Use", tras la tabla, un aviso: drone acepta conexiones de cualquier host sin autenticación, así que solo debe usarse en una red de confianza y aislada; cómo limitar la dirección de escucha (exacto, según B7); y que una dirección no válida escucha en todas;
- en "Building from source", un párrafo "Linux": se compila y se prueba en la CI con Ubuntu 24.04 (GCC 13, Clang 18, ASan/UBSan), con los presets `linux-*` y el script de Qt, sin paquete de distribución.

**B11. CLAUDE.md:**
- `:7`: el primer commit es el árbol de upstream 1.3.0 más cambios locales anteriores (ver `docs/next/SOURCE_PROVENANCE.md`);
- en "Project structure": línea de `docs/next/`, `packaging/` con `make_sbom.py` y `.github/` con la plantilla de PR.

## Alcance permitido
- **Crear:**
  - `packaging/make_sbom.py`;
  - `docs/next/*.md` (los 9 de arriba más `README.md`);
  - `docs/next/sbom/ostinato.spdx.json`;
  - `.github/pull_request_template.md`.
- **Modificar:**
  - `packaging/make_release.py` (A2);
  - `README.md` (A6, B10);
  - `CLAUDE.md` (A7, B11).
- **Scripts de comprobación:** en `<scratchpad>/ost010/`, nunca en el repo.
- **Distribución:** `cmake --install out/build/msvc-release --prefix <scratchpad>/ost010/dist`, después de `cmake --build --preset msvc-release`.
- ASCII y LF en todo lo tocado.

## Fuera de alcance
- Código del producto (C++, `.proto`, CMake), `vcpkg.json` y los workflows.
- Traer commits de upstream o hhubb22.
- Descargar nada: los textos de licencia de los temas, etc., quedan como follow-up en DEPENDENCIES.
- Instalar herramientas (validadores SPDX como `spdx-tools`).
- Publicar un release, tag o paquete.
- Tocar `D:\Proyectos\ostinato-1.3.0\out\ostinato-windows` (archivos del usuario).
- Commit, push y la entrada del log: los hace Opus.

## Interfaces y compatibilidad
- **`make_release.py`:** la CLI cambia, porque `--qt-prefix` y `--vcpkg-installed` pasan a ser obligatorios. El README y CLAUDE.md se actualizan a la vez. El zip y el nupkg no cambian.
- **C++/Qt, protobuf, sesiones, PCAP, Windows y Linux:** sin cambios.

## Dependencias y licencia
- Ninguna dependencia nueva (biblioteca estándar de Python).
- El SBOM describe las licencias existentes; no cambia ninguna.

## Tests
No hay tests de C++: no se toca el producto. La verificación:
1. **Build y ctest:**
   - desde la developer shell, `cmake --build --preset msvc-release` y `ctest --preset msvc-release --timeout 60` (18/18, como prueba de que nada cambió);
   - después, `cmake --install` con `--prefix` en el scratchpad.
2. **Determinismo del SBOM:** `make_sbom.py` dos veces con el mismo `--created`, y el mismo SHA-256 en las dos salidas.
3. **Comprobación del SPDX** con un script del scratchpad, ejecutado con `python -I`:
   - el JSON carga;
   - los `SPDXID` son únicos;
   - cada relación apunta a un elemento definido o a un `DocumentRef-x` declarado;
   - cada `LicenseRef` usado está definido;
   - `packageVerificationCode` recalculado coincide;
   - cada archivo de la distribución aparece una sola vez;
   - todos los archivos de Qt casan por SHA1;
   - los SHA1 de las `externalDocumentRefs` recalculados coinciden;
   - recuento de paquetes, archivos y relaciones.
4. **`make_release.py`** a `<scratchpad>/ost010/release`:
   - 3 líneas en `SHA256SUMS`;
   - `sha256sum -c SHA256SUMS` desde ese directorio (Git Bash) da `OK`;
   - el zip y el nupkg tienen tantos archivos como `dist_files()`;
   - también con `python -I packaging/make_release.py ...`.
5. **Evidencias de los documentos** con un script del scratchpad:
   - cada `ruta:línea` citada en `docs/next/*.md` existe y la línea no pasa del final del archivo;
   - cada enlace relativo resuelve;
   - número de citas comprobadas.
6. **Higiene:**
   - `git diff --check`;
   - 0 CR y 0 bytes > 127 en lo tocado;
   - las líneas nuevas no contienen rutas personales (`C:\Users`, `/home/`, `D:\Proyectos`), correos ni nombres de usuario locales;
   - `git status --short` solo con los archivos del alcance.

## Criterios de aceptación
- [ ] `make_sbom.py` genera un SPDX 2.3 determinista, y el script de comprobación pasa sin errores. Todos los archivos de Qt casan por SHA1 con el SBOM de Qt 6.12.1.
- [ ] `make_release.py` escribe el SPDX y `SHA256SUMS` con 3 entradas, también con `python -I`. El zip y el nupkg no cambian de contenido.
- [ ] Los 9 documentos, el índice y la plantilla de PR existen, en inglés y ASCII, con evidencia `ruta:línea` comprobada por script.
- [ ] REPOSITORY_DIFF clasifica los 60 commits (15 + 45), con recuentos.
- [ ] FINDINGS cubre F-01…F-17 y las 12 filas de §25.5, cada una con su estado y su fase.
- [ ] README y CLAUDE.md al día, incluido el primer commit en `CLAUDE.md:7`.
- [ ] ctest 18/18 tras el build.
- [ ] Solo los archivos del alcance; sin datos personales; sin commit ni push.

## Decisiones durante la ejecución
- **Parte A, ronda 1: BLOCKED.** Ninguno de los 16 archivos de Qt de la distribución casaba por SHA1 con el SBOM de Qt 6.12.1. El `Qt6Core.dll` de la distribución es idéntico al del kit (SHA1 `732a7bc5...cb31`), pero el SBOM lista `b6444e10...5e80`.
- **Causa** (comprobada por Opus con un script de solo lectura): los DLL del kit están firmados con Authenticode, y el SBOM de Qt da el hash del binario antes de la firma. Se recupera exactamente el SHA1 del SBOM con tres pasos:
  - quitar la tabla de certificados, que ocupa hasta el final del archivo;
  - poner a cero la entrada de seguridad del data directory (índice 4);
  - poner a cero el CheckSum de la cabecera opcional.

  Comprobado en `Qt6Core.dll` (`b6444e10...5e80`), `qwindows.dll` (`0236b4fa...e0f5`) y `qschannelbackend.dll` (`288e4d71...98cf`).
- **Decisión de Opus:** un archivo de Qt casa si su SHA1 es igual al del SBOM, o si lo es tras esa transformación exacta, y siempre que el certificado termine al final del archivo. Si no, sigue siendo error.
  - El `comment` de cada archivo dice cómo casó.
  - `Get-AuthenticodeSignature` de los 16 archivos va al informe y a DEPENDENCIES.md.
- **Corrección del brief:** `client/themedlogo.h` no existe; la cabecera GPL se toma de `client/applymsg.h:3-9`.
  - La licencia `GPL-3.0-or-later` va como constante en `make_sbom.py`, con un comentario que cita esa cabecera.
  - En ejecución solo se leen las dos fuentes de hashes (`client/CMakeLists.txt`, `install-npcap-sdk.ps1`).
- **Revisión de Opus de la Parte A, ronda 1: FAIL** por correcciones pequeñas. El diseño, la regla de la firma y las verificaciones están bien.
  - Cabecera de `make_sbom.py`: debe ser la de los archivos nuevos del port (`client/richtexticon.h:1-16`).
  - **Temas qds:** sí tienen atribución (`client/themes/qds-dark.qss:10` y `:2213`, "QDarkStyleSheet v3.0.2"); el scout se equivocó.
    - Versión 3.0.2.
    - Se quita la URL del sitio, que no está en el repo.
  - **`make_release.py`:** valida el SBOM (`build_sbom`) antes de escribir el zip y el nupkg, para no dejar un release a medias.
  - **DEPENDENCIES:**
    - la fila de Qt nombra los 6 módulos que se distribuyen (Xml y Test se buscan pero no se instalan);
    - los avisos de Qt (LGPL-3.0) y de protobuf (BSD-3-Clause) pasan a filas propias de "License gaps";
    - el de protobuf se puede instalar sin descarga (`vcpkg_installed/.../share/protobuf/copyright`).
  - **Alcance ampliado por Opus:** el paso 1 de "Releasing" del README deja de mandar borrar `out\ostinato-windows`.
    - Ahora instala la distribución limpia con `--prefix` en un directorio nuevo, como RELEASE_CHECKLIST y la regla de CLAUDE.md.
    - CLAUDE.md "Release" lo dice en una frase.
- **Revisión de Opus de la Parte A, ronda 2: PASS.** Opus revisó el diff y lo comprobó por su cuenta:
  - **Regeneración del SBOM:** `make_sbom.py` con los mismos parámetros da `bfd1b176a258171d77f22170bb5013e85abbd5017b72a695f6bd51d623e2fe51`, idéntico a `docs/next/sbom/ostinato.spdx.json`.
  - **Comprobación propia** (`<scratchpad>/ost010/opus_check_spdx.py`): `OK`.
    - 10 paquetes, 46 archivos y 47 relaciones (16 `DYNAMIC_LINK` a Qt, 2 `STATIC_LINK`, 25 `CONTAINS`, más `DESCRIBES`, `DESCENDANT_OF`, `BUILD_DEPENDENCY_OF` y `DEPENDS_ON`).
    - Los SHA1/SHA256 de los 46 archivos casan con la distribución instalada, y el código de verificación también.
    - Los 3 `DocumentRef` resuelven a los SBOM de Qt, con su SHA1, y sus paquetes existen.
    - Sin `LicenseRef` indefinidas.
  - **Informe del implementer:**
    - `make_release.py` con `--qt-prefix` inexistente sale con código 1 sin crear el directorio de salida;
    - con `python -I` también funciona;
    - `check_docs.py` da 43 citas comprobadas y 0 fallos.
  - **Higiene:** `git diff --check` limpio; sin rutas personales, correos ni nombres de usuario en `docs/next/` ni en `make_sbom.py`.
- **Parte B, ronda 1:** el implementer creó los documentos B1-B4 y B6-B9 y editó el README (B10) y CLAUDE.md (B11).
  - **FINDINGS:** no pudo crear `docs/next/FINDINGS-1.3.0.md`. La herramienta Write de los subagentes rechaza los "report files", y no la esquivó con la shell. Devolvió el texto completo, y Opus escribió el archivo con encabezados de tabla y lo verificó cita por cita (`<scratchpad>/ost010/opus_cites.py`). Corrigió dos citas: F-01, con el mensaje en `:554-557`, y F-08, porque `CLOCK_MONOTONIC` solo se usa en Linux con `USE_NSEC_TIMESTAMP`.
  - **Correcciones del implementer a las pistas del scout:**
    - `loopDelay_` es `quint64`; solo `usecDelay_` es `long`.
    - Hay 6 archivos que solo cambian de modo, más un archivo vacío añadido.
    - Los iconos son 174, de los que 173 tienen contenido.
    - `StreamFileFormat::cancel()` sí tiene llamadores.
    - `pbrpcchannel.cpp` está en `rpc/`.
    - awk y diff también son procesos externos.
    - `common/sign.cpp:257-345`.
  - **Hallazgo nuevo:** el drone local que arranca la GUI (`client/mainwindow.cpp:78-102`, sin argumentos) también escucha en todas las interfaces. Fuera del modo portable, la configuración de drone es un INI en `%APPDATA%\Ostinato\`, no el registro (`server/drone_main.cpp:106-118`).
- **Revisión de Opus de la Parte B, ronda 1: FAIL** por correcciones acotadas. Opus volcó el texto de las 235 líneas citadas en los documentos; las citas de procedencia, del diff de repositorios, de arquitectura y de seguridad son correctas.
  - **Plantilla de PR:** los gates no siguen B9 ni el Plan §32.4 (G1 Source … G8 Review, sin G5 Performance).
  - **SECURITY_MODEL:** faltan los controles de §16.2, la fila del parser de firma y la de `drone.ini`.
  - **ARCHITECTURE:** faltan los enlaces a los ADR.
  - **README:**
    - el aviso no dice dónde está `drone.ini` ni que una dirección no válida escucha en todas las interfaces;
    - la línea "Portable mode" dice "registry" también para drone;
    - Linux también necesita `CAP_NET_ADMIN`.
  - **ADR-0002:** cita `README.md:38` y `README.md:17`, desplazadas por los badges.
  - **REPOSITORY_DIFF:** la fecha es la de autor (9 commits de 2022 entraron en 2023-11-16).
  - **SOURCE_PROVENANCE:** una frase repetida.
- **Revisión de Opus de la Parte B, ronda 2: PASS.** Las 7 correcciones están aplicadas:
  - la plantilla con G1 Source … G8 Review de §32.4;
  - los controles de §16.2 con los IDs de la sección 27 (AUT-007, SEC-001, SEC-002, SEC-004, SEC-005);
  - las filas del parser de firma y de `drone.ini`;
  - los enlaces a los ADR;
  - en el README, dónde está `drone.ini`, lo que pasa con una dirección no válida, el modo portable sin el registro para drone y `CAP_NET_ADMIN`.

  Opus corrigió dos cosas más: una frase obsoleta de SECURITY_MODEL (el README ya menciona los privilegios de Linux) y la cita `README.md:108` → `:114` de DEPENDENCIES, que se desplazó con las ediciones de la Parte B.
  - **Comprobado por Opus:**
    - `check_docs.py` sobre `docs/next/*.md`: `checked 288 bad 0`;
    - `opus_cites.py`: el texto de las 278 citas corresponde a lo afirmado;
    - filas: REPOSITORY_DIFF 60, FINDINGS 17 F y 12 R;
    - 0 CR y 0 bytes > 127 en los archivos nuevos; el único byte no ASCII de las líneas añadidas son los guiones largos que ya tenía `CLAUDE.md:7`;
    - `git diff --check` limpio;
    - sin rutas personales ni correos.

## Riesgos y rollback
- **Un DLL de Qt no casa con su SBOM:** se para y se informa con la ruta y los dos SHA1. Puede ser un windeployqt que copia otra versión.
- **El SBOM de Qt no lista algún plugin:** se informa. Opus decide si se trata como archivo sin correspondencia documentado.
- **Un `ruta:línea` del scout es incorrecto:** se corrige con lo que se ve y se anota en el informe.
- **Licencias sin verificar:** nunca se escribe una licencia que no esté en el repo o en un SBOM. Va `NOASSERTION` y "not verified".
- **Rollback:**
  - antes del commit: `git restore` de `make_release.py`, `README.md` y `CLAUDE.md`, y borrar los archivos nuevos;
  - después: `git revert`.

## Aprobaciones
- Tarea: "Sí, OST-010" (usuario, 2026-12-04).
- Descarga: "Sí, clona los dos (Recomendado)". Opus clonó en desnudo pstavirs/ostinato y hhubb22/ostinato en `out/audit/ostinato-upstream.git` (ignorado por git).
- Idioma de `docs/next/` y de la plantilla de PR: "Inglés (Recomendado)".
- Aprobación para el implementer: no hace falta (riesgo medio, sin descargas, dependencias, `sudo`, red ni push).
- Push: más adelante, con aprobación aparte.
- Revisión de Opus: PASS (Parte A en la ronda 2, Parte B en la ronda 2).
