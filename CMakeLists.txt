cmake_minimum_required(VERSION 3.25)

project(ostinato VERSION 1.3.0 LANGUAGES CXX)

set(OSTINATO_REVISION "custom@" CACHE STRING "Revision string embedded in the binaries")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets Network Xml Svg Qml Core5Compat Test)
find_package(protobuf CONFIG REQUIRED)

# AUTOMOC/AUTOUIC on, GNUInstallDirs, Qt policies
qt_standard_project_setup()

if(MSVC)
    add_compile_options(/permissive- /Zc:__cplusplus /utf-8)
    add_compile_definitions(NOMINMAX _CRT_SECURE_NO_WARNINGS)
endif()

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
