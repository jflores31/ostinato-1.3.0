# QuickJS-NG (user scripts): downloads the pinned release and builds the engine
# as the STATIC library ostquickjs. Included from the top CMakeLists.txt.
#
#   #include "quickjs.h"             the engine's header (only userscript.cpp)
#   OST_QUICKJS_LICENSE_FILE         its LICENSE (MIT), installed with the
#                                    distribution
#
# Only the four engine sources are built: no quickjs-libc (std, os), qjs or
# qjsc, so a script has no way to files, network or processes.
#
# This file is part of "Ostinato"
#
# This is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <http://www.gnu.org/licenses/>

include(FetchContent)

# The SOURCE_SUBDIR does not exist: CMake only downloads and does not run the
# CMakeLists.txt of QuickJS-NG. packaging/make_sbom.py reads the version and
# the hash from here.
FetchContent_Declare(quickjs_ng
    URL https://github.com/quickjs-ng/quickjs/archive/refs/tags/v0.18.0.tar.gz
    URL_HASH SHA256=28bcd89aa3683fd2a946537e5ce3f11cc46b5cbf3383c7561aaef3df5ff9f1dd
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR ost-no-cmake)
FetchContent_MakeAvailable(quickjs_ng)

add_library(ostquickjs STATIC
    ${quickjs_ng_SOURCE_DIR}/quickjs.c
    ${quickjs_ng_SOURCE_DIR}/libregexp.c
    ${quickjs_ng_SOURCE_DIR}/libunicode.c
    ${quickjs_ng_SOURCE_DIR}/dtoa.c)
set_target_properties(ostquickjs PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS ON
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
target_compile_definitions(ostquickjs PRIVATE _GNU_SOURCE)
if(WIN32)
    target_compile_definitions(ostquickjs PRIVATE
        WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0601)
endif()
# Warnings off: it is third-party code, and its own build is not ours
if(MSVC)
    target_compile_options(ostquickjs PRIVATE /experimental:c11atomics /W0)
else()
    target_compile_options(ostquickjs PRIVATE -funsigned-char -w)
endif()
target_include_directories(ostquickjs PUBLIC ${quickjs_ng_SOURCE_DIR})
if(NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(ostquickjs PRIVATE m ${CMAKE_DL_LIBS} Threads::Threads)
endif()

set(OST_QUICKJS_LICENSE_FILE ${quickjs_ng_SOURCE_DIR}/LICENSE)
