include(FetchContent)

if(SIMPLEGL_BUILD_COMPRESSION)
    FetchContent_Declare(simplegl_lz4
        URL https://codeload.github.com/lz4/lz4/tar.gz/refs/tags/v1.10.0
        URL_HASH SHA256=537512904744b35e232912055ccf8ec66d768639ff3abe5788d90d792ec5f48b
        TLS_VERIFY TRUE
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR simplegl-source-only)
    FetchContent_MakeAvailable(simplegl_lz4)
endif()

if(SIMPLEGL_BUILD_NETWORK AND NOT EMSCRIPTEN)
    FetchContent_Declare(simplegl_enet
        URL https://codeload.github.com/lsalzman/enet/tar.gz/refs/tags/v1.3.18
        URL_HASH SHA256=28603c895f9ed24a846478180ee72c7376b39b4bb1287b73877e5eae7d96b0dd
        TLS_VERIFY TRUE
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR simplegl-source-only)
    FetchContent_MakeAvailable(simplegl_enet)
    add_subdirectory("${simplegl_enet_SOURCE_DIR}" "${simplegl_enet_BINARY_DIR}" EXCLUDE_FROM_ALL)
endif()

# Image decoding is a separate object in the core archive: applications that
# upload only raw pixels do not pull the decoder into their executable.
FetchContent_Declare(simplegl_stb
    URL https://codeload.github.com/nothings/stb/tar.gz/6b5799bae8a1fe3792691ef4b72ae26434c3e799
    URL_HASH SHA256=87e9ecd2d2e0cb8fa35bf5a93ea6ca3999595ea4f0a4738ed1aac0a34cbd4da9
    TLS_VERIFY TRUE
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR simplegl-source-only)
FetchContent_MakeAvailable(simplegl_stb)

if(SIMPLEGL_BUILD_3D)
    FetchContent_Declare(simplegl_fastgltf
        URL https://codeload.github.com/spnda/fastgltf/tar.gz/b19b9b410bfe17be11cb64819b59ad1f6a9a18e2
        URL_HASH SHA256=fa55b4b4a22959899b4185a13d7607d811e09f80c8c355105d8fd10c69565e50
        TLS_VERIFY TRUE
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    function(simplegl_fetch_fastgltf)
        set(BUILD_SHARED_LIBS OFF)
        set(FASTGLTF_ENABLE_INSTALL ON)
        set(FASTGLTF_ENABLE_EXAMPLES OFF)
        set(FASTGLTF_ENABLE_TESTS OFF)
        set(FASTGLTF_ENABLE_DOCS OFF)
        set(FASTGLTF_ENABLE_CPP_MODULES OFF)
        set(FASTGLTF_ENABLE_FUZZING OFF)
        set(FASTGLTF_USE_64BIT_FLOAT OFF)
        # Upstream CMake caches and hash-checks its pinned amalgamations.
        set(CMAKE_DISABLE_FIND_PACKAGE_simdjson ON)
        set(CMAKE_DISABLE_FIND_PACKAGE_simdutf ON)
        set(FASTGLTF_DOWNLOAD_SIMDJSON ON)
        set(FASTGLTF_DOWNLOAD_SIMDUTF ON)
        FetchContent_MakeAvailable(simplegl_fastgltf)
        foreach(target fastgltf fastgltf_simdjson fastgltf_simdutf)
            if(NOT TARGET ${target})
                continue()
            endif()
            target_compile_options(${target} PRIVATE -Wno-undef -Wno-missing-declarations)
            if(SIMPLEGL_OPTIMIZE_SIZE)
                target_compile_options(${target} PRIVATE $<$<NOT:$<CONFIG:Debug>>:-Os>
                    -ffunction-sections -fdata-sections)
            endif()
        endforeach()
        if(TARGET fastgltf_simdutf)
            target_compile_options(fastgltf_simdutf PRIVATE -Wno-unused-function)
        endif()
        set(simplegl_fastgltf_SOURCE_DIR "${simplegl_fastgltf_SOURCE_DIR}" PARENT_SCOPE)
    endfunction()
    simplegl_fetch_fastgltf()

    # The amalgamated source downloads omit their top-level license files.
    function(simplegl_fetch_license name url hash)
        set(path "${CMAKE_CURRENT_BINARY_DIR}/licenses/${name}")
        if(EXISTS "${path}")
            file(SHA256 "${path}" actual_hash)
            if(actual_hash STREQUAL hash)
                return()
            endif()
        endif()
        file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/licenses")
        file(DOWNLOAD "${url}" "${path}.tmp" TLS_VERIFY ON EXPECTED_HASH "SHA256=${hash}")
        file(RENAME "${path}.tmp" "${path}")
    endfunction()
    simplegl_fetch_license(simdjson-LICENSE
        https://raw.githubusercontent.com/simdjson/simdjson/v5.3.0/LICENSE
        5fa8894e890bd77958f93b165433e0fb0dffa5bc982bfb147e4748e95bad24e5)
    simplegl_fetch_license(simdutf-LICENSE
        https://raw.githubusercontent.com/simdutf/simdutf/v9.3.3/LICENSE-MIT
        fc8dbc04e03ad4efc08a647ffe7f995b811a95bc04c0e85a56d5277c6593fa5f)
endif()

if(SIMPLEGL_BUILD_PHYSICS)
    function(simplegl_fetch_jolt)
        # Build only the CPU physics library. Keep x86-64 at its baseline SIMD level.
        set(JPH_BUILD_SHARED_LIBS OFF)
        set(CROSS_PLATFORM_DETERMINISTIC ON)
        set(OVERRIDE_CXX_FLAGS OFF)
        set(INTERPROCEDURAL_OPTIMIZATION OFF)
        set(GENERATE_DEBUG_SYMBOLS OFF)
        set(CPP_RTTI_ENABLED ${SIMPLEGL_SANITIZERS})
        set(ENABLE_INSTALL OFF)
        set(ENABLE_ALL_WARNINGS OFF)
        set(ENABLE_OBJECT_STREAM OFF)
        set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF)
        set(PROFILER_IN_DEBUG_AND_RELEASE OFF)
        set(JPH_USE_CPU_COMPUTE OFF)
        set(JPH_USE_DX12 OFF)
        set(JPH_USE_VK OFF)
        set(JPH_USE_MTL OFF)
        set(USE_WASM_SIMD ${EMSCRIPTEN})
        foreach(feature IN ITEMS SSE4_1 SSE4_2 AVX AVX2 AVX512 LZCNT TZCNT F16C FMADD)
            set(USE_${feature} OFF)
        endforeach()

        FetchContent_Declare(jolt_physics
            URL https://codeload.github.com/jrouwe/JoltPhysics/tar.gz/refs/tags/v5.7.0
            URL_HASH SHA256=9a0a405f2375dc4bd9f72486c56e1cbc7794c6a62e42fc48fadea45dfc93dacc
            TLS_VERIFY TRUE
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE
            SOURCE_SUBDIR Build
        )
        FetchContent_MakeAvailable(jolt_physics)
        target_include_directories(Jolt SYSTEM INTERFACE "$<BUILD_INTERFACE:${jolt_physics_SOURCE_DIR}>")
        set_target_properties(Jolt PROPERTIES EXPORT_NAME jolt)
        if(SIMPLEGL_OPTIMIZE_SIZE)
            target_compile_options(Jolt PRIVATE $<$<NOT:$<CONFIG:Debug>>:-Os>
                -ffunction-sections -fdata-sections)
        endif()
        set(jolt_physics_SOURCE_DIR "${jolt_physics_SOURCE_DIR}" PARENT_SCOPE)
    endfunction()
    simplegl_fetch_jolt()
endif()

if(SIMPLEGL_STATIC_SDL)
    set(simplegl_sdl_target SDL3::SDL3-static)
else()
    set(simplegl_sdl_target SDL3::SDL3-shared)
endif()

if(simplegl_need_text)
    FetchContent_Declare(simplegl_freetype
        URL https://codeload.github.com/freetype/freetype/tar.gz/0a0221a1347e2f1e07c395263540026e9a0aa7c7
        URL_HASH SHA256=11cd478953fc1d382f20a233b8e2aed6c31b47cbf0568c4bdb3334bcc1550698
        TLS_VERIFY TRUE
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR simplegl-source-only)
    FetchContent_MakeAvailable(simplegl_freetype)
endif()
include("${CMAKE_CURRENT_LIST_DIR}/SDLDependency.cmake")

if(SIMPLEGL_BUILD_AUDIO)
    # The pinned miniaudio distribution includes stb_vorbis, so Ogg support
    # needs no separate unversioned download or system codec library.
    FetchContent_Declare(simplegl_miniaudio
        URL https://codeload.github.com/mackron/miniaudio/tar.gz/877ea4a7c2601c7b0f2a44e83dfac42e6470fea6
        URL_HASH SHA256=b142cefa199ec27cfe77c5da7514d4a82fdc208444dd0abef947efeada14b60d
        TLS_VERIFY TRUE
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR simplegl-source-only)
    FetchContent_MakeAvailable(simplegl_miniaudio)
endif()
