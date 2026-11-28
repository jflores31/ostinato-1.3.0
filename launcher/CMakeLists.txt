# Launchers at the top of the Windows distribution (see launcher.cpp):
# Ostinato.exe runs bin\ostinato.exe, Drone.exe runs bin\drone.exe.
# Plain Win32 with a static C runtime: they need no DLL from bin\.

add_executable(ostinato_launcher WIN32 launcher.cpp ostinato_launcher.rc)
add_executable(drone_launcher launcher.cpp drone_launcher.rc)
target_compile_definitions(drone_launcher PRIVATE LAUNCH_DRONE)

foreach(launcher ostinato_launcher drone_launcher)
    target_compile_definitions(${launcher} PRIVATE UNICODE _UNICODE)
    # The .rc files refer to the icon in client/icons
    target_include_directories(${launcher} PRIVATE
                               "${PROJECT_SOURCE_DIR}/client")
    set_target_properties(${launcher} PROPERTIES
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
        # Not next to ostinato.exe and drone.exe: Windows file names ignore
        # case, so Ostinato.exe would replace ostinato.exe
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/launcher")
endforeach()
set_target_properties(ostinato_launcher PROPERTIES OUTPUT_NAME Ostinato)
set_target_properties(drone_launcher PROPERTIES OUTPUT_NAME Drone)

install(TARGETS ostinato_launcher drone_launcher RUNTIME DESTINATION .)
