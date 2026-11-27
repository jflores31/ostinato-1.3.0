# Themes: ThemeManager loads themes/<name>.qss and themes/<name>.rcc from the
# directory of ostinato.exe, so they are built and copied next to it.
#
# The upstream themes (QtMaterial and QDarkStyle) ship their .rcc already
# built. The fluent themes are generated from one style sheet template,
# fluent/fluent.qss.in, and one set of SVG icon templates, fluent/icons/, with
# the colour tokens of fluent/<theme>.cmake.

set(theme_dir "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/themes")
file(MAKE_DIRECTORY "${theme_dir}")

set(upstream_themes material-dark material-light qds-dark qds-light)
set(fluent_themes fluent-dark fluent-light)

# Upstream themes: copied at build time, so that .qss edits are picked up
set(upstream_files)
set(upstream_outputs)
foreach(theme IN LISTS upstream_themes)
    foreach(ext qss rcc)
        set(file "${theme}.${ext}")
        add_custom_command(OUTPUT "${theme_dir}/${file}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${CMAKE_CURRENT_SOURCE_DIR}/${file}" "${theme_dir}/${file}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${file}"
            VERBATIM)
        list(APPEND upstream_files "${CMAKE_CURRENT_SOURCE_DIR}/${file}")
        list(APPEND upstream_outputs "${theme_dir}/${file}")
    endforeach()
endforeach()
add_custom_target(ostinato_themes ALL DEPENDS ${upstream_outputs})
add_dependencies(ostinato ostinato_themes)
install(FILES ${upstream_files} DESTINATION "${CMAKE_INSTALL_BINDIR}/themes")

# Writes <dir>/<name>.svg from fluent/icons/<template>.svg.in drawn in <colour>
function(fluent_icon dir name template colour)
    set(FLUENT_STROKE "${colour}")
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/fluent/icons/${template}.svg.in"
                   "${dir}/${name}.svg" @ONLY)
endfunction()

# Fluent themes: style sheet and icons generated at configure time, the icons
# compiled into <theme>.rcc at build time
foreach(theme IN LISTS fluent_themes)
    include("${CMAKE_CURRENT_SOURCE_DIR}/fluent/${theme}.cmake")
    set(FLUENT_THEME "${theme}")
    set(icon_dir "${CMAKE_CURRENT_BINARY_DIR}/${theme}")

    fluent_icon("${icon_dir}" check check "${FLUENT_ON_ACCENT}")
    fluent_icon("${icon_dir}" dash dash "${FLUENT_ON_ACCENT}")
    fluent_icon("${icon_dir}" menu-check check "${FLUENT_TEXT}")
    foreach(direction down up right)
        fluent_icon("${icon_dir}" chevron-${direction} chevron-${direction}
                    "${FLUENT_ICON}")
        fluent_icon("${icon_dir}" chevron-${direction}-disabled
                    chevron-${direction} "${FLUENT_TEXT_DISABLED}")
    endforeach()
    fluent_icon("${icon_dir}" dock-float dock-float "${FLUENT_ICON}")
    fluent_icon("${icon_dir}" dock-close dock-close "${FLUENT_ICON}")

    configure_file(fluent/fluent.qss.in "${theme_dir}/${theme}.qss" @ONLY)
    configure_file(fluent/fluent.qrc.in "${CMAKE_CURRENT_BINARY_DIR}/${theme}.qrc"
                   @ONLY)
    qt_add_binary_resources(ostinato_theme_${theme}
        "${CMAKE_CURRENT_BINARY_DIR}/${theme}.qrc"
        DESTINATION "${theme_dir}/${theme}.rcc")
    add_dependencies(ostinato_themes ostinato_theme_${theme})

    install(FILES "${theme_dir}/${theme}.qss" "${theme_dir}/${theme}.rcc"
            DESTINATION "${CMAKE_INSTALL_BINDIR}/themes")
endforeach()
