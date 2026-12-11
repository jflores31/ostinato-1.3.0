# Rust (rust/): builds the ost-ffi crate with Corrosion and its CXX bridge as
# the STATIC library ostcapture_ffi. Included from the top CMakeLists.txt.
#
#   #include "ostcapture_ffi/lib.h"   the bridge's header
#   #include "rust/cxx.h"             CXX's runtime header
#
# Needs rustup (or the toolchain of rust-toolchain.toml) in PATH.

include(FetchContent)

# The toolchain comes from the channel of rust-toolchain.toml, the file the CI
# and rustup read too. A normal variable: FindRust copies it into the cache
# (FindRust.cmake), so a channel change is never hidden by an old cache entry.
file(STRINGS "${PROJECT_SOURCE_DIR}/rust-toolchain.toml" _ost_rust_channel_line
     REGEX "^channel[ \t]*=[ \t]*\"[^\"]+\"")
if(NOT _ost_rust_channel_line MATCHES "\"([^\"]+)\"")
    message(FATAL_ERROR "No channel found in ${PROJECT_SOURCE_DIR}/rust-toolchain.toml")
endif()
set(Rust_TOOLCHAIN "${CMAKE_MATCH_1}")
unset(_ost_rust_channel_line)

FetchContent_Declare(Corrosion
    URL https://github.com/corrosion-rs/corrosion/archive/refs/tags/v0.6.1.tar.gz
    URL_HASH SHA256=e9e95b1ee2bad52681f347993fb1a5af5cce458c5ce8a2636c9e476e4babf8e3
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(Corrosion)

corrosion_import_crate(
    MANIFEST_PATH "${PROJECT_SOURCE_DIR}/rust/Cargo.toml"
    CRATES ost-ffi
    CRATE_TYPES staticlib
    LOCKED)

# corrosion_add_cxxbridge, not cxx-build in a build.rs: cargo's target
# directory under Corrosion has a hash in its name, and cxx-build only copies
# its headers there as a debugging convenience. This one generates them at a
# stable path (<build>/corrosion_generated/cxxbridge/ostcapture_ffi/include)
# and compiles the bridge's C++ in this directory, with the project's flags.
corrosion_add_cxxbridge(ostcapture_ffi CRATE ost_ffi FILES lib.rs)

# The crate's C++ (cxx.cc of the cxx crate) is compiled by the cc crate, which
# picks /MD even in Debug: without this it would clash with the /MDd of the
# rest of the project (LNK2038).
if(MSVC AND CMAKE_BUILD_TYPE STREQUAL "Debug")
    corrosion_set_env_vars(ost_ffi "CFLAGS=-MDd" "CXXFLAGS=-MDd")
endif()
