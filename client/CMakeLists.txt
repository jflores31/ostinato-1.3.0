# Ostinato GUI client (mirrors client/ostinato.pro).
# All headers are added so AUTOMOC also sees Q_OBJECT classes that have no
# .cpp of their own (portstatsproxymodel.h, streamstatsfiltermodel.h, ...).
file(GLOB OSTINATO_HEADERS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.h)

qt_add_executable(ostinato WIN32
    ${OSTINATO_HEADERS}
    about.ui
    devicegroupdialog.ui
    deviceswidget.ui
    findreplace.ui
    logswindow.ui
    mainwindow.ui
    portconfigdialog.ui
    portstatsfilter.ui
    portstatswindow.ui
    portswindow.ui
    portwidget.ui
    preferences.ui
    streamconfigdialog.ui
    streamstatswindow.ui
    streamswidget.ui
    variablefieldswidget.ui
    arpstatusmodel.cpp
    clipboardhelper.cpp
    devicegroupdialog.cpp
    devicegroupmodel.cpp
    devicemodel.cpp
    deviceswidget.cpp
    dumpview.cpp
    stream.cpp
    hexlineedit.cpp
    logsmodel.cpp
    logswindow.cpp
    fieldedit.cpp
    findreplace.cpp
    main.cpp
    mainwindow.cpp
    mandatoryfieldsgroup.cpp
    ndpstatusmodel.cpp
    packetmodel.cpp
    params.cpp
    port.cpp
    portconfigdialog.cpp
    portgroup.cpp
    portgrouplist.cpp
    portmodel.cpp
    portstatsmodel.cpp
    portstatsfilterdialog.cpp
    portstatswindow.cpp
    portswindow.cpp
    portwidget.cpp
    preferences.cpp
    streamconfigdialog.cpp
    streamlistdelegate.cpp
    streammodel.cpp
    streamstatsmodel.cpp
    streamstatswindow.cpp
    streamswidget.cpp
    thememanager.cpp
    variablefieldswidget.cpp
    ostinato.qrc
    ostinato.rc
)
set_target_properties(ostinato PROPERTIES AUTORCC ON)

# modeltest.h is always included; the checker is only instantiated in Debug
target_include_directories(ostinato PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/extra/modeltest)

target_link_libraries(ostinato PRIVATE
    ostprotogui
    ostproto
    pbrpc
    qhexedit2
    ostversion
    Qt6::Widgets
    Qt6::Network
    Qt6::Xml
    Qt6::Svg
    Qt6::Qml
    )
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    target_link_libraries(ostinato PRIVATE modeltest Qt6::Test)
endif()

# Theme style sheets and resources, built next to ostinato.exe
add_subdirectory(themes)
