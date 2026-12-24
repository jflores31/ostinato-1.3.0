# ostinato-cli: import, export and run streams without the GUI

# Console application (no WIN32), like drone
qt_add_executable(ostinato-cli
    clicommands.h
    clicommands.cpp
    droneclient.h
    droneclient.cpp
    main.cpp
)
# client/ for framecutwarning.h, a header without code of the GUI; server/ for
# schedulereport.h, without code of drone; pcapfileformat.h includes the uic
# header generated for libostprotogui
target_include_directories(ostinato-cli PRIVATE
    ${PROJECT_SOURCE_DIR}/client
    ${PROJECT_SOURCE_DIR}/server
    ${PROJECT_BINARY_DIR}/common/ostprotogui_autogen/include)
target_link_libraries(ostinato-cli PRIVATE
    ostprotogui
    pbrpc
    ostproto
    ostversion
    Qt6::Widgets
    Qt6::Network
    )

if(WIN32)
    # ostinato-cli.rc refers to the icon as ../client/icons/logo.ico
    target_sources(ostinato-cli PRIVATE ostinato-cli.rc)
endif()
