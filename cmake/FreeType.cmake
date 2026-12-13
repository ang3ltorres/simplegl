# Follow FreeType's documented custom-build procedure (docs/INSTALL.ANY).
# The dependency is private and its objects are included in our text archive,
# so installed consumers do not need a separate FreeType binary or download.
set(simplegl_ft_config_dir "${CMAKE_CURRENT_BINARY_DIR}/freetype-config")
file(MAKE_DIRECTORY "${simplegl_ft_config_dir}")
file(READ "${simplegl_freetype_SOURCE_DIR}/include/freetype/config/ftoption.h" simplegl_ft_options)
foreach(option IN ITEMS
        FT_CONFIG_OPTION_USE_LZW FT_CONFIG_OPTION_USE_ZLIB FT_CONFIG_OPTION_USE_BZIP2
        FT_CONFIG_OPTION_USE_PNG FT_CONFIG_OPTION_USE_HARFBUZZ FT_CONFIG_OPTION_USE_BROTLI
        FT_CONFIG_OPTION_SVG FT_CONFIG_OPTION_POSTSCRIPT_NAMES FT_CONFIG_OPTION_ADOBE_GLYPH_LIST
        FT_CONFIG_OPTION_MAC_FONTS FT_CONFIG_OPTION_GUESSING_EMBEDDED_RFORK
        TT_CONFIG_OPTION_EMBEDDED_BITMAPS TT_CONFIG_OPTION_COLOR_LAYERS
        TT_CONFIG_OPTION_POSTSCRIPT_NAMES TT_CONFIG_OPTION_BDF)
    string(REGEX REPLACE "#[ \t]*define[ \t]+${option}([ \t\r]*\n)"
        "/* ${option} disabled by simplegl */\\1" simplegl_ft_options "${simplegl_ft_options}")
endforeach()
# configure_file preserves timestamps when this generated configuration is unchanged.
set(simplegl_ft_options_input "${simplegl_ft_config_dir}/options.in")
file(WRITE "${simplegl_ft_options_input}" "${simplegl_ft_options}")
configure_file("${simplegl_ft_options_input}" "${simplegl_ft_config_dir}/simplegl_ftoptions.h" COPYONLY)
configure_file("${CMAKE_CURRENT_LIST_DIR}/freetype-config/simplegl_ftmodules.h"
    "${simplegl_ft_config_dir}/simplegl_ftmodules.h" COPYONLY)

function(simplegl_freetype_headers target)
    target_include_directories(${target} SYSTEM PRIVATE
        "${simplegl_freetype_SOURCE_DIR}/include" "${simplegl_ft_config_dir}")
    target_compile_definitions(${target} PRIVATE FT2_BUILD_LIBRARY
        FT_CONFIG_MODULES_H="simplegl_ftmodules.h" FT_CONFIG_OPTIONS_H="simplegl_ftoptions.h")
endfunction()

add_library(simplegl_freetype_backend OBJECT
    ${simplegl_freetype_SOURCE_DIR}/src/base/ftbase.c
    ${simplegl_freetype_SOURCE_DIR}/src/base/ftinit.c
    ${simplegl_freetype_SOURCE_DIR}/src/base/ftsystem.c
    ${simplegl_freetype_SOURCE_DIR}/src/base/ftdebug.c
    ${simplegl_freetype_SOURCE_DIR}/src/base/ftbitmap.c
    ${simplegl_freetype_SOURCE_DIR}/src/base/ftmm.c
    ${simplegl_freetype_SOURCE_DIR}/src/sfnt/sfnt.c
    ${simplegl_freetype_SOURCE_DIR}/src/truetype/truetype.c
    ${simplegl_freetype_SOURCE_DIR}/src/smooth/smooth.c)
set_target_properties(simplegl_freetype_backend PROPERTIES C_STANDARD 99 C_EXTENSIONS OFF)
simplegl_freetype_headers(simplegl_freetype_backend)
simplegl_configure(simplegl_freetype_backend)
target_compile_options(simplegl_freetype_backend PRIVATE -w) # Upstream C sources.

add_library(simplegl_text STATIC src/font.cpp $<TARGET_OBJECTS:simplegl_freetype_backend>)
add_library(simplegl::text ALIAS simplegl_text)
set_target_properties(simplegl_text PROPERTIES EXPORT_NAME text)
target_link_libraries(simplegl_text PUBLIC simplegl::simplegl PRIVATE m)
simplegl_freetype_headers(simplegl_text)
simplegl_configure(simplegl_text)
