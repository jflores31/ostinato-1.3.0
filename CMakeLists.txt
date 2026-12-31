cmake_minimum_required(VERSION 3.25)

project(ostinato VERSION 1.3.0 LANGUAGES C CXX)

set(OSTINATO_REVISION "custom@" CACHE STRING "Revision string embedded in the binaries")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.12 REQUIRED COMPONENTS Core Gui Widgets Network Xml Svg Test
    HttpServer Sql WebSockets)  # ostinato-controller
# protobuf 36.2 from vcpkg (port 7.36.2), on Windows and on Linux; its CMake
# configuration calls the version 36.2.0
find_package(protobuf CONFIG REQUIRED)
if(NOT protobuf_VERSION VERSION_EQUAL 36.2)
    message(FATAL_ERROR "protobuf 36.2 is required, found ${protobuf_VERSION}: "
                        "the version pinned in vcpkg.json")
endif()

# AUTOMOC/AUTOUIC on, GNUInstallDirs, Qt policies
qt_standard_project_setup()

# Qt sets CMAKE_RUNTIME_OUTPUT_DIRECTORY to CMAKE_BINARY_DIR on Windows only.
# Do the same elsewhere, so the executables, themes/ and fonts/ end up together.
if(NOT CMAKE_RUNTIME_OUTPUT_DIRECTORY)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
endif()

if(MSVC)
    add_compile_options(/permissive- /Zc:__cplusplus /utf-8)
    add_compile_definitions(NOMINMAX _CRT_SECURE_NO_WARNINGS)

    # Ninja keeps the header dependencies of a source from the /showIncludes
    # lines that begin with this prefix, byte for byte. CMake keeps the prefix
    # in UTF-8 and cl writes it in the console code page of the build, so a
    # prefix that is not ASCII (a localized compiler) matches only from a
    # console in UTF-8: from any other, no dependency is recorded and a changed
    # header leaves stale objects behind. VSLANG=1033 (msvc-base preset) gives
    # the English prefix, with the English language pack of Visual Studio.
    if(CMAKE_CXX_CL_SHOWINCLUDES_PREFIX MATCHES "[^ -~]")
        message(WARNING "The /showIncludes prefix of cl, "
                "\"${CMAKE_CXX_CL_SHOWINCLUDES_PREFIX}\", is not ASCII: a build "
                "from a console in another code page records no header "
                "dependencies. Add the English language pack to Visual Studio "
                "and configure again with --fresh (the presets set VSLANG=1033).")
    endif()
endif()

# Rust (rust/): Corrosion and the CXX bridge target ostcapture_ffi. After the
# MSVC options above, so the bridge's C++ gets /permissive- /utf-8 and NOMINMAX.
include(cmake/OstRust.cmake)

# QuickJS-NG (user scripts): the static library ostquickjs, built as C
include(cmake/OstQuickJS.cmake)

add_subdirectory(extra/qhexedit2)
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_subdirectory(extra/modeltest)
endif()
add_subdirectory(rpc)
add_subdirectory(common)
add_subdirectory(client)
add_subdirectory(server)
add_subdirectory(runner)
add_subdirectory(cli)
add_subdirectory(controller)

enable_testing()
add_subdirectory(tests)

# Installation (cmake --install): the Windows distribution
#   Ostinato.exe, Drone.exe   launchers of the programs in bin/ (launcher/)
#   bin/                      ostinato.exe, drone.exe, ostinato-cli.exe,
#                             themes/, fonts/, and the Qt libraries and
#                             plugins and the MSVC runtime they need
# Npcap is not redistributable: drone needs it installed on the computer.
if(WIN32)
    add_subdirectory(launcher)

    install(TARGETS ostinato drone ostinato-cli ostinato-controller
            RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    install(FILES server/engines/trex/ost_trex_run.py
            DESTINATION "${CMAKE_INSTALL_BINDIR}/engines/trex")
    install(FILES server/engines/moongen/ost_moongen.lua.in
            DESTINATION "${CMAKE_INSTALL_BINDIR}/engines/moongen")
    install(FILES COPYING rust/THIRD-PARTY-NOTICES.txt DESTINATION .)
    install(FILES ${OST_QUICKJS_LICENSE_FILE} DESTINATION .
            RENAME LICENSE-QuickJS-NG.txt)
    # The notices of the vcpkg libraries that are linked in (BSD-3-Clause, Apache-2.0)
    foreach(_lib protobuf abseil utf8-range)
        install(FILES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/${_lib}/copyright"
                DESTINATION . RENAME "LICENSE-${_lib}.txt")
    endforeach()

    # windeployqt, with the plugins next to the executables (bin/platforms/
    # and so on: no qt.conf needed). The compiler runtime comes from
    # InstallRequiredSystemLibraries below, as DLLs next to the executables.
    # ostinato is a Qt Widgets application without Qt Quick, so no OpenGL
    # fallback, shader compilers or touch plugins.
    # qt6_ function, not the versionless macro: a macro would expand
    # ${QT_DEPLOY_BIN_DIR} now, when it is still empty, not at install time.
    qt6_generate_deploy_script(
        TARGET ostinato
        OUTPUT_SCRIPT deploy_script
        CONTENT "
qt_deploy_runtime_dependencies(
    EXECUTABLE \"\${QT_DEPLOY_BIN_DIR}/$<TARGET_FILE_NAME:ostinato>\"
    ADDITIONAL_EXECUTABLES \"\${QT_DEPLOY_BIN_DIR}/$<TARGET_FILE_NAME:drone>\"
        \"\${QT_DEPLOY_BIN_DIR}/$<TARGET_FILE_NAME:ostinato-cli>\"
        \"\${QT_DEPLOY_BIN_DIR}/$<TARGET_FILE_NAME:ostinato-controller>\"
    PLUGINS_DIR \"\${QT_DEPLOY_BIN_DIR}\"
    NO_TRANSLATIONS
    NO_COMPILER_RUNTIME
    DEPLOY_TOOL_OPTIONS --no-opengl-sw
        --no-system-d3d-compiler --no-system-dxc-compiler
        --skip-plugin-types generic
        # Of the SQL drivers only SQLite
        --exclude-plugins qsqlibase,qsqlmimer,qsqloci,qsqlodbc,qsqlpsql
)")
    install(SCRIPT "${deploy_script}")

    set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION "${CMAKE_INSTALL_BINDIR}")
    include(InstallRequiredSystemLibraries)
endif()
