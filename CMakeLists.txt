cmake_minimum_required(VERSION 3.25)

project(ostinato VERSION 1.3.0 LANGUAGES C CXX)

set(OSTINATO_REVISION "custom@" CACHE STRING "Revision string embedded in the binaries")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.12 REQUIRED COMPONENTS Core Gui Widgets Network Xml Svg Qml Test)
if(WIN32)
    find_package(protobuf CONFIG REQUIRED)
else()
    # Ubuntu's libprotobuf-dev ships no CMake package configuration (only
    # pkg-config files), so use CMake's own FindProtobuf module, which gives
    # protobuf::libprotobuf, protobuf::protoc and protobuf_generate().
    find_package(Protobuf 3.21 REQUIRED)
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

enable_testing()
add_subdirectory(tests)

# Installation (cmake --install): the Windows distribution
#   Ostinato.exe, Drone.exe   launchers of the programs in bin/ (launcher/)
#   bin/                      ostinato.exe, drone.exe, themes/, fonts/, and
#                             the Qt libraries and plugins and the MSVC
#                             runtime they need
# Npcap is not redistributable: drone needs it installed on the computer.
if(WIN32)
    add_subdirectory(launcher)

    install(TARGETS ostinato drone RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    install(FILES COPYING rust/THIRD-PARTY-NOTICES.txt DESTINATION .)
    install(FILES ${OST_QUICKJS_LICENSE_FILE} DESTINATION .
            RENAME LICENSE-QuickJS-NG.txt)

    # windeployqt, with the plugins next to the executables (bin/platforms/
    # and so on: no qt.conf needed). The compiler runtime comes from
    # InstallRequiredSystemLibraries below, as DLLs next to the executables.
    # ostinato links Qt Qml for QJSEngine only (user script protocols), so
    # no Qt Quick, OpenGL fallback, shader compilers, QML debugging or touch
    # plugins: Qt6Qml.dll itself needs just Qt6Core and Qt6Network.
    # qt6_ function, not the versionless macro: a macro would expand
    # ${QT_DEPLOY_BIN_DIR} now, when it is still empty, not at install time.
    qt6_generate_deploy_script(
        TARGET ostinato
        OUTPUT_SCRIPT deploy_script
        CONTENT "
qt_deploy_runtime_dependencies(
    EXECUTABLE \"\${QT_DEPLOY_BIN_DIR}/$<TARGET_FILE_NAME:ostinato>\"
    ADDITIONAL_EXECUTABLES \"\${QT_DEPLOY_BIN_DIR}/$<TARGET_FILE_NAME:drone>\"
    PLUGINS_DIR \"\${QT_DEPLOY_BIN_DIR}\"
    NO_TRANSLATIONS
    NO_COMPILER_RUNTIME
    DEPLOY_TOOL_OPTIONS --no-quick-import --no-opengl-sw
        --no-system-d3d-compiler --no-system-dxc-compiler
        --skip-plugin-types qmltooling,generic
)")
    install(SCRIPT "${deploy_script}")

    set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION "${CMAKE_INSTALL_BINDIR}")
    include(InstallRequiredSystemLibraries)
endif()
