cmake_minimum_required(VERSION 3.24)
project(simplegl VERSION 0.1.0 LANGUAGES C CXX)

include(cmake/WebAssembly.cmake)
include(cmake/Android.cmake)
if(EMSCRIPTEN)
    set(simplegl_backend web)
    set(SIMPLEGL_STATIC_SDL ON)
    set(SIMPLEGL_USE_SYSTEM_SDL OFF)
    # C libraries using setjmp (FreeType) must agree with C++ exception handling.
    add_compile_options(-fwasm-exceptions)
    add_link_options(-fwasm-exceptions)
elseif(ANDROID)
    set(simplegl_backend native)
    set(SIMPLEGL_STATIC_SDL OFF)
    set(SIMPLEGL_USE_SYSTEM_SDL OFF)
    set(SIMPLEGL_BUILD_EXAMPLES OFF)
    set(SIMPLEGL_BUILD_TESTS OFF)
elseif(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "simplegl supports Linux, Android and WebAssembly (Emscripten)")
elseif(NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR NOT CMAKE_C_COMPILER_ID STREQUAL "GNU")
    message(FATAL_ERROR "Use GCC/G++ (-DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++)")
else()
    set(simplegl_backend native)
endif()

option(SIMPLEGL_BUILD_EXAMPLES "Build rendering/audio demos, benchmark, Pong, and the 3D scene" ${PROJECT_IS_TOP_LEVEL})
option(SIMPLEGL_BUILD_TESTS "Build rendering, audio, and gameplay tests" ${PROJECT_IS_TOP_LEVEL})
option(SIMPLEGL_OPTIMIZE_SIZE "Optimize simplegl and its tools for size" OFF)
option(SIMPLEGL_ENABLE_IPO "Enable link-time optimization" OFF)
option(SIMPLEGL_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(SIMPLEGL_STATIC_SDL "Link the installed static SDL3 instead of shared SDL3" OFF)
option(SIMPLEGL_BUILD_AUDIO "Build WAV, FLAC, Ogg Vorbis, and MP3 playback using miniaudio" ON)
option(SIMPLEGL_BUILD_TEXT "Build TrueType text rendering using FreeType" ON)
option(SIMPLEGL_BUILD_3D "Build 3D rendering and glTF loading" ON)
option(SIMPLEGL_BUILD_PHYSICS "Build Jolt physics support into the core library" ON)
option(SIMPLEGL_BUILD_COMPRESSION "Build LZ4 block compression" OFF)
option(SIMPLEGL_BUILD_NETWORK "Build multiplayer transport support" ON)

set(simplegl_need_text ${SIMPLEGL_BUILD_TEXT})
if(SIMPLEGL_BUILD_EXAMPLES AND SIMPLEGL_BUILD_3D)
    # The 3D demo always draws a text overlay.
    set(simplegl_need_text ON)
endif()

include(cmake/Dependencies.cmake)

if(SIMPLEGL_ENABLE_IPO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT simplegl_ipo_supported OUTPUT simplegl_ipo_error)
    if(NOT simplegl_ipo_supported)
        message(FATAL_ERROR "IPO is unavailable: ${simplegl_ipo_error}")
    endif()
endif()

function(simplegl_configure target)
    set_target_properties(${target} PROPERTIES CXX_EXTENSIONS OFF)
    target_compile_options(${target} PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow)
    if(SIMPLEGL_OPTIMIZE_SIZE)
        target_compile_options(${target} PRIVATE $<$<NOT:$<CONFIG:Debug>>:-Os>
            -ffunction-sections -fdata-sections)
        target_link_options(${target} PRIVATE -Wl,--gc-sections)
    endif()
    if(SIMPLEGL_ENABLE_IPO)
        set_property(TARGET ${target} PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
    endif()
    if(SIMPLEGL_SANITIZERS)
        target_compile_options(${target} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(${target} PUBLIC -fsanitize=address,undefined)
    endif()
endfunction()

add_library(simplegl STATIC src/renderer.cpp src/platform/${simplegl_backend}.cpp
    src/sprite.cpp src/image.cpp src/stb_image_backend.c)
add_library(simplegl::simplegl ALIAS simplegl)
target_compile_features(simplegl PUBLIC cxx_std_20 PRIVATE c_std_99)
set_target_properties(simplegl PROPERTIES CXX_EXTENSIONS OFF C_EXTENSIONS OFF)
target_include_directories(simplegl PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_link_libraries(simplegl PUBLIC ${simplegl_sdl_target})
target_include_directories(simplegl SYSTEM PRIVATE ${simplegl_stb_SOURCE_DIR})
# Build only common 2D formats, with no floating point/HDR conversion paths.
target_compile_definitions(simplegl PRIVATE STBI_ONLY_PNG STBI_ONLY_JPEG STBI_ONLY_BMP STBI_ONLY_TGA
    STBI_NO_HDR STBI_NO_LINEAR)
set_source_files_properties(src/stb_image_backend.c PROPERTIES COMPILE_OPTIONS -w)
simplegl_configure(simplegl)

# Matrix transforms and terrain are also used by physics-only clients.
# Keep them in separate archive members so 2D executables pay no link cost.
if(SIMPLEGL_BUILD_PHYSICS OR SIMPLEGL_BUILD_3D)
    target_sources(simplegl PRIVATE src/math3d.cpp src/height_field.cpp)
endif()

if(SIMPLEGL_BUILD_PHYSICS)
    target_sources(simplegl PRIVATE src/physics.cpp src/simulation_math.cpp)
    # Keep the controller subclass on Jolt's RTTI setting.
    if(NOT SIMPLEGL_SANITIZERS)
        set_property(SOURCE src/physics.cpp APPEND PROPERTY COMPILE_OPTIONS -fno-rtti)
    endif()
    # Match the deterministic Jolt build in controller and terrain math.
    target_compile_options(simplegl PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-ffp-contract=off>)
    target_link_libraries(simplegl PRIVATE Jolt::Jolt)
endif()

if(SIMPLEGL_BUILD_3D)
    add_library(simplegl_3d STATIC src/mesh3d.cpp src/gltf.cpp)
    add_library(simplegl::three_d ALIAS simplegl_3d)
    set_target_properties(simplegl_3d PROPERTIES EXPORT_NAME three_d)
    target_link_libraries(simplegl_3d PUBLIC simplegl::simplegl PRIVATE fastgltf::fastgltf)
    target_include_directories(simplegl_3d SYSTEM PRIVATE ${simplegl_fastgltf_SOURCE_DIR}/include)
    target_compile_options(simplegl_3d PRIVATE -ffp-contract=off)
    simplegl_configure(simplegl_3d)
endif()

if(simplegl_need_text)
    include(cmake/FreeType.cmake)
endif()

if(SIMPLEGL_BUILD_AUDIO)
    add_library(simplegl_audio STATIC src/audio.cpp src/miniaudio_backend.c)
    add_library(simplegl::audio ALIAS simplegl_audio)
    set_target_properties(simplegl_audio PROPERTIES EXPORT_NAME audio C_EXTENSIONS OFF)
    target_compile_features(simplegl_audio PUBLIC cxx_std_20 PRIVATE c_std_99)
    target_include_directories(simplegl_audio PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>)
    target_include_directories(simplegl_audio SYSTEM PRIVATE ${simplegl_miniaudio_SOURCE_DIR})
    target_compile_definitions(simplegl_audio PRIVATE MA_NO_ENCODING
        MA_NO_GENERATION MA_ENABLE_ONLY_SPECIFIC_BACKENDS)
    simplegl_configure(simplegl_audio)
    # Upstream C implementation is compiled once; keep its warnings separate
    # from the strict warning policy used for our own C++ wrapper.
    set_source_files_properties(src/miniaudio_backend.c PROPERTIES COMPILE_OPTIONS -w)
endif()

if(SIMPLEGL_BUILD_COMPRESSION)
    add_library(simplegl_compression STATIC src/compression.cpp "${simplegl_lz4_SOURCE_DIR}/lib/lz4.c")
    add_library(simplegl::compression ALIAS simplegl_compression)
    set_target_properties(simplegl_compression PROPERTIES EXPORT_NAME compression C_EXTENSIONS OFF)
    target_compile_features(simplegl_compression PUBLIC cxx_std_20 PRIVATE c_std_99)
    target_include_directories(simplegl_compression PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>)
    target_include_directories(simplegl_compression SYSTEM PRIVATE "${simplegl_lz4_SOURCE_DIR}/lib")
    set_source_files_properties("${simplegl_lz4_SOURCE_DIR}/lib/lz4.c" PROPERTIES COMPILE_OPTIONS -w)
    simplegl_configure(simplegl_compression)
endif()

if(SIMPLEGL_BUILD_NETWORK)
    add_library(simplegl_network STATIC src/platform/${simplegl_backend}_network.cpp)
    add_library(simplegl::network ALIAS simplegl_network)
    set_target_properties(simplegl_network PROPERTIES EXPORT_NAME network)
    target_compile_features(simplegl_network PUBLIC cxx_std_20)
    target_include_directories(simplegl_network PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>)
    simplegl_configure(simplegl_network)
endif()

# Keep system libraries and host-specific link options together.
include(cmake/platform/${simplegl_backend}.cmake)

# Prefer the local demo font. A source-only checkout can run all text
# examples and tests with a proportional TrueType font from the system.
if(NOT EMSCRIPTEN AND simplegl_need_text AND (SIMPLEGL_BUILD_EXAMPLES OR SIMPLEGL_BUILD_TESTS))
    find_file(SIMPLEGL_PONG_FONT
        NAMES COMIC.TTF DejaVuSans.ttf LiberationSans-Regular.ttf
        PATHS "${CMAKE_CURRENT_SOURCE_DIR}/tests/assets"
              /usr/share/fonts/truetype/dejavu /usr/share/fonts/TTF
              /usr/share/fonts/truetype/liberation /usr/share/fonts/truetype/liberation2
        NO_DEFAULT_PATH
        DOC "TrueType font used by example overlays and text tests")
    if(NOT EXISTS "${SIMPLEGL_PONG_FONT}")
        message(FATAL_ERROR "Choose a proportional TrueType font with -DSIMPLEGL_PONG_FONT=/path/to/font.ttf")
    endif()
endif()

if(SIMPLEGL_BUILD_EXAMPLES)
    add_executable(simplegl_demo examples/demo.cpp)
    target_link_libraries(simplegl_demo PRIVATE simplegl::simplegl)
    simplegl_configure(simplegl_demo)
    if(EMSCRIPTEN)
        set_target_properties(simplegl_demo PROPERTIES SUFFIX ".html")
    endif()
endif()

if(SIMPLEGL_BUILD_EXAMPLES AND NOT EMSCRIPTEN)
    add_executable(simplegl_render_texture examples/render_texture.cpp)
    target_link_libraries(simplegl_render_texture PRIVATE simplegl::simplegl)
    simplegl_configure(simplegl_render_texture)
    add_executable(simplegl_benchmark examples/benchmark.cpp)
    target_link_libraries(simplegl_benchmark PRIVATE simplegl::simplegl)
    simplegl_configure(simplegl_benchmark)
    if(SIMPLEGL_BUILD_TEXT)
        add_executable(simplegl_pong examples/pong.cpp)
        target_link_libraries(simplegl_pong PRIVATE simplegl::text)
        simplegl_configure(simplegl_pong)
        set_property(TARGET simplegl_pong APPEND PROPERTY LINK_DEPENDS "${SIMPLEGL_PONG_FONT}")
        add_custom_command(TARGET simplegl_pong POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:simplegl_pong>/assets"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SIMPLEGL_PONG_FONT}"
                "$<TARGET_FILE_DIR:simplegl_pong>/assets/COMIC.TTF" VERBATIM)
        if(SIMPLEGL_BUILD_AUDIO)
            target_link_libraries(simplegl_pong PRIVATE simplegl::audio)
            target_compile_definitions(simplegl_pong PRIVATE SIMPLEGL_PONG_AUDIO)
        endif()
    endif()
    if(SIMPLEGL_BUILD_AUDIO)
        add_executable(simplegl_audio_player examples/audio_player.cpp)
        target_link_libraries(simplegl_audio_player PRIVATE simplegl::audio)
        simplegl_configure(simplegl_audio_player)
    endif()
    if(SIMPLEGL_BUILD_3D)
        add_executable(simplegl_scene3d examples/scene3d.cpp)
        target_link_libraries(simplegl_scene3d PRIVATE simplegl::three_d simplegl::text)
        simplegl_configure(simplegl_scene3d)
        set(simplegl_scene_asset_dir "${CMAKE_CURRENT_SOURCE_DIR}/examples/assets/scene3d")
        set(simplegl_scene_assets
            "${simplegl_scene_asset_dir}/cube.glb"
            "${simplegl_scene_asset_dir}/floor.glb"
            "${simplegl_scene_asset_dir}/pyramid.glb")
        set_property(TARGET simplegl_scene3d APPEND PROPERTY LINK_DEPENDS
            ${simplegl_scene_assets} "${SIMPLEGL_PONG_FONT}")
        add_custom_command(TARGET simplegl_scene3d POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:simplegl_scene3d>/assets/scene3d"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${simplegl_scene_assets}
                "$<TARGET_FILE_DIR:simplegl_scene3d>/assets/scene3d"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SIMPLEGL_PONG_FONT}"
                "$<TARGET_FILE_DIR:simplegl_scene3d>/assets/COMIC.TTF" VERBATIM)
    endif()
endif()

if(SIMPLEGL_BUILD_TESTS)
    enable_testing()
    if(SIMPLEGL_BUILD_COMPRESSION)
        add_executable(simplegl_compression_tests tests/compression_tests.cpp)
        target_link_libraries(simplegl_compression_tests PRIVATE simplegl::compression)
        simplegl_configure(simplegl_compression_tests)
        add_test(NAME simplegl.compression COMMAND simplegl_compression_tests)
    endif()
    if(SIMPLEGL_BUILD_PHYSICS)
        add_executable(simplegl_physics_tests tests/physics_tests.cpp)
        target_link_libraries(simplegl_physics_tests PRIVATE simplegl::simplegl)
        simplegl_configure(simplegl_physics_tests)
        add_test(NAME simplegl.physics COMMAND simplegl_physics_tests)
    endif()
    if(SIMPLEGL_BUILD_AUDIO)
        add_executable(simplegl_audio_tests tests/audio_tests.cpp)
        target_link_libraries(simplegl_audio_tests PRIVATE simplegl::audio)
        set(audio_fixtures "${CMAKE_CURRENT_SOURCE_DIR}/tests/assets")
        if(EMSCRIPTEN)
            foreach(file IN ITEMS invalid.ogg tone.wav tone.ogg tone.mp3 tone.flac)
                target_link_options(simplegl_audio_tests PRIVATE
                    "SHELL:--embed-file \"${audio_fixtures}/${file}@/audio/${file}\"")
                set_property(TARGET simplegl_audio_tests APPEND PROPERTY LINK_DEPENDS "${audio_fixtures}/${file}")
            endforeach()
            set(audio_fixtures "/audio")
        endif()
        target_compile_definitions(simplegl_audio_tests PRIVATE SIMPLEGL_AUDIO_FIXTURES="${audio_fixtures}")
        simplegl_configure(simplegl_audio_tests)
        add_test(NAME simplegl.audio COMMAND simplegl_audio_tests)
        set_tests_properties(simplegl.audio PROPERTIES TIMEOUT 30)
    endif()
    if(SIMPLEGL_BUILD_EXAMPLES)
        add_executable(simplegl_pong_tests tests/pong_tests.cpp)
        target_compile_features(simplegl_pong_tests PRIVATE cxx_std_20)
        target_include_directories(simplegl_pong_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/examples)
        simplegl_configure(simplegl_pong_tests)
        add_test(NAME simplegl.pong COMMAND simplegl_pong_tests)
    endif()
endif()
# The other tests need a window and an OpenGL ES context. The headless
# checks above also run under the Emscripten SDK's Node emulator.
if(SIMPLEGL_BUILD_TESTS AND NOT EMSCRIPTEN)
    add_executable(simplegl_tests tests/render_tests.cpp)
    target_link_libraries(simplegl_tests PRIVATE simplegl::simplegl PkgConfig::GLES)
    simplegl_configure(simplegl_tests)
    target_compile_definitions(simplegl_tests PRIVATE SIMPLEGL_IMAGE_ASSETS="${CMAKE_CURRENT_SOURCE_DIR}/tests/assets/images")
    add_test(NAME simplegl.render COMMAND simplegl_tests)
    set_tests_properties(simplegl.render PROPERTIES TIMEOUT 60)
    if(SIMPLEGL_BUILD_3D)
        target_link_libraries(simplegl_tests PRIVATE simplegl::three_d)
        target_compile_definitions(simplegl_tests PRIVATE SIMPLEGL_TEST_3D)
        add_executable(simplegl_mesh3d_tests tests/mesh3d_tests.cpp)
        target_link_libraries(simplegl_mesh3d_tests PRIVATE simplegl::three_d)
        target_compile_definitions(simplegl_mesh3d_tests PRIVATE
            SIMPLEGL_SCENE_ASSETS="${CMAKE_CURRENT_SOURCE_DIR}/examples/assets/scene3d"
            SIMPLEGL_GLTF_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/assets")
        simplegl_configure(simplegl_mesh3d_tests)
        add_test(NAME simplegl.mesh3d COMMAND simplegl_mesh3d_tests)
        set_tests_properties(simplegl.mesh3d PROPERTIES TIMEOUT 60)
        if(TARGET simplegl_scene3d AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/assets/sarge.glb")
            add_test(NAME simplegl.sarge COMMAND simplegl_scene3d --hidden --frames 30
                --gltf "${CMAKE_CURRENT_SOURCE_DIR}/tests/assets/sarge.glb")
            set_tests_properties(simplegl.sarge PROPERTIES TIMEOUT 60)
        endif()
    endif()
    if(SIMPLEGL_BUILD_TEXT)
        target_link_libraries(simplegl_tests PRIVATE simplegl::text)
        target_compile_definitions(simplegl_tests PRIVATE SIMPLEGL_TEST_TEXT
            SIMPLEGL_TEST_FONT="${SIMPLEGL_PONG_FONT}")
        add_executable(simplegl_font_tests tests/font_tests.cpp)
        target_link_libraries(simplegl_font_tests PRIVATE simplegl::text)
        target_compile_definitions(simplegl_font_tests PRIVATE
            SIMPLEGL_TEST_FONT="${SIMPLEGL_PONG_FONT}"
            SIMPLEGL_INVALID_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/assets/invalid.ogg")
        simplegl_configure(simplegl_font_tests)
        add_test(NAME simplegl.font COMMAND simplegl_font_tests)
        set_tests_properties(simplegl.font PROPERTIES TIMEOUT 60)
    endif()
endif()

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
install(TARGETS simplegl EXPORT simpleglTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
if(SIMPLEGL_BUILD_COMPRESSION)
    install(TARGETS simplegl_compression EXPORT simpleglTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(FILES ${simplegl_lz4_SOURCE_DIR}/lib/LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/simplegl/lz4)
endif()
if(SIMPLEGL_BUILD_NETWORK)
    install(TARGETS simplegl_network EXPORT simpleglTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
endif()
if(SIMPLEGL_BUILD_NETWORK AND NOT EMSCRIPTEN)
    install(TARGETS enet EXPORT simpleglTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(FILES ${simplegl_enet_SOURCE_DIR}/LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/simplegl/enet)
endif()
if(SIMPLEGL_BUILD_PHYSICS)
    install(TARGETS Jolt EXPORT simpleglTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}/simplegl)
    install(FILES ${jolt_physics_SOURCE_DIR}/LICENSE
        DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/simplegl/jolt)
endif()
if(SIMPLEGL_BUILD_3D)
    install(TARGETS simplegl_3d EXPORT simpleglTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(FILES ${simplegl_fastgltf_SOURCE_DIR}/LICENSE.md
        ${CMAKE_CURRENT_BINARY_DIR}/licenses/simdjson-LICENSE
        ${CMAKE_CURRENT_BINARY_DIR}/licenses/simdutf-LICENSE
        DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/simplegl/fastgltf)
endif()
if(SIMPLEGL_BUILD_AUDIO)
    install(TARGETS simplegl_audio EXPORT simpleglTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(FILES ${simplegl_miniaudio_SOURCE_DIR}/LICENSE
        DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/simplegl RENAME miniaudio-LICENSE)
    install(FILES ${simplegl_miniaudio_SOURCE_DIR}/extras/stb_vorbis.c
        DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/simplegl)
endif()
if(simplegl_need_text)
    install(TARGETS simplegl_text EXPORT simpleglTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(FILES ${simplegl_freetype_SOURCE_DIR}/LICENSE.TXT
        ${simplegl_freetype_SOURCE_DIR}/docs/FTL.TXT
        DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/simplegl/freetype)
endif()
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/simplegl)
install(FILES ${simplegl_stb_SOURCE_DIR}/LICENSE ${simplegl_stb_SOURCE_DIR}/stb_image.h
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/simplegl/stb_image)
configure_package_config_file(cmake/simpleglConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/simpleglConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/simplegl)
write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/simpleglConfigVersion.cmake
    VERSION ${PROJECT_VERSION} COMPATIBILITY SameMajorVersion)
install(EXPORT simpleglTargets NAMESPACE simplegl:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/simplegl)
install(FILES cmake/SDLDependency.cmake DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/simplegl)
install(DIRECTORY cmake/sdl-probe DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/simplegl)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/simpleglConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/simpleglConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/simplegl)

if(PROJECT_IS_TOP_LEVEL AND NOT CMAKE_CROSSCOMPILING)
    foreach(option IN ITEMS BUILD_EXAMPLES BUILD_TESTS BUILD_AUDIO BUILD_TEXT BUILD_3D BUILD_PHYSICS
                            BUILD_COMPRESSION BUILD_NETWORK OPTIMIZE_SIZE)
        list(APPEND cross_options "-DSIMPLEGL_${option}=${SIMPLEGL_${option}}")
    endforeach()
    simplegl_add_wasm_target(${cross_options})
    simplegl_add_android_target(android ${cross_options})
endif()
