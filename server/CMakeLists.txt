# Drone traffic agent (mirrors server/drone.pro).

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

add_library(npcap INTERFACE)
target_include_directories(npcap INTERFACE ${NPCAP_INCLUDE_DIR})
target_compile_definitions(npcap INTERFACE HAVE_REMOTE WPCAP)
target_link_libraries(npcap INTERFACE
    ${NPCAP_WPCAP_LIBRARY} ${NPCAP_PACKET_LIBRARY} delayimp)
target_link_options(npcap INTERFACE /DELAYLOAD:wpcap.dll /DELAYLOAD:Packet.dll)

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
    pcapsession.cpp
    pcaptransmitter.cpp
    pcaprxstats.cpp
    pcaptxstats.cpp
    pcaptxthread.cpp
    pcaptxttagstats.cpp
    bsdhostdevice.cpp
    bsdport.cpp
    linuxhostdevice.cpp
    linuxport.cpp
    linuxutils.cpp
    params.cpp
    streamtiming.cpp
    turbo.cpp
    winhostdevice.cpp
    winpcapport.cpp
    myservice.cpp
    pcapextra.cpp
    packetbuffer.cpp
    drone.rc
)
# drone.rc refers to the icon as ../client/icons/logo.ico
target_include_directories(drone PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(drone PRIVATE
    WIN32_LEAN_AND_MEAN NTDDI_VERSION=0x0A000000 _WIN32_WINNT=0x0A00)
target_link_libraries(drone PRIVATE
    ostproto
    pbrpc
    ostversion
    npcap
    iphlpapi
    Qt6::Network
    Qt6::Xml
    Qt6::Qml
    Qt6::Core5Compat)
