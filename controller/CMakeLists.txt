# ostinato-controller: the REST API of the Controller (docs/next/ADR-0006-controller.md)

# The library is what tests/tst_controller.cpp links
add_library(ostcontroller STATIC
    agentregistry.h
    agentregistry.cpp
    apikeys.h
    apikeys.cpp
    controller.qrc
    httpapi.h
    httpapi.cpp
    jobevents.h
    jobevents.cpp
    jobmanager.h
    jobmanager.cpp
    leasemanager.h
    leasemanager.cpp
    settings.h
    settings.cpp
    store.h
    store.cpp
)
set_target_properties(ostcontroller PROPERTIES AUTORCC ON)
target_include_directories(ostcontroller PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# ostproto for the audit log, pbrpc for the certificate, ostrunner to talk to
# drones; no Widgets
target_link_libraries(ostcontroller PUBLIC
    ostproto
    ostrunner
    pbrpc
    Qt6::HttpServer
    Qt6::Network
    Qt6::Sql
    Qt6::WebSockets
    PRIVATE ostversion
    )

# Console application (no WIN32), like drone
qt_add_executable(ostinato-controller main.cpp)
target_link_libraries(ostinato-controller PRIVATE ostcontroller ostversion)

if(WIN32)
    # ostinato-controller.rc refers to the icon as ../client/icons/logo.ico
    target_sources(ostinato-controller PRIVATE ostinato-controller.rc)
endif()
