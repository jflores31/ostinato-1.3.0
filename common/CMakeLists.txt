# Version strings shared by client, drone and tests.
configure_file(version.cpp.in ${CMAKE_CURRENT_BINARY_DIR}/version.cpp @ONLY)
add_library(ostversion STATIC version.h ${CMAKE_CURRENT_BINARY_DIR}/version.cpp)
target_include_directories(ostversion PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# Protocol library (ostproto) and protocol GUI library (ostprotogui).
# Generated *.pb.h/*.pb.cc land in this directory's binary dir, which is
# exported as a PUBLIC include path so that '#include "protocol.pb.h"'
# keeps working everywhere.

set(OSTPROTO_PROTOS
    protocol.proto
    emulproto.proto
    mac.proto
    payload.proto
    eth2.proto
    dot3.proto
    llc.proto
    snap.proto
    dot2llc.proto
    dot2snap.proto
    vlan.proto
    svlan.proto
    vlanstack.proto
    stp.proto
    arp.proto
    ip4.proto
    ip6.proto
    ip6over4.proto
    ip4over6.proto
    ip4over4.proto
    ip6over6.proto
    gre.proto
    icmp.proto
    gmp.proto
    igmp.proto
    mld.proto
    tcp.proto
    udp.proto
    textproto.proto
    userscript.proto
    hexdump.proto
    sample.proto
    sign.proto
)

add_library(ostproto STATIC
    ${OSTPROTO_PROTOS}
    abstractprotocol.h
    comboprotocol.h
    protocolmanager.h
    protocollist.h
    protocollistiterator.h
    streambase.h
    streamrandom.h
    mac.h
    vlan.h
    svlan.h
    vlanstack.h
    eth2.h
    dot3.h
    llc.h
    dot2llc.h
    snap.h
    dot2snap.h
    arp.h
    ip4.h
    ip6.h
    ip4over4.h
    ip4over6.h
    ip6over4.h
    ip6over6.h
    gmp.h
    gre.h
    icmp.h
    igmp.h
    mld.h
    tcp.h
    udp.h
    textproto.h
    hexdump.h
    payload.h
    sample.h
    sign.h
    userscript.h
    enginecapabilities.h
    ratelayers.h
    scenario.h
    auditlog.h
    abstractprotocol.cpp
    astfprofile.h
    astfprofile.cpp
    auditlog.cpp
    crc32c.cpp
    enginecapabilities.cpp
    scenario.cpp
    protocolmanager.cpp
    protocollist.cpp
    protocollistiterator.cpp
    streambase.cpp
    mac.cpp
    vlan.cpp
    svlan.cpp
    eth2.cpp
    dot3.cpp
    llc.cpp
    snap.cpp
    stp.cpp
    arp.cpp
    ip4.cpp
    ip6.cpp
    gmp.cpp
    gre.cpp
    icmp.cpp
    igmp.cpp
    mld.cpp
    tcp.cpp
    udp.cpp
    textproto.cpp
    hexdump.cpp
    packet.cpp
    payload.cpp
    sample.cpp
    sign.cpp
    userscript.cpp
)
protobuf_generate(TARGET ostproto LANGUAGE cpp
    IMPORT_DIRS ${CMAKE_CURRENT_SOURCE_DIR}
    PROTOC_OUT_DIR ${CMAKE_CURRENT_BINARY_DIR})
target_include_directories(ostproto PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(ostproto PUBLIC
    protobuf::libprotobuf
    Qt6::Core
    Qt6::Network
    Qt6::Xml
    )
# The engine of the user scripts: only userscript.cpp includes quickjs.h
target_link_libraries(ostproto PRIVATE ostquickjs)

add_library(ostprotogui STATIC
    fileformat.proto
    pcapfileimport.ui
    mac.ui
    vlan.ui
    eth2.ui
    dot3.ui
    llc.ui
    snap.ui
    stp.ui
    arp.ui
    ip4.ui
    ip6.ui
    gmp.ui
    gre.ui
    icmp.ui
    tcp.ui
    udp.ui
    textproto.ui
    tosdscp.ui
    hexdump.ui
    payload.ui
    sample.ui
    sign.ui
    userscript.ui
    ostprotolib.h
    ipv4addressdelegate.h
    ipv6addressdelegate.h
    nativefileformat.h
    ossnfileformat.h
    ostmfileformat.h
    pcapfileformat.h
    pdmlfileformat.h
    pythonfileformat.h
    pdmlprotocol.h
    pdmlprotocols.h
    pdmlreader.h
    sessionfileformat.h
    streamfileformat.h
    spinboxdelegate.h
    tosdscp.h
    abstractprotocolconfig.h
    comboprotocolconfig.h
    protocolwidgetfactory.h
    macconfig.h
    vlanconfig.h
    svlanconfig.h
    vlanstackconfig.h
    eth2config.h
    dot3config.h
    llcconfig.h
    dot2llcconfig.h
    snapconfig.h
    dot2snapconfig.h
    stpconfig.h
    arpconfig.h
    ip4config.h
    ip6config.h
    ip4over4config.h
    gmpconfig.h
    greconfig.h
    icmpconfig.h
    igmpconfig.h
    mldconfig.h
    tcpconfig.h
    udpconfig.h
    textprotoconfig.h
    hexdumpconfig.h
    payloadconfig.h
    sampleconfig.h
    signconfig.h
    userscriptconfig.h
    ostprotolib.cpp
    nativefileformat.cpp
    ossnfileformat.cpp
    ostmfileformat.cpp
    pcapfileformat.cpp
    pdmlfileformat.cpp
    pythonfileformat.cpp
    pdmlprotocol.cpp
    pdmlprotocols.cpp
    pdmlreader.cpp
    sessionfileformat.cpp
    streamfileformat.cpp
    spinboxdelegate.cpp
    tosdscp.cpp
    protocolwidgetfactory.cpp
    macconfig.cpp
    vlanconfig.cpp
    eth2config.cpp
    dot3config.cpp
    llcconfig.cpp
    snapconfig.cpp
    stpconfig.cpp
    arpconfig.cpp
    ip4config.cpp
    ip6config.cpp
    gmpconfig.cpp
    greconfig.cpp
    icmpconfig.cpp
    igmpconfig.cpp
    mldconfig.cpp
    tcpconfig.cpp
    udpconfig.cpp
    textprotoconfig.cpp
    hexdumpconfig.cpp
    payloadconfig.cpp
    sampleconfig.cpp
    signconfig.cpp
    userscriptconfig.cpp
    vlanpdml.cpp
    svlanpdml.cpp
    stppdml.cpp
    eth2pdml.cpp
    llcpdml.cpp
    arppdml.cpp
    ip4pdml.cpp
    ip6pdml.cpp
    grepdml.cpp
    icmppdml.cpp
    icmp6pdml.cpp
    igmppdml.cpp
    mldpdml.cpp
    tcppdml.cpp
    udppdml.cpp
    textprotopdml.cpp
    samplepdml.cpp
    capture/capturetypes.h
    capture/capturetiming.h
    capture/captureimport.h
    capture/captureimport.cpp
    capture/packetsource.h
    capture/packetsource.cpp
    capture/streamlistdiff.h
    capture/streamlistdiff.cpp
    capture/framediff.h
    capture/framediff.cpp
    capture/rustcapturereader.h
    capture/rustcapturereader.cpp
    capture/rustcapturewriter.h
    capture/rustcapturewriter.cpp
)
protobuf_generate(TARGET ostprotogui LANGUAGE cpp
    IMPORT_DIRS ${CMAKE_CURRENT_SOURCE_DIR}
    PROTOC_OUT_DIR ${CMAKE_CURRENT_BINARY_DIR})
target_include_directories(ostprotogui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ostprotogui PUBLIC
    ostproto
    qhexedit2
    Qt6::Widgets
    Qt6::Network
    Qt6::Xml
    )
# The Rust capture reader (cmake/OstRust.cmake). PRIVATE: for a static library
# CMake still links it into whatever links ostprotogui, without exposing the
# generated header. ostinato.exe gets no Rust code until something references it.
target_link_libraries(ostprotogui PRIVATE ostcapture_ffi)
