# Qt Test unit tests, one executable per test case, run through CTest.
# Qt's bin dir is prepended to PATH so the tests find the Qt DLLs.

function(ost_add_test name)
    cmake_parse_arguments(ARG "" "" "SOURCES;LIBS;INCLUDES" ${ARGN})
    add_executable(${name} ${name}.cpp ${ARG_SOURCES})
    target_include_directories(${name} PRIVATE ${ARG_INCLUDES})
    target_link_libraries(${name} PRIVATE Qt6::Test ${ARG_LIBS})
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${QT6_INSTALL_PREFIX}/bin")
endfunction()

ost_add_test(tst_params
    SOURCES ${PROJECT_SOURCE_DIR}/client/params.cpp
    INCLUDES ${PROJECT_SOURCE_DIR}/client
    LIBS ostversion Qt6::Core)

ost_add_test(tst_userscript
    SOURCES linkstubs.cpp
    LIBS ostproto ostversion)
