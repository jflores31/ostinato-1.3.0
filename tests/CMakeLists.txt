# Qt Test unit tests, one executable per test case, run through CTest.
# On Windows, Qt's bin dir is prepended to PATH so the tests find the Qt DLLs.
# No display: a test that needs one must fail here as it does in the CI.

function(ost_add_test name)
    cmake_parse_arguments(ARG "" "" "SOURCES;LIBS;INCLUDES;ARGS;LABELS" ${ARGN})
    add_executable(${name} ${name}.cpp ${ARG_SOURCES})
    target_include_directories(${name} PRIVATE ${ARG_INCLUDES})
    target_link_libraries(${name} PRIVATE Qt6::Test ${ARG_LIBS})
    if(WIN32)
        # There Qt Test does not write its default format to stdout, and CTest
        # could not tell what failed
        list(APPEND ARG_ARGS -o -,tap)
    endif()
    add_test(NAME ${name} COMMAND ${name} ${ARG_ARGS})
    set_tests_properties(${name} PROPERTIES
        ENVIRONMENT_MODIFICATION
        "PATH=path_list_prepend:${QT6_INSTALL_PREFIX}/bin;DISPLAY=unset:;WAYLAND_DISPLAY=unset:")
    if(ARG_LABELS)
        set_tests_properties(${name} PROPERTIES LABELS "${ARG_LABELS}")
    endif()
endfunction()

ost_add_test(tst_params
    SOURCES ${PROJECT_SOURCE_DIR}/client/params.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/client
    LIBS ostversion Qt6::Core)

ost_add_test(tst_userscript
    SOURCES linkstubs.cpp
    LIBS ostproto ostversion)

ost_add_test(tst_validators
    LIBS ostproto Qt6::Gui)

ost_add_test(tst_macedit
    INCLUDES ${PROJECT_SOURCE_DIR}/common
    LIBS Qt6::Widgets)

ost_add_test(tst_icononlydelegate
    INCLUDES ${PROJECT_SOURCE_DIR}/client
    LIBS Qt6::Widgets)

# Applies the themes built next to the executables by client/themes
ost_add_test(tst_thememanager
    SOURCES ${PROJECT_SOURCE_DIR}/client/thememanager.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/client
    LIBS Qt6::Widgets)
add_dependencies(tst_thememanager ostinato_themes ostinato_fonts)

ost_add_test(tst_streamrandom
    SOURCES linkstubs.cpp
    LIBS ostproto ostversion)

ost_add_test(tst_pcapimport
    SOURCES linkstubs.cpp
    # pcapfileformat.h includes the uic header generated for libostprotogui
    INCLUDES ${PROJECT_SOURCE_DIR}/common
             ${PROJECT_BINARY_DIR}/common/ostprotogui_autogen/include
    LIBS ostprotogui ostproto ostversion Qt6::Widgets)

# Capture corpus (tests/corpus): .expect files and the references of the current importer
ost_add_test(tst_capturecorpus
    SOURCES linkstubs.cpp
    # pcapfileformat.h includes the uic header generated for libostprotogui
    INCLUDES ${PROJECT_SOURCE_DIR}/common
             ${PROJECT_BINARY_DIR}/common/ostprotogui_autogen/include
    LIBS ostprotogui ostproto ostversion Qt6::Widgets)
target_compile_definitions(tst_capturecorpus PRIVATE OST_CORPUS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/corpus")

ost_add_test(tst_sign
    SOURCES linkstubs.cpp
    LIBS ostproto ostversion)

# Header-only Q_OBJECT proxies: listed so AUTOMOC generates their meta objects
ost_add_test(tst_proxyfilters
    SOURCES
        ${PROJECT_SOURCE_DIR}/client/columnfilterproxymodel.h
        ${PROJECT_SOURCE_DIR}/client/portstatsproxymodel.h
        ${PROJECT_SOURCE_DIR}/client/streamstatsfiltermodel.h
    INCLUDES ${PROJECT_SOURCE_DIR}/client
    LIBS Qt6::Gui)

# Connections to signals removed in Qt 6 (widgets created offscreen)
# client/port.cpp logs through client/log.h (appLogs, defined by mainwindow.cpp
# in the application): the tests that build port.cpp get the LogsModel and a
# null appLogs, made at configure time in the build folder
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/applogs_stub.cpp
    CONTENT "#include \"logsmodel.h\"\nLogsModel *appLogs = nullptr;\n"
    NEWLINE_STYLE UNIX)
set(OST_PORT_LOG_SOURCES
    ${PROJECT_SOURCE_DIR}/client/logsmodel.h
    ${PROJECT_SOURCE_DIR}/client/logsmodel.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/applogs_stub.cpp)

ost_add_test(tst_signalconnections
    SOURCES
        ${OST_PORT_LOG_SOURCES}
        # client/stream.cpp provides getDeviceMacAddress() & co., no stubs
        ${PROJECT_SOURCE_DIR}/client/findreplace.h
        ${PROJECT_SOURCE_DIR}/client/findreplace.cpp
        ${PROJECT_SOURCE_DIR}/client/findreplace.ui
        ${PROJECT_SOURCE_DIR}/client/mandatoryfieldsgroup.h
        ${PROJECT_SOURCE_DIR}/client/mandatoryfieldsgroup.cpp
        ${PROJECT_SOURCE_DIR}/client/fieldedit.h
        ${PROJECT_SOURCE_DIR}/client/fieldedit.cpp
        ${PROJECT_SOURCE_DIR}/client/stream.h
        ${PROJECT_SOURCE_DIR}/client/stream.cpp
        ${PROJECT_SOURCE_DIR}/client/devicegroupdialog.h
        ${PROJECT_SOURCE_DIR}/client/devicegroupdialog.cpp
        ${PROJECT_SOURCE_DIR}/client/devicegroupdialog.ui
        ${PROJECT_SOURCE_DIR}/client/port.h
        ${PROJECT_SOURCE_DIR}/client/port.cpp
    # icmpconfig.h includes the uic header generated for libostprotogui
    INCLUDES ${PROJECT_SOURCE_DIR}/client
             ${PROJECT_BINARY_DIR}/common/ostprotogui_autogen/include
    LIBS ostprotogui ostproto pbrpc ostversion Qt6::Widgets)

# Default dock layout: no empty dock tab bar left over the real one
ost_add_test(tst_docklayout
    SOURCES ${PROJECT_SOURCE_DIR}/client/docklayout.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/client
    LIBS Qt6::Widgets)

# Icons in rich text labels smoothly scaled to device pixels
ost_add_test(tst_richtexticon
    SOURCES ${PROJECT_SOURCE_DIR}/client/richtexticon.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/client
    LIBS Qt6::Widgets)

# Success/error text colours: AA contrast on every theme background
ost_add_test(tst_statuscolor
    INCLUDES ${PROJECT_SOURCE_DIR}/common ${PROJECT_SOURCE_DIR}/client
    LIBS Qt6::Widgets)

# Drone's Params (same class name as the client's, separate executable)
ost_add_test(tst_droneparams
    SOURCES
        ${PROJECT_SOURCE_DIR}/server/params.cpp
        ${PROJECT_SOURCE_DIR}/server/pcapextra.cpp
        ${PROJECT_SOURCE_DIR}/server/turbo.cpp
        ${PROJECT_SOURCE_DIR}/server/safetypolicy.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/server ${PROJECT_SOURCE_DIR}/common
             ${PROJECT_SOURCE_DIR}/rpc
    LIBS ostproto ostversion ostpcap Qt6::Core Qt6::Network)
target_compile_definitions(tst_droneparams PRIVATE WIN32_LEAN_AND_MEAN)

# The limits of drone.ini: settings, destinations, rates (server/safetypolicy.*)
ost_add_test(tst_safetypolicy
    SOURCES ${PROJECT_SOURCE_DIR}/server/safetypolicy.cpp linkstubs.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/server ${PROJECT_SOURCE_DIR}/common
    LIBS ostproto ostversion Qt6::Network)

# The log of drone: chain, rotation, limits, lock (common/auditlog.*)
ost_add_test(tst_auditlog LIBS ostproto)

# 64-bit time differences of drone TX loop (server/timestamp.h)
ost_add_test(tst_timestamp
    SOURCES linkstubs.cpp ${PROJECT_SOURCE_DIR}/server/streamtiming.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/server
    LIBS ostproto ostversion)
target_compile_definitions(tst_timestamp PRIVATE WIN32_LEAN_AND_MEAN)

# Histogram of latency and IPDV (server/latencystats.h)
ost_add_test(tst_latencystats
    INCLUDES ${PROJECT_SOURCE_DIR}/server
    LIBS Qt6::Core)

# Pairing of the marked packets of drone (server/streamtiming.cpp)
ost_add_test(tst_streamtiming
    SOURCES linkstubs.cpp ${PROJECT_SOURCE_DIR}/server/streamtiming.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/server
    LIBS ostproto ostversion)
target_compile_definitions(tst_streamtiming PRIVATE WIN32_LEAN_AND_MEAN)

# Failed sends are not counted as sent, T-Tag restored (server/txpacket.h)
ost_add_test(tst_txpacket
    SOURCES linkstubs.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/server
    LIBS ostproto ostversion)

# Port stats column to port group and port, with bounds (client/portstatsdomain.h)
ost_add_test(tst_portstatsdomain
    INCLUDES ${PROJECT_SOURCE_DIR}/client
    LIBS Qt6::Core)

# Bounded parsing of drone's network input (server/emulparse.h, rpc/rpcmsglimit.h)
ost_add_test(tst_netinput
    INCLUDES ${PROJECT_SOURCE_DIR}/server ${PROJECT_SOURCE_DIR}/common
             ${PROJECT_SOURCE_DIR}/rpc)

# Streams with a seed, a weighted length list and modifiers with a list or a
# repetition (common/streamrandom.h, streambase.cpp, abstractprotocol.cpp)
ost_add_test(tst_generation
    SOURCES linkstubs.cpp
    LIBS ostproto ostversion)

# Native files (common/nativefileformat.*) that lie about their size
ost_add_test(tst_nativefile
    SOURCES linkstubs.cpp
    LIBS ostprotogui ostproto ostversion Qt6::Core)

# Capability manifest of an engine, validation of streams against it and life
# cycle of a job (common/enginecapabilities.*, server/trafficbackend.h)
ost_add_test(tst_enginecapabilities
    INCLUDES ${PROJECT_SOURCE_DIR}/server
    LIBS ostproto ostversion)

# Versioned scenario documents (common/scenario.*)
ost_add_test(tst_scenario
    SOURCES linkstubs.cpp
    LIBS ostproto ostversion)
target_compile_definitions(tst_scenario PRIVATE
    OST_SCENARIO_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data/scenarios")

# Sequence numbers of a RX port: window, counters, cap (server/seqtracker.h)
ost_add_test(tst_seqtracker
    INCLUDES ${PROJECT_SOURCE_DIR}/server
    LIBS Qt6::Core)

# Per stream statistics table of the GUI (client/streamstatsmodel.*)
ost_add_test(tst_streamstatsmodel
    SOURCES ${PROJECT_SOURCE_DIR}/client/streamstatsmodel.h
            ${PROJECT_SOURCE_DIR}/client/streamstatsmodel.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/client
    LIBS ostproto ostversion Qt6::Widgets)

# Port reservations of drone, with the clock of the test (server/leasetable.*)
ost_add_test(tst_leasetable
    SOURCES ${PROJECT_SOURCE_DIR}/server/leasetable.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/server
    LIBS Qt6::Core)

# RPC client channel: call timeout, message limit, bounded queue (rpc/pbrpcchannel.cpp)
ost_add_test(tst_pbrpcchannel
    LIBS pbrpc ostproto Qt6::Network)

# RPC server: connection count and lastClientDisconnected() (rpc/rpcserver.cpp)
ost_add_test(tst_rpcserver
    INCLUDES ${PROJECT_SOURCE_DIR}/rpc ${PROJECT_SOURCE_DIR}/server
    LIBS pbrpc ostproto Qt6::Network)

# Optional TLS of the RPC: settings, certificate, modes of drone, pinned fingerprint (rpc/rpctls.*, rpcserver.*, rpcconn.*, pbrpcchannel.*); the certificates of tests/tls are for tests only
ost_add_test(tst_rpctls
    INCLUDES ${PROJECT_SOURCE_DIR}/rpc ${PROJECT_SOURCE_DIR}/server
    LIBS pbrpc ostproto Qt6::Network)
target_compile_definitions(tst_rpctls PRIVATE OST_TLS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tls")

# Optional RPC token: comparison, setting, redaction, version check (rpc/rpctoken.h, server/versioncheck.h)
ost_add_test(tst_rpctoken
    INCLUDES ${PROJECT_SOURCE_DIR}/rpc ${PROJECT_SOURCE_DIR}/server
    LIBS ostprotogui ostproto pbrpc Qt6::Core)

# Token and certificate dialogs, prompt queue and token and TLS stores of the GUI (client/tokendialog.*, certtrustdialog.*, tokenpromptqueue.*, rpctokenstore.h, rpctlsstore.h)
ost_add_test(tst_tokenprompt
    SOURCES
        ${PROJECT_SOURCE_DIR}/client/tokenpromptqueue.h
        ${PROJECT_SOURCE_DIR}/client/tokenpromptqueue.cpp
        ${PROJECT_SOURCE_DIR}/client/tokendialog.h
        ${PROJECT_SOURCE_DIR}/client/tokendialog.cpp
        ${PROJECT_SOURCE_DIR}/client/rpctokenstore.h
        ${PROJECT_SOURCE_DIR}/client/certtrustdialog.h
        ${PROJECT_SOURCE_DIR}/client/certtrustdialog.cpp
        ${PROJECT_SOURCE_DIR}/client/rpctlsstore.h
    INCLUDES ${PROJECT_SOURCE_DIR}/client
    LIBS Qt6::Widgets)

# Packet counts of a stream sent in bursts in 64 bits, T-Tag marker positions (server/packetlistcount.h)
ost_add_test(tst_packetlistcount
    INCLUDES ${PROJECT_SOURCE_DIR}/server
    LIBS Qt6::Core)

# What the interleaved schedule gives each stream (server/schedulereport.h)
ost_add_test(tst_schedulereport
    INCLUDES ${PROJECT_SOURCE_DIR}/server
    LIBS Qt6::Core)

# Memory limit of the packet list of a port: sequence buffer, reservations, PacketList/MaxMemory (server/packetlistmemory.h)
ost_add_test(tst_packetlistmemory
    SOURCES ${PROJECT_SOURCE_DIR}/server/packetlistmemory.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/server
    LIBS Qt6::Core)

# Link type dependent filters of drone, compiled with libpcap (server/pcapfilters.h)
ost_add_test(tst_pcapfilters
    INCLUDES ${PROJECT_SOURCE_DIR}/server
    LIBS ostpcap Qt6::Core)
target_compile_definitions(tst_pcapfilters PRIVATE WIN32_LEAN_AND_MEAN)

# PortList of drone.ini matched against name and description (server/portlistfilter.h)
ost_add_test(tst_portlistfilter
    INCLUDES ${PROJECT_SOURCE_DIR}/server
    LIBS Qt6::Core)

# Connect/Disconnect of a port group from its socket state, current index within dataChanged (client/portviewactions.h)
ost_add_test(tst_portviewactions
    INCLUDES ${PROJECT_SOURCE_DIR}/client
    LIBS Qt6::Network Qt6::Gui)

# Validation of the port groups of a session before opening it (client/sessioncheck.h)
ost_add_test(tst_sessioncheck
    INCLUDES ${PROJECT_SOURCE_DIR}/client
    LIBS ostprotogui ostproto)

# Length limit and bounded copy of the binary blob drone replies with (rpc/rpcblob.h)
ost_add_test(tst_rpcblob
    INCLUDES ${PROJECT_SOURCE_DIR}/rpc
    LIBS Qt6::Core)

# Frame length of a stream: min above max in StreamBase, validation for the stream dialog (client/framelencheck.h)
ost_add_test(tst_framelen
    SOURCES linkstubs.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/client
    LIBS ostproto ostversion)

# Average rate with 0 packets per burst, frameCount() in 64 bits, variable counts above 2^31 packets and saturated protocol counts (common/streambase.cpp, abstractprotocol.cpp)
ost_add_test(tst_streamcount
    SOURCES linkstubs.cpp
    LIBS ostproto ostversion)

# Capture file of a client Port: replaced by the next one, removed with the port (client/port.cpp)
ost_add_test(tst_portcapture
    SOURCES
        ${OST_PORT_LOG_SOURCES}
        ${PROJECT_SOURCE_DIR}/client/findreplace.h
        ${PROJECT_SOURCE_DIR}/client/findreplace.cpp
        ${PROJECT_SOURCE_DIR}/client/findreplace.ui
        ${PROJECT_SOURCE_DIR}/client/mandatoryfieldsgroup.h
        ${PROJECT_SOURCE_DIR}/client/mandatoryfieldsgroup.cpp
        ${PROJECT_SOURCE_DIR}/client/fieldedit.h
        ${PROJECT_SOURCE_DIR}/client/fieldedit.cpp
        ${PROJECT_SOURCE_DIR}/client/stream.h
        ${PROJECT_SOURCE_DIR}/client/stream.cpp
        ${PROJECT_SOURCE_DIR}/client/devicegroupdialog.h
        ${PROJECT_SOURCE_DIR}/client/devicegroupdialog.cpp
        ${PROJECT_SOURCE_DIR}/client/devicegroupdialog.ui
        ${PROJECT_SOURCE_DIR}/client/port.h
        ${PROJECT_SOURCE_DIR}/client/port.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/client
             ${PROJECT_BINARY_DIR}/common/ostprotogui_autogen/include
    LIBS ostprotogui ostproto pbrpc ostversion Qt6::Widgets)

# Ports of a client PortGroup found by id, not by position (client/portgroup.cpp), against FakeDrone
ost_add_test(tst_portgroup
    SOURCES
        fakedrone.h
        ${PROJECT_SOURCE_DIR}/server/leasetable.cpp
        ${OST_PORT_LOG_SOURCES}
        ${PROJECT_SOURCE_DIR}/client/findreplace.h
        ${PROJECT_SOURCE_DIR}/client/findreplace.cpp
        ${PROJECT_SOURCE_DIR}/client/findreplace.ui
        ${PROJECT_SOURCE_DIR}/client/mandatoryfieldsgroup.h
        ${PROJECT_SOURCE_DIR}/client/mandatoryfieldsgroup.cpp
        ${PROJECT_SOURCE_DIR}/client/fieldedit.h
        ${PROJECT_SOURCE_DIR}/client/fieldedit.cpp
        ${PROJECT_SOURCE_DIR}/client/stream.h
        ${PROJECT_SOURCE_DIR}/client/stream.cpp
        ${PROJECT_SOURCE_DIR}/client/devicegroupdialog.h
        ${PROJECT_SOURCE_DIR}/client/devicegroupdialog.cpp
        ${PROJECT_SOURCE_DIR}/client/devicegroupdialog.ui
        ${PROJECT_SOURCE_DIR}/client/port.h
        ${PROJECT_SOURCE_DIR}/client/port.cpp
        ${PROJECT_SOURCE_DIR}/client/portgroup.h
        ${PROJECT_SOURCE_DIR}/client/portgroup.cpp
        # The port models, through the list of port groups they belong to
        ${PROJECT_SOURCE_DIR}/client/portgrouplist.h
        ${PROJECT_SOURCE_DIR}/client/portgrouplist.cpp
        ${PROJECT_SOURCE_DIR}/client/portmodel.h
        ${PROJECT_SOURCE_DIR}/client/portmodel.cpp
        ${PROJECT_SOURCE_DIR}/client/portstatsmodel.h
        ${PROJECT_SOURCE_DIR}/client/portstatsmodel.cpp
        ${PROJECT_SOURCE_DIR}/client/streammodel.h
        ${PROJECT_SOURCE_DIR}/client/streammodel.cpp
        ${PROJECT_SOURCE_DIR}/client/devicegroupmodel.h
        ${PROJECT_SOURCE_DIR}/client/devicegroupmodel.cpp
        ${PROJECT_SOURCE_DIR}/client/devicemodel.h
        ${PROJECT_SOURCE_DIR}/client/devicemodel.cpp
        ${PROJECT_SOURCE_DIR}/client/arpstatusmodel.h
        ${PROJECT_SOURCE_DIR}/client/arpstatusmodel.cpp
        ${PROJECT_SOURCE_DIR}/client/ndpstatusmodel.h
        ${PROJECT_SOURCE_DIR}/client/ndpstatusmodel.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/client ${PROJECT_SOURCE_DIR}/rpc
             ${PROJECT_SOURCE_DIR}/server ${PROJECT_SOURCE_DIR}/extra/modeltest
             ${PROJECT_BINARY_DIR}/common/ostprotogui_autogen/include
    LIBS ostprotogui ostproto pbrpc ostversion Qt6::Widgets Qt6::Network)
target_compile_definitions(tst_portgroup PRIVATE
    OST_TLS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tls")
if(TARGET modeltest) # Debug: PortGroupList checks its models
    target_link_libraries(tst_portgroup PRIVATE modeltest)
endif()

# Port Configuration: the Exact rates box and the deviation of the schedule of the port's streams (client/portconfigdialog.*)
ost_add_test(tst_portconfigdialog
    SOURCES
        ${OST_PORT_LOG_SOURCES}
        ${PROJECT_SOURCE_DIR}/client/findreplace.h
        ${PROJECT_SOURCE_DIR}/client/findreplace.cpp
        ${PROJECT_SOURCE_DIR}/client/findreplace.ui
        ${PROJECT_SOURCE_DIR}/client/mandatoryfieldsgroup.h
        ${PROJECT_SOURCE_DIR}/client/mandatoryfieldsgroup.cpp
        ${PROJECT_SOURCE_DIR}/client/fieldedit.h
        ${PROJECT_SOURCE_DIR}/client/fieldedit.cpp
        ${PROJECT_SOURCE_DIR}/client/stream.h
        ${PROJECT_SOURCE_DIR}/client/stream.cpp
        ${PROJECT_SOURCE_DIR}/client/devicegroupdialog.h
        ${PROJECT_SOURCE_DIR}/client/devicegroupdialog.cpp
        ${PROJECT_SOURCE_DIR}/client/devicegroupdialog.ui
        ${PROJECT_SOURCE_DIR}/client/port.h
        ${PROJECT_SOURCE_DIR}/client/port.cpp
        ${PROJECT_SOURCE_DIR}/client/portconfigdialog.h
        ${PROJECT_SOURCE_DIR}/client/portconfigdialog.cpp
        ${PROJECT_SOURCE_DIR}/client/portconfigdialog.ui
    INCLUDES ${PROJECT_SOURCE_DIR}/client ${PROJECT_SOURCE_DIR}/server
             ${PROJECT_BINARY_DIR}/common/ostprotogui_autogen/include
    LIBS ostprotogui ostproto pbrpc ostversion Qt6::Widgets)
set_target_properties(tst_portconfigdialog PROPERTIES AUTOUIC_SEARCH_PATHS ${PROJECT_SOURCE_DIR}/client)

# Sources the Ui::StreamConfigDialog based tests share (the uic headers pull
# in DumpView and VariableFieldsWidget, which pull in Stream and Port)
set(OST_STREAMDIALOG_UI_SOURCES
    ${OST_PORT_LOG_SOURCES}
    ${PROJECT_SOURCE_DIR}/client/streamconfigdialog.ui
    ${PROJECT_SOURCE_DIR}/client/dumpview.h
    ${PROJECT_SOURCE_DIR}/client/dumpview.cpp
    ${PROJECT_SOURCE_DIR}/client/variablefieldswidget.h
    ${PROJECT_SOURCE_DIR}/client/variablefieldswidget.cpp
    ${PROJECT_SOURCE_DIR}/client/variablefieldswidget.ui
    ${PROJECT_SOURCE_DIR}/client/findreplace.h
    ${PROJECT_SOURCE_DIR}/client/findreplace.cpp
    ${PROJECT_SOURCE_DIR}/client/findreplace.ui
    ${PROJECT_SOURCE_DIR}/client/mandatoryfieldsgroup.h
    ${PROJECT_SOURCE_DIR}/client/mandatoryfieldsgroup.cpp
    ${PROJECT_SOURCE_DIR}/client/fieldedit.h
    ${PROJECT_SOURCE_DIR}/client/fieldedit.cpp
    ${PROJECT_SOURCE_DIR}/client/stream.h
    ${PROJECT_SOURCE_DIR}/client/stream.cpp
    ${PROJECT_SOURCE_DIR}/client/devicegroupdialog.h
    ${PROJECT_SOURCE_DIR}/client/devicegroupdialog.cpp
    ${PROJECT_SOURCE_DIR}/client/devicegroupdialog.ui
    ${PROJECT_SOURCE_DIR}/client/port.h
    ${PROJECT_SOURCE_DIR}/client/port.cpp)

# Accessible names of the frame length, rate and MAC inputs, the hex dump and
# the port rate fields, Port Configuration in English, Apply hint text,
# preflight box (client/applyhinttext.h, preflightbox.h)
ost_add_test(tst_accessiblenames
    SOURCES
        ${PROJECT_SOURCE_DIR}/client/applyhinttext.h
        ${PROJECT_SOURCE_DIR}/client/preflightbox.h
        ${PROJECT_SOURCE_DIR}/client/portconfigdialog.ui
        ${PROJECT_SOURCE_DIR}/client/portwidget.ui
        ${OST_STREAMDIALOG_UI_SOURCES}
    INCLUDES ${PROJECT_SOURCE_DIR}/client ${PROJECT_SOURCE_DIR}/common
             ${PROJECT_BINARY_DIR}/common/ostprotogui_autogen/include
    LIBS ostprotogui ostproto pbrpc ostversion Qt6::Widgets)
set_target_properties(tst_accessiblenames PROPERTIES AUTOUIC_SEARCH_PATHS ${PROJECT_SOURCE_DIR}/client)

# Frame length feedback of the stream dialog, Delete Streams box, exact rates,
# packet and burst counts, port rates
# (client/framelenfeedback.*, deletebox.h, ratecalc.h, countcheck.h,
# portratecheck.h, fieldfeedback.*)
ost_add_test(tst_streamdialog
    SOURCES
        ${PROJECT_SOURCE_DIR}/client/framelenfeedback.h
        ${PROJECT_SOURCE_DIR}/client/framelenfeedback.cpp
        ${PROJECT_SOURCE_DIR}/client/deletebox.h
        ${PROJECT_SOURCE_DIR}/client/ratecalc.h
        ${PROJECT_SOURCE_DIR}/client/countcheck.h
        ${PROJECT_SOURCE_DIR}/client/portratecheck.h
        ${PROJECT_SOURCE_DIR}/client/fieldfeedback.h
        ${PROJECT_SOURCE_DIR}/client/fieldfeedback.cpp
        ${OST_STREAMDIALOG_UI_SOURCES}
    INCLUDES ${PROJECT_SOURCE_DIR}/client ${PROJECT_SOURCE_DIR}/common
             ${PROJECT_BINARY_DIR}/common/ostprotogui_autogen/include
    LIBS ostprotogui ostproto pbrpc ostversion Qt6::Widgets)
set_target_properties(tst_streamdialog PROPERTIES AUTOUIC_SEARCH_PATHS ${PROJECT_SOURCE_DIR}/client)

# Rust: the CXX bridge of rust/crates/ost-ffi used directly (cmake/OstRust.cmake)
ost_add_test(tst_rustffi LIBS ostcapture_ffi)
target_compile_definitions(tst_rustffi PRIVATE OST_CORPUS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/corpus")

# Qt adapter of the Rust capture reader (common/capture/) against the corpus
ost_add_test(tst_rustcapturereader
    SOURCES linkstubs.cpp
    LIBS ostprotogui ostproto ostversion ostcapture_ffi Qt6::Widgets)
target_compile_definitions(tst_rustcapturereader PRIVATE OST_CORPUS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/corpus")

# The Rust importer of the capture Preview, the rate rule it shares with the current importer, the comparison of stream lists (common/capture/captureimport.*, capturetiming.h, streamlistdiff.*)
ost_add_test(tst_captureimport
    SOURCES linkstubs.cpp
    # pcapfileformat.h includes the uic header generated for libostprotogui
    INCLUDES ${PROJECT_SOURCE_DIR}/common
             ${PROJECT_BINARY_DIR}/common/ostprotogui_autogen/include
    LIBS ostprotogui ostproto ostversion Qt6::Widgets)
target_compile_definitions(tst_captureimport PRIVATE OST_CORPUS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/corpus")

# "Do a diff after import": captured bytes against the frames of the imported streams (common/capture/framediff.*)
ost_add_test(tst_framediff
    SOURCES linkstubs.cpp
    # pcapfileformat.h includes the uic header generated for libostprotogui
    INCLUDES ${PROJECT_SOURCE_DIR}/common
             ${PROJECT_BINARY_DIR}/common/ostprotogui_autogen/include
    LIBS ostprotogui ostproto ostversion Qt6::Widgets)
target_compile_definitions(tst_framediff PRIVATE OST_CORPUS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/corpus")

# Saving streams as PCAP or PCAPNG through the Rust writer: the bytes of the PCAP, the byte order, long frames, errors (common/pcapfileformat.cpp, common/capture/rustcapturewriter.*)
ost_add_test(tst_pcapexport
    SOURCES linkstubs.cpp
    # pcapfileformat.h includes the uic header generated for libostprotogui
    INCLUDES ${PROJECT_SOURCE_DIR}/common
             ${PROJECT_BINARY_DIR}/common/ostprotogui_autogen/include
    LIBS ostprotogui ostproto ostversion Qt6::Widgets)
target_compile_definitions(tst_pcapexport PRIVATE OST_CORPUS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/corpus")

# PCAP import options dialog: the Rust Preview and comparison check boxes and their states (common/pcapfileformat.*, pcapfileimport.ui)
ost_add_test(tst_pcapimportoptions
    SOURCES linkstubs.cpp
    # pcapfileformat.h includes the uic header generated for libostprotogui
    INCLUDES ${PROJECT_SOURCE_DIR}/common
             ${PROJECT_BINARY_DIR}/common/ostprotogui_autogen/include
    LIBS ostprotogui ostproto ostversion Qt6::Widgets)

# Compatibility fixtures of 1.3.0 (tests/compat): the session, the streams file and the RPC frames read and written again byte for byte (F-17)
ost_add_test(tst_compatfixtures
    SOURCES linkstubs.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/rpc
    LIBS ostprotogui ostproto ostversion Qt6::Core)
target_compile_definitions(tst_compatfixtures PRIVATE OST_COMPAT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/compat")

# ostinato-cli (cli/) run as a process against FakeDrone, a drone inside the
# test (tests/fakedrone.h)
ost_add_test(tst_cli
    SOURCES fakedrone.h linkstubs.cpp
        ${PROJECT_SOURCE_DIR}/server/leasetable.cpp
    # pcapfileformat.h includes the uic header generated for libostprotogui
    INCLUDES ${PROJECT_SOURCE_DIR}/common ${PROJECT_SOURCE_DIR}/rpc
             ${PROJECT_SOURCE_DIR}/server
             ${PROJECT_BINARY_DIR}/common/ostprotogui_autogen/include
    LIBS ostprotogui ostproto pbrpc ostversion Qt6::Widgets Qt6::Network)
target_compile_definitions(tst_cli PRIVATE
    OST_CORPUS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/corpus"
    OST_TLS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tls"
    OSTINATO_CLI="$<TARGET_FILE:ostinato-cli>")
add_dependencies(tst_cli ostinato-cli)
# Each run waits for the counters of the ports to settle: 3 min in all, more
# than the limit of the presets
set_tests_properties(tst_cli PROPERTIES TIMEOUT 600)

# The scenario runner (runner/) against FakeDrone. Without ostprotogui and
# Qt6::Widgets: that it links is what keeps them out of the runner
ost_add_test(tst_scenariorunner
    SOURCES fakedrone.h linkstubs.cpp
        ${PROJECT_SOURCE_DIR}/server/leasetable.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/rpc ${PROJECT_SOURCE_DIR}/server
    LIBS ostrunner ostproto pbrpc ostversion Qt6::Network)
target_compile_definitions(tst_scenariorunner PRIVATE
    OST_TLS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tls")
# Runs that wait, as those of tst_cli: over 1 min in all
set_tests_properties(tst_scenariorunner PROPERTIES TIMEOUT 600)

# ostinato-controller (controller/): its API in this process and the program run as one
ost_add_test(tst_controller
    SOURCES fakedrone.h linkstubs.cpp
        ${PROJECT_SOURCE_DIR}/server/leasetable.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/rpc ${PROJECT_SOURCE_DIR}/server
    LIBS ostcontroller ostrunner ostproto pbrpc ostversion Qt6::Network Qt6::Sql)
target_compile_definitions(tst_controller PRIVATE
    OST_TLS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tls"
    OSTINATO_CONTROLLER="$<TARGET_FILE:ostinato-controller>")
add_dependencies(tst_controller ostinato-controller)
# Beats that wait for drones to be gone: more than the limit of the presets
set_tests_properties(tst_controller PROPERTIES TIMEOUT 600)

# The live events of the Controller (controller/jobevents.h), without HTTP
ost_add_test(tst_jobevents
    SOURCES linkstubs.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/rpc
    LIBS ostcontroller ostrunner ostproto pbrpc ostversion Qt6::Network Qt6::Sql)
target_compile_definitions(tst_jobevents PRIVATE
    OST_TLS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tls")
# Waits for listeners to be cut, and floods
set_tests_properties(tst_jobevents PROPERTIES TIMEOUT 600)

# The jobs of the Controller against FakeDrone, without HTTP
ost_add_test(tst_jobmanager
    SOURCES fakedrone.h linkstubs.cpp
        ${PROJECT_SOURCE_DIR}/server/leasetable.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/rpc ${PROJECT_SOURCE_DIR}/server
    LIBS ostcontroller ostrunner ostproto pbrpc ostversion Qt6::Network Qt6::Sql)
target_compile_definitions(tst_jobmanager PRIVATE
    OST_TLS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tls")
# Runs that wait, as those of tst_scenariorunner
set_tests_properties(tst_jobmanager PROPERTIES TIMEOUT 600)

# The port leases of the Controller against FakeDrone, without HTTP
ost_add_test(tst_leasemanager
    SOURCES fakedrone.h linkstubs.cpp
        ${PROJECT_SOURCE_DIR}/server/leasetable.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/rpc ${PROJECT_SOURCE_DIR}/server
    LIBS ostcontroller ostrunner ostproto pbrpc ostversion Qt6::Network Qt6::Sql)
target_compile_definitions(tst_leasemanager PRIVATE
    OST_TLS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tls")
# Terms of 5 s that run out, and drones that do not answer
set_tests_properties(tst_leasemanager PROPERTIES TIMEOUT 600)

# Not a test: a tshark that sleeps or fails, for tst_pdmlimport (FAKE_TSHARK_MODE)
add_executable(faketshark faketshark.cpp)

# The PDML import: PacketSource, the Rust path and runTshark() (common/pdmlreader.*, common/capture/packetsource.*, common/pcapfileformat.*)
ost_add_test(tst_pdmlimport
    SOURCES linkstubs.cpp
    # pcapfileformat.h includes the uic header generated for libostprotogui
    INCLUDES ${PROJECT_SOURCE_DIR}/common
             ${PROJECT_BINARY_DIR}/common/ostprotogui_autogen/include
    LIBS ostprotogui ostproto ostversion Qt6::Widgets)
target_compile_definitions(tst_pdmlimport PRIVATE
    OST_CORPUS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/corpus"
    FAKE_TSHARK="$<TARGET_FILE:faketshark>")
add_dependencies(tst_pdmlimport faketshark)

# Not a test: compares the two PCAP importers on capture files and measures their
# time and peak memory (docs/next/IMPORT_COMPATIBILITY_REPORT.md). Build tree only.
add_executable(captureimporttool captureimporttool.cpp linkstubs.cpp)
target_include_directories(captureimporttool PRIVATE
    ${PROJECT_SOURCE_DIR}/common
    ${PROJECT_BINARY_DIR}/common/ostprotogui_autogen/include)
target_link_libraries(captureimporttool PRIVATE ostprotogui ostproto ostversion Qt6::Widgets)
if(WIN32)
    target_link_libraries(captureimporttool PRIVATE psapi)
endif()

# Not a test: an external engine process for tst_externaljob (its argument says what it does)
add_executable(fakeengine fakeengine.cpp)

# Not a test: stands in for drone in the tests that kill it
add_executable(jobsupervisor jobsupervisor.cpp
    ${PROJECT_SOURCE_DIR}/server/externaljob.cpp
    ${PROJECT_SOURCE_DIR}/server/jobstore.cpp)
target_include_directories(jobsupervisor PRIVATE ${PROJECT_SOURCE_DIR}/server)
target_link_libraries(jobsupervisor PRIVATE Qt6::Core)

# A process of drone supervised by its own thread (server/externaljob.*)
ost_add_test(tst_externaljob
    SOURCES ${PROJECT_SOURCE_DIR}/server/externaljob.cpp
        ${PROJECT_SOURCE_DIR}/server/jobstore.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/server
    LIBS Qt6::Core)
target_compile_definitions(tst_externaljob PRIVATE FAKE_ENGINE="$<TARGET_FILE:fakeengine>"
    JOB_SUPERVISOR="$<TARGET_FILE:jobsupervisor>")
add_dependencies(tst_externaljob fakeengine jobsupervisor)

# What drone reads of a network card (server/nicinventory.*): a sysfs tree and a registry that the
# test makes, and the cards of this computer
ost_add_test(tst_nicinventory
    SOURCES ${PROJECT_SOURCE_DIR}/server/nicinventory.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/server
    LIBS Qt6::Core)

# drone's AbstractPort and device emulation, with no pcap port (tst_txbench,
# tst_myservice). The host device files are all listed: each one is empty outside
# its own platform.
set(OST_ABSTRACTPORT_SOURCES
    benchport.h
    ${PROJECT_SOURCE_DIR}/server/abstractport.cpp
    ${PROJECT_SOURCE_DIR}/server/bsdhostdevice.cpp
    ${PROJECT_SOURCE_DIR}/server/device.cpp
    ${PROJECT_SOURCE_DIR}/server/devicemanager.cpp
    ${PROJECT_SOURCE_DIR}/server/emuldevice.cpp
    ${PROJECT_SOURCE_DIR}/server/linuxhostdevice.cpp
    ${PROJECT_SOURCE_DIR}/server/packetbuffer.cpp
    ${PROJECT_SOURCE_DIR}/server/safetypolicy.cpp
    ${PROJECT_SOURCE_DIR}/server/streamtiming.cpp
    ${PROJECT_SOURCE_DIR}/server/winhostdevice.cpp)

# The TRex STL adapter (server/engines/): its job, its port and backend, and its script with a fake TRex client (tests/data/trex/fake); without Python 3 the tests that run it are skipped
find_package(Python3 COMPONENTS Interpreter)
ost_add_test(tst_trexstl
    SOURCES ${PROJECT_SOURCE_DIR}/server/drone.h
        ${PROJECT_SOURCE_DIR}/server/myservice.cpp
        ${PROJECT_SOURCE_DIR}/server/leasetable.cpp
        ${PROJECT_SOURCE_DIR}/server/engines/engineport.cpp
        ${PROJECT_SOURCE_DIR}/server/engines/enginescript.cpp
        ${PROJECT_SOURCE_DIR}/server/engines/scriptbackend.cpp
        ${PROJECT_SOURCE_DIR}/server/engines/trexastf.cpp
        ${PROJECT_SOURCE_DIR}/server/engines/trexstl.cpp
        ${PROJECT_SOURCE_DIR}/server/externaljob.cpp
        ${PROJECT_SOURCE_DIR}/server/jobstore.cpp
        ${PROJECT_SOURCE_DIR}/server/nicinventory.cpp
        ${PROJECT_SOURCE_DIR}/server/pcapbackend.cpp ${OST_ABSTRACTPORT_SOURCES}
    INCLUDES ${PROJECT_SOURCE_DIR}/server
    LIBS pbrpc ostproto ostversion ostpcap Qt6::Network)
target_compile_definitions(tst_trexstl PRIVATE
    OST_TREX_SCRIPT="${PROJECT_SOURCE_DIR}/server/engines/trex/ost_trex_run.py"
    OST_TREX_FAKE="${CMAKE_CURRENT_SOURCE_DIR}/data/trex/fake"
    OST_TREX_JOBS="${CMAKE_CURRENT_SOURCE_DIR}/data/trex/jobs"
    JOB_SUPERVISOR="$<TARGET_FILE:jobsupervisor>")
add_dependencies(tst_trexstl jobsupervisor)
if(Python3_Interpreter_FOUND)
    target_compile_definitions(tst_trexstl PRIVATE OST_PYTHON3="${Python3_EXECUTABLE}")
endif()

# Not a test: FakeDrone as a process, for tst_sdk_python
add_executable(fakedronetool fakedronetool.cpp fakedrone.h linkstubs.cpp
    ${PROJECT_SOURCE_DIR}/server/leasetable.cpp)
target_include_directories(fakedronetool PRIVATE
    ${PROJECT_SOURCE_DIR}/rpc ${PROJECT_SOURCE_DIR}/server)
target_link_libraries(fakedronetool PRIVATE
    pbrpc ostproto ostversion Qt6::Network Qt6::Test)
target_compile_definitions(fakedronetool PRIVATE
    OST_TLS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tls")
add_dependencies(fakedronetool ostinato-controller)

# The Python SDK of the Controller (sdk/python) against ostinato-controller and
# fakedronetool, with the unittest of the standard library
if(Python3_Interpreter_FOUND AND Python3_VERSION VERSION_GREATER_EQUAL 3.10)
    add_test(NAME tst_sdk_python
        COMMAND ${CMAKE_COMMAND} -E env
            OSTINATO_CONTROLLER=$<TARGET_FILE:ostinato-controller>
            OSTINATO_FAKEDRONE=$<TARGET_FILE:fakedronetool>
            ${Python3_EXECUTABLE} -B -W error -m unittest discover -s tests -v
        WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/sdk/python)
    set_tests_properties(tst_sdk_python PROPERTIES TIMEOUT 300
        ENVIRONMENT_MODIFICATION
        "PATH=path_list_prepend:${QT6_INSTALL_PREFIX}/bin;DISPLAY=unset:;WAYLAND_DISPLAY=unset:")
else()
    message(WARNING "tst_sdk_python needs Python 3.10 or later: not registered")
endif()

# The ASTF side of the TRex engine: its profile and job, a run of its backend and the
# script, with the same fake TRex client; without Python 3 the tests that run it are skipped
ost_add_test(tst_trexastf
    SOURCES linkstubs.cpp
        ${PROJECT_SOURCE_DIR}/server/engines/engineport.cpp
        ${PROJECT_SOURCE_DIR}/server/engines/enginescript.cpp
        ${PROJECT_SOURCE_DIR}/server/engines/scriptbackend.cpp
        ${PROJECT_SOURCE_DIR}/server/engines/trexastf.cpp
        ${PROJECT_SOURCE_DIR}/server/engines/trexstl.cpp
        ${PROJECT_SOURCE_DIR}/server/externaljob.cpp
        ${PROJECT_SOURCE_DIR}/server/jobstore.cpp
        ${PROJECT_SOURCE_DIR}/server/pcapbackend.cpp ${OST_ABSTRACTPORT_SOURCES}
    INCLUDES ${PROJECT_SOURCE_DIR}/server
    LIBS pbrpc ostproto ostversion ostpcap Qt6::Network)
target_compile_definitions(tst_trexastf PRIVATE
    OST_TREX_SCRIPT="${PROJECT_SOURCE_DIR}/server/engines/trex/ost_trex_run.py"
    OST_TREX_FAKE="${CMAKE_CURRENT_SOURCE_DIR}/data/trex/fake"
    OST_TREX_JOBS="${CMAKE_CURRENT_SOURCE_DIR}/data/trex/jobs")
if(Python3_Interpreter_FOUND)
    target_compile_definitions(tst_trexastf PRIVATE OST_PYTHON3="${Python3_EXECUTABLE}")
endif()

# The MoonGen adapter (server/engines/moongen.*): what it refuses, its script, the script on the Lua
# of tshark with a fake libmoon (tests/data/moongen/fake; without tshark those are skipped), and its
# backend and ports with fakeengine as MoonGen
ost_add_test(tst_moongen
    SOURCES linkstubs.cpp
        ${PROJECT_SOURCE_DIR}/server/engines/engineport.cpp
        ${PROJECT_SOURCE_DIR}/server/engines/enginescript.cpp
        ${PROJECT_SOURCE_DIR}/server/engines/moongen.cpp
        ${PROJECT_SOURCE_DIR}/server/engines/scriptbackend.cpp
        ${PROJECT_SOURCE_DIR}/server/externaljob.cpp
        ${PROJECT_SOURCE_DIR}/server/jobstore.cpp
        ${PROJECT_SOURCE_DIR}/server/pcapbackend.cpp ${OST_ABSTRACTPORT_SOURCES}
    INCLUDES ${PROJECT_SOURCE_DIR}/server
    LIBS pbrpc ostproto ostversion ostpcap Qt6::Network)
target_compile_definitions(tst_moongen PRIVATE
    OST_CMAKE="${CMAKE_COMMAND}"
    OST_MOONGEN_TEMPLATE="${PROJECT_SOURCE_DIR}/server/engines/moongen/ost_moongen.lua.in"
    OST_MOONGEN_FAKE="${CMAKE_CURRENT_SOURCE_DIR}/data/moongen/fake/libmoon.lua"
    OST_MOONGEN_SCRIPTS="${CMAKE_CURRENT_SOURCE_DIR}/data/moongen/scripts"
    OST_MOONGEN_COPY="$<TARGET_FILE_DIR:drone>/engines/moongen/ost_moongen.lua.in"
    FAKE_ENGINE="$<TARGET_FILE:fakeengine>")
add_dependencies(tst_moongen fakeengine)

# Limits of the device groups of a port (server/devicemanager.*)
ost_add_test(tst_devicemanager
    SOURCES linkstubs.cpp ${OST_ABSTRACTPORT_SOURCES}
    INCLUDES ${PROJECT_SOURCE_DIR}/server
    LIBS ostproto ostversion Qt6::Network)

# TX baseline (OST-400): QBENCHMARK of the TX helpers and of the build of the packet
# list of a port (server/abstractport.cpp, tests/benchport.h), no pcap, and
# rpcSyncCall() (rpc/rpcsynccall.h). CTest runs one iteration of each row, which only
# checks it; "tst_txbench -median 7" measures (docs/next/TX_BASELINE_REPORT.md).
ost_add_test(tst_txbench
    SOURCES linkstubs.cpp ${OST_ABSTRACTPORT_SOURCES}
    INCLUDES ${PROJECT_SOURCE_DIR}/server
    LIBS pbrpc ostproto ostversion Qt6::Network
    ARGS -iterations 1
    LABELS benchmark)

# getPortConfig(), getCapabilities() and modifyPort() of drone with port ids out of range, and
# agent_json (server/myservice.cpp, which defines the hooks of linkstubs.cpp). The test has
# its own PortManager; ostpcap is for the <pcap.h> of portmanager.h.
ost_add_test(tst_myservice
    SOURCES ${PROJECT_SOURCE_DIR}/server/drone.h
        ${PROJECT_SOURCE_DIR}/server/myservice.cpp
        ${PROJECT_SOURCE_DIR}/server/leasetable.cpp
        ${PROJECT_SOURCE_DIR}/server/jobstore.cpp
        ${PROJECT_SOURCE_DIR}/server/nicinventory.cpp
        ${PROJECT_SOURCE_DIR}/server/pcapbackend.cpp ${OST_ABSTRACTPORT_SOURCES}
    INCLUDES ${PROJECT_SOURCE_DIR}/server
    LIBS pbrpc ostproto ostversion ostpcap Qt6::Network)

# drone's pcap engine on a BenchPort and the counters of its TX threads
# (server/pcapbackend.cpp, pcaptxstats.cpp); on Linux also the real TX thread, on
# a pcap_open_dead() handle (server/pcaptxthread.cpp)
ost_add_test(tst_pcapbackend
    SOURCES linkstubs.cpp
        ${PROJECT_SOURCE_DIR}/server/pcapbackend.cpp
        ${PROJECT_SOURCE_DIR}/server/pcaptxstats.cpp ${OST_ABSTRACTPORT_SOURCES}
    INCLUDES ${PROJECT_SOURCE_DIR}/server
    LIBS ostproto ostversion Qt6::Network)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(tst_pcapbackend PRIVATE
        ${PROJECT_SOURCE_DIR}/server/packetlistmemory.cpp
        ${PROJECT_SOURCE_DIR}/server/pcapextra.cpp
        ${PROJECT_SOURCE_DIR}/server/pcaptransmitter.cpp
        ${PROJECT_SOURCE_DIR}/server/pcaptxthread.cpp)
    target_link_libraries(tst_pcapbackend PRIVATE ostpcap)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # libnl-3 and libnl-route-3, as in server/CMakeLists.txt (its imported target is not visible here)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(OST_LIBNL REQUIRED IMPORTED_TARGET libnl-3.0 libnl-route-3.0)
endif()
foreach(test tst_txbench tst_myservice tst_pcapbackend tst_trexstl tst_trexastf
        tst_moongen tst_devicemanager)
    target_compile_definitions(${test} PRIVATE WIN32_LEAN_AND_MEAN)
    if(WIN32)
        target_compile_definitions(${test} PRIVATE NTDDI_VERSION=0x0A000000 _WIN32_WINNT=0x0A00)
        target_link_libraries(${test} PRIVATE iphlpapi)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_libraries(${test} PRIVATE PkgConfig::OST_LIBNL)
    endif()
endforeach()

# Not a test: measures the TX of a drone on the loopback by RPC (tests/txbench/run-txbench.ps1,
# docs/next/TX_BASELINE_REPORT.md). Build tree only, no CTest.
add_executable(txbenchtool txbenchtool.cpp linkstubs.cpp)
target_link_libraries(txbenchtool PRIVATE pbrpc ostproto ostversion Qt6::Network)
