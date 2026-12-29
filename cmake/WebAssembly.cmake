# A toolchain belongs to a whole build tree. Keep the native compiler,
# dependency binaries and CMake cache independent of the browser build.
function(simplegl_add_wasm_target)
    find_program(EMCMAKE emcmake HINTS
        "$ENV{EMSDK}/upstream/emscripten"
        "$ENV{HOME}/.local/opt/emsdk/upstream/emscripten")
    if(NOT EMCMAKE)
        add_custom_target(wasm
            COMMAND ${CMAKE_COMMAND} -E echo "Install Emscripten, source emsdk_env.sh and reconfigure, or set -DEMCMAKE=/path/to/emcmake"
            COMMAND ${CMAKE_COMMAND} -E false VERBATIM)
        return()
    endif()

    set(web "${CMAKE_CURRENT_BINARY_DIR}/wasm")
    set(WASM_BUILD_TYPE Release CACHE STRING "Configuration for the separate wasm target")
    set(WASM_BUILD_JOBS 6 CACHE STRING "Maximum concurrent WebAssembly compilation jobs")
    add_custom_target(wasm
        COMMAND "${EMCMAKE}" "${CMAKE_COMMAND}" -S "${CMAKE_CURRENT_SOURCE_DIR}" -B "${web}"
            -G "Unix Makefiles" "-DCMAKE_BUILD_TYPE=${WASM_BUILD_TYPE}" ${ARGN}
        COMMAND "${CMAKE_COMMAND}" --build "${web}" --parallel "${WASM_BUILD_JOBS}"
        COMMENT "Building ${PROJECT_NAME} for the browser in ${web}"
        USES_TERMINAL VERBATIM)
endfunction()
