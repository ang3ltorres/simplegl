# Imported targets here remain local until we know the requested binary exists.
set(CMAKE_FIND_PACKAGE_TARGETS_GLOBAL OFF)
find_package(SDL3 3.2 CONFIG QUIET)
if(TARGET ${simplegl_sdl_target})
    set(simplegl_system_sdl_usable TRUE PARENT_SCOPE)
else()
    set(simplegl_system_sdl_usable FALSE PARENT_SCOPE)
endif()
