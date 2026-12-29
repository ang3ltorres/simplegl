# One NDK toolchain per ABI. A Linux configure still works without an SDK.
function(simplegl_add_android_target target)
    set(sdk "$ENV{ANDROID_HOME}")
    if(NOT sdk)
        set(sdk "$ENV{ANDROID_SDK_ROOT}")
    endif()
    if(NOT sdk)
        set(sdk "$ENV{HOME}/Android/Sdk")
    endif()
    set(SIMPLEGL_ANDROID_SDK "${sdk}" CACHE PATH "Root of the Android SDK")
    set(ndk "$ENV{ANDROID_NDK_HOME}")
    if(NOT ndk)
        file(GLOB installs LIST_DIRECTORIES OFF
            "${SIMPLEGL_ANDROID_SDK}/ndk/*/build/cmake/android.toolchain.cmake")
        if(installs)
            list(SORT installs COMPARE NATURAL ORDER DESCENDING)
            list(GET installs 0 path)
            get_filename_component(ndk "${path}/../../.." ABSOLUTE)
        endif()
    endif()
    if(NOT SIMPLEGL_ANDROID_NDK AND ndk)
        unset(SIMPLEGL_ANDROID_NDK CACHE)
    endif()
    set(SIMPLEGL_ANDROID_NDK "${ndk}" CACHE PATH "Installed Android NDK")
    set(ANDROID_ABIS "arm64-v8a;x86_64" CACHE STRING "Android architectures to build")
    set(ANDROID_BUILD_JOBS 6 CACHE STRING "Parallel compilation jobs per Android build")
    set(toolchain "${SIMPLEGL_ANDROID_NDK}/build/cmake/android.toolchain.cmake")
    if(NOT EXISTS "${toolchain}" OR NOT ANDROID_ABIS)
        add_custom_target(${target}
            COMMAND "${CMAKE_COMMAND}" -E echo "Set SIMPLEGL_ANDROID_NDK to an installed NDK and ANDROID_ABIS to arm64-v8a or x86_64"
            COMMAND "${CMAKE_COMMAND}" -E false VERBATIM)
        return()
    endif()

    set(commands)
    foreach(abi IN LISTS ANDROID_ABIS)
        if(NOT abi MATCHES "^(arm64-v8a|x86_64)$")
            message(FATAL_ERROR "Unsupported ANDROID_ABIS entry: ${abi}")
        endif()
        set(tree "${CMAKE_CURRENT_BINARY_DIR}/android/${abi}")
        list(APPEND commands
            COMMAND "${CMAKE_COMMAND}" -S "${CMAKE_CURRENT_SOURCE_DIR}" -B "${tree}" -G "Unix Makefiles"
                "-DCMAKE_TOOLCHAIN_FILE=${toolchain}" "-DANDROID_ABI=${abi}"
                -DANDROID_PLATFORM=android-26 -DANDROID_STL=c++_static
                -DCMAKE_BUILD_TYPE=Release ${ARGN}
            COMMAND "${CMAKE_COMMAND}" --build "${tree}" --parallel "${ANDROID_BUILD_JOBS}")
    endforeach()
    add_custom_target(${target} ${commands}
        COMMENT "Building ${PROJECT_NAME} for Android" USES_TERMINAL VERBATIM)
endfunction()
