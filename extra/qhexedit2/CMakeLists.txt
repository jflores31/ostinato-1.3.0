# Built as a static library: QHEXEDIT_EXPORTS is intentionally NOT defined,
# so QHEXEDIT_API expands to nothing and no symbols get dllexport'ed.
add_library(qhexedit2 STATIC
    src/chunks.h
    src/commands.h
    src/qhexedit.h
    src/chunks.cpp
    src/commands.cpp
    src/qhexedit.cpp
)
target_include_directories(qhexedit2 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(qhexedit2 PUBLIC Qt6::Widgets)
