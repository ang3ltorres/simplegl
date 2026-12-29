# Audio, networking and compression can be used without the renderer. Each
# standalone component must propagate the same ABI to its consumer.
foreach(target IN ITEMS simplegl simplegl_audio simplegl_network simplegl_compression)
    if(TARGET ${target})
        target_compile_options(${target} INTERFACE -fwasm-exceptions)
        target_link_options(${target} INTERFACE -fwasm-exceptions -sALLOW_MEMORY_GROWTH=1)
    endif()
endforeach()

# The same ES 3 shaders and buffers map directly to WebGL 2.
target_link_options(simplegl INTERFACE -sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2)
if(SIMPLEGL_BUILD_PHYSICS)
    target_link_options(simplegl INTERFACE -sSTACK_SIZE=1048576)
endif()
if(SIMPLEGL_BUILD_AUDIO)
    # Streaming decoders can exceed the 64 KiB default even without Jolt.
    target_link_options(simplegl_audio INTERFACE -sSTACK_SIZE=1048576)
    # Web Audio uses Emscripten's EM_ASM macro in the C backend.
    set_target_properties(simplegl_audio PROPERTIES C_EXTENSIONS ON)
    target_compile_definitions(simplegl_audio PRIVATE MA_ENABLE_WEBAUDIO)
endif()
if(SIMPLEGL_BUILD_NETWORK)
    target_link_libraries(simplegl_network PRIVATE websocket.js)
endif()
