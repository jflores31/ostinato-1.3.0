# ostrunner: checks and runs scenarios against drone, without the command line.
# No GUI: neither ostprotogui nor Widgets
add_library(ostrunner STATIC
    droneclient.h
    droneclient.cpp
    droneinfo.h
    droneinfo.cpp
    scenariorunner.h
    scenariorunner.cpp
)
target_include_directories(ostrunner PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# framecutwarning.h and packetlistcount.h, headers without code of the GUI nor of drone
target_include_directories(ostrunner PRIVATE
    ${PROJECT_SOURCE_DIR}/client ${PROJECT_SOURCE_DIR}/server)
target_link_libraries(ostrunner
    PUBLIC pbrpc ostproto
    PRIVATE ostversion)
