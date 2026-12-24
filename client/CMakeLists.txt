# Ostinato GUI client.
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
    docklayout.cpp
    dumpview.cpp
    stream.cpp
    hexlineedit.cpp
    logsmodel.cpp
    logswindow.cpp
    fieldedit.cpp
    fieldfeedback.cpp
    findreplace.cpp
    framelenfeedback.cpp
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
    richtexticon.cpp
    streamconfigdialog.cpp
    streamlistdelegate.cpp
    streammodel.cpp
    streamstatsmodel.cpp
    streamstatswindow.cpp
    tokendialog.cpp
    certtrustdialog.cpp
    tokenpromptqueue.cpp
    streamswidget.cpp
    thememanager.cpp
    variablefieldswidget.cpp
    ostinato.qrc
)
if(WIN32)
    target_sources(ostinato PRIVATE ostinato.rc)
endif()
set_target_properties(ostinato PROPERTIES AUTORCC ON)

# modeltest.h is always included; the checker is only instantiated in Debug
target_include_directories(ostinato PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/extra/modeltest
    ${PROJECT_SOURCE_DIR}/server) # packetlistcount.h, header only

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
    )
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    target_link_libraries(ostinato PRIVATE modeltest Qt6::Test)
endif()

# Theme style sheets and resources, built next to ostinato.exe
add_subdirectory(themes)

# Inter 4.1 (https://github.com/rsms/inter, SIL Open Font License 1.1, see
# fonts/OFL.txt), which main.cpp loads from fonts/ next to ostinato.exe.
# From Inter-4.1.zip of the v4.1 release, SHA-256
# 9883fdd4a49d4fb66bd8177ba6625ef9a64aa45899767dde3d36aa425756b11e
set(font_dir "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/fonts")
file(MAKE_DIRECTORY "${font_dir}")
set(font_files Inter-Regular.ttf Inter-Medium.ttf Inter-SemiBold.ttf
               Inter-Bold.ttf OFL.txt)
set(font_sources)
set(font_outputs)
foreach(file IN LISTS font_files)
    add_custom_command(OUTPUT "${font_dir}/${file}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/fonts/${file}" "${font_dir}/${file}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/fonts/${file}"
        VERBATIM)
    list(APPEND font_sources "${CMAKE_CURRENT_SOURCE_DIR}/fonts/${file}")
    list(APPEND font_outputs "${font_dir}/${file}")
endforeach()
add_custom_target(ostinato_fonts ALL DEPENDS ${font_outputs})
add_dependencies(ostinato ostinato_fonts)
install(FILES ${font_sources} DESTINATION "${CMAKE_INSTALL_BINDIR}/fonts")
