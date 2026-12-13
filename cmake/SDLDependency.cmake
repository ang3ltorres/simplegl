# Shared by the source build and the installed package. The caller supplies
# simplegl_sdl_target, including whether that package needs static/shared SDL.
include(FetchContent)
option(SIMPLEGL_USE_SYSTEM_SDL "Reuse an installed compatible SDL3 when available" ON)

if(NOT TARGET ${simplegl_sdl_target} AND SIMPLEGL_USE_SYSTEM_SDL)
    # Probe in a child directory: a partial SDL installation must not leave
    # imported headers/targets behind and prevent the source fallback.
    add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/sdl-probe"
                     "${CMAKE_CURRENT_BINARY_DIR}/sdl-probe" EXCLUDE_FROM_ALL)
    if(simplegl_system_sdl_usable)
        find_package(SDL3 3.2 CONFIG REQUIRED)
    endif()
endif()

if(NOT TARGET ${simplegl_sdl_target})
    if(TARGET SDL3::Headers)
        message(FATAL_ERROR "Parent project provided partial SDL3 targets without ${simplegl_sdl_target}")
    endif()
    if(NOT CMAKE_C_COMPILER_LOADED)
        enable_language(C)
    endif()
    message(STATUS "simplegl: fetching and building pinned SDL3 3.4.2")
    if(simplegl_sdl_target STREQUAL "SDL3::SDL3-static")
        set(SDL_STATIC ON CACHE BOOL "" FORCE)
        set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    else()
        set(SDL_STATIC OFF CACHE BOOL "" FORCE)
        set(SDL_SHARED ON CACHE BOOL "" FORCE)
    endif()
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(SDL_INSTALL ON CACHE BOOL "" FORCE)
    FetchContent_Declare(simplegl_sdl3
        URL https://codeload.github.com/libsdl-org/SDL/tar.gz/683181b47cfabd293e3ea409f838915b8297a4fd
        URL_HASH SHA256=f5b3a3b27ae296da479ab4642c456ff620d268e65d642bdfc934aa210107593f
        TLS_VERIFY TRUE
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(simplegl_sdl3)
else()
    message(STATUS "simplegl: reusing ${simplegl_sdl_target}")
endif()
