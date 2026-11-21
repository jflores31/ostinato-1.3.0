# Debug-only model checker linked into the client (mirrors extra/modeltest/modeltest.pro).
add_library(modeltest STATIC
    modeltest.h
    dynamictreemodel.h
    modeltest.cpp
    dynamictreemodel.cpp
)
target_include_directories(modeltest PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(modeltest PUBLIC Qt6::Widgets Qt6::Test)
