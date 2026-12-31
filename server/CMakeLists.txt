# Drone traffic agent.

add_library(ostpcap INTERFACE)
if(WIN32)
    # Npcap SDK (headers + import libraries). wpcap.dll/Packet.dll are
    # delay-loaded so drone_main.cpp can point the loader at System32\Npcap
    # before the first pcap call (old WinPcap DLLs may still sit in System32).
    set(NPCAP_SDK_DIR "" CACHE PATH "Npcap SDK root (contains Include/ and Lib/x64/)")
    find_path(NPCAP_INCLUDE_DIR pcap.h
        PATHS ${NPCAP_SDK_DIR}/Include NO_DEFAULT_PATH REQUIRED)
    find_library(NPCAP_WPCAP_LIBRARY wpcap
        PATHS ${NPCAP_SDK_DIR}/Lib/x64 NO_DEFAULT_PATH REQUIRED)
    find_library(NPCAP_PACKET_LIBRARY Packet
        PATHS ${NPCAP_SDK_DIR}/Lib/x64 NO_DEFAULT_PATH REQUIRED)

    target_include_directories(ostpcap INTERFACE ${NPCAP_INCLUDE_DIR})
    target_compile_definitions(ostpcap INTERFACE HAVE_REMOTE WPCAP)
    target_link_libraries(ostpcap INTERFACE
        ${NPCAP_WPCAP_LIBRARY} ${NPCAP_PACKET_LIBRARY} delayimp)
    target_link_options(ostpcap INTERFACE /DELAYLOAD:wpcap.dll /DELAYLOAD:Packet.dll)
else()
    # libpcap (libpcap-dev)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(PCAP REQUIRED IMPORTED_TARGET libpcap)
    target_link_libraries(ostpcap INTERFACE PkgConfig::PCAP)
endif()

file(GLOB DRONE_HEADERS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.h)

# Console application (no WIN32), like CONFIG += console
qt_add_executable(drone
    ${DRONE_HEADERS}
    devicemanager.cpp
    device.cpp
    emuldevice.cpp
    drone_main.cpp
    drone.cpp
    portmanager.cpp
    abstractport.cpp
    pcapport.cpp
    pcapbackend.cpp
    pcapsession.cpp
    pcaptransmitter.cpp
    pcaprxstats.cpp
    pcaptxstats.cpp
    packetlistmemory.cpp
    pcaptxthread.cpp
    pcaptxttagstats.cpp
    bsdhostdevice.cpp
    bsdport.cpp
    linuxhostdevice.cpp
    linuxport.cpp
    linuxutils.cpp
    params.cpp
    safetypolicy.cpp
    streamtiming.cpp
    turbo.cpp
    winhostdevice.cpp
    winpcapport.cpp
    myservice.cpp
    pcapextra.cpp
    packetbuffer.cpp
    externaljob.cpp
    jobstore.cpp
    leasetable.cpp
    nicinventory.cpp
    engines/engineport.cpp
    engines/enginescript.cpp
    engines/moongen.cpp
    engines/scriptbackend.cpp
    engines/trexstl.cpp
    engines/trexastf.cpp
)
target_include_directories(drone PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(drone PRIVATE
    ostproto
    pbrpc
    ostversion
    ostpcap
    Qt6::Network
    Qt6::Xml
    )

# The scripts of the external engines, next to drone as in the distribution
configure_file(engines/trex/ost_trex_run.py
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/engines/trex/ost_trex_run.py COPYONLY)
# COPYONLY: drone fills in its @marks@, not CMake
configure_file(engines/moongen/ost_moongen.lua.in
    ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/engines/moongen/ost_moongen.lua.in COPYONLY)

if(WIN32)
    # drone.rc refers to the icon as ../client/icons/logo.ico
    target_sources(drone PRIVATE drone.rc)
    target_compile_definitions(drone PRIVATE
        WIN32_LEAN_AND_MEAN NTDDI_VERSION=0x0A000000 _WIN32_WINNT=0x0A00)
    target_link_libraries(drone PRIVATE iphlpapi)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # libnl-3 and libnl-route-3 (libnl-3-dev, libnl-route-3-dev)
    pkg_check_modules(LIBNL REQUIRED IMPORTED_TARGET libnl-3.0 libnl-route-3.0)
    target_link_libraries(drone PRIVATE PkgConfig::LIBNL)

    # 64-bit interface counters (IFLA_STATS64), as upstream's drone.pro tested
    include(CheckCXXSourceCompiles)
    check_cxx_source_compiles("
        #include <sys/socket.h>
        #include <linux/if_link.h>
        int main() { struct rtnl_link_stats64 s; return IFLA_STATS64 + (int)sizeof(s); }"
        HAVE_IFLA_STATS64)
    if(HAVE_IFLA_STATS64)
        target_compile_definitions(drone PRIVATE HAVE_IFLA_STATS64)
    endif()
endif()
