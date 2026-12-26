# Celeritas (LUDIARS): the link between services on one PC, with mutual TLS. It uses the portus and
# Lorica targets that are already here; Lorica must be built with its contracts runtime.
include(FetchContent)

set(CELERITAS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(celeritas
    GIT_REPOSITORY https://github.com/LUDIARS/Celeritas.git
    GIT_TAG e59ac62f2c1635d1f325eebc95b90a10e45600d0)
FetchContent_MakeAvailable(celeritas)

# Windows finds the contracts runtime only beside the executable or on PATH.
function(lictor_copy_contracts_runtime target)
    if(WIN32)
        add_custom_command(TARGET ${target} POST_BUILD COMMAND_EXPAND_LISTS
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_RUNTIME_DLLS:${target}> $<TARGET_FILE_DIR:${target}>)
    endif()
endfunction()
