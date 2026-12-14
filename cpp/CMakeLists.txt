# Feasibility prototype for the Lictor C++ port.
# See spec/plan/2026-12-13-cpp-migration.md. Not wired into npm or bin/lictor.mjs.
cmake_minimum_required(VERSION 3.24)
project(lictor_cpp VERSION 0.0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Windows: link the C++ runtime statically (/MT) so lictor-cpp.exe runs as a
# single file without the VC++ redistributable. Set before Portus is added so
# every static library in the link uses the same runtime; Lorica and OpenSSL
# must be built the same way (CI: -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded,
# vcpkg triplet x64-windows-static).
option(LICTOR_STATIC_CRT "MSVC: link the C++ runtime statically" ON)
if(MSVC AND LICTOR_STATIC_CRT)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    set(OPENSSL_MSVC_STATIC_RT ON)
endif()

# Portus (LUDIARS/Portus cpp/) supplies the event loop, HTTP server, fetch,
# WebSocket client and JSON. Lorica comes in through Portus' find_package.
set(PORTUS_SOURCE_DIR "" CACHE PATH "LUDIARS/Portus cpp/ checkout")
if(NOT TARGET portus::portus)
    if(NOT EXISTS "${PORTUS_SOURCE_DIR}/CMakeLists.txt")
        message(FATAL_ERROR "Set PORTUS_SOURCE_DIR to a Portus cpp/ directory")
    endif()
    set(PORTUS_BUILD_TESTS OFF)
    set(PORTUS_BUILD_EXAMPLES OFF)
    add_subdirectory("${PORTUS_SOURCE_DIR}" portus EXCLUDE_FROM_ALL)
endif()

# Windows builds the hooks, the cli and the sidecar; `wrap` needs the ConPTY
# host (Phase 2) and says so at run time.
# Every src/**/*.cpp except the entry point; the pty host is per platform.
file(GLOB_RECURSE LICTOR_CORE_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
list(REMOVE_ITEM LICTOR_CORE_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp)
if(WIN32)
    list(FILTER LICTOR_CORE_SOURCES EXCLUDE REGEX ".*_posix\\.cpp$")
else()
    list(FILTER LICTOR_CORE_SOURCES EXCLUDE REGEX ".*_win\\.cpp$")
endif()

if(MSVC)
    # /utf-8: the sources hold Japanese string literals.
    set(LICTOR_WARNINGS /W4 /utf-8 /permissive- /EHsc /Zc:__cplusplus)
    option(LICTOR_WERROR "Treat warnings as errors" OFF)
    if(LICTOR_WERROR)
        list(APPEND LICTOR_WARNINGS /WX)
    endif()
else()
    set(LICTOR_WARNINGS -Wall -Wextra)
    option(LICTOR_WERROR "Treat warnings as errors" ON)
    if(LICTOR_WERROR)
        list(APPEND LICTOR_WARNINGS -Werror)
    endif()
endif()

# The version comes from package.json (src/version.ts reads it at run time).
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/../package.json LICTOR_PACKAGE_JSON)
string(JSON LICTOR_VERSION_FROM_PACKAGE GET "${LICTOR_PACKAGE_JSON}" version)

add_library(lictor_core STATIC ${LICTOR_CORE_SOURCES})
target_compile_definitions(lictor_core PUBLIC LICTOR_VERSION_STRING="${LICTOR_VERSION_FROM_PACKAGE}")
target_include_directories(lictor_core PUBLIC include)
target_link_libraries(lictor_core PUBLIC portus::portus)
if(WIN32)
    target_compile_definitions(lictor_core PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(lictor_core PUBLIC shell32 userenv)
else()
    target_link_libraries(lictor_core PUBLIC util)
endif()
target_compile_options(lictor_core PRIVATE ${LICTOR_WARNINGS})
if(COMMAND lorica_harden_target)
    lorica_harden_target(lictor_core)
endif()

# Third-party libraries, one file each under cmake/deps/ (FetchContent with a
# pinned URL and hash). Each file links its library into lictor_core.
file(GLOB LICTOR_DEP_MODULES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/cmake/deps/*.cmake)
list(SORT LICTOR_DEP_MODULES)
foreach(dep IN LISTS LICTOR_DEP_MODULES)
    include(${dep})
endforeach()

add_executable(lictor-cpp src/main.cpp)
target_link_libraries(lictor-cpp PRIVATE lictor_core)
target_compile_options(lictor-cpp PRIVATE ${LICTOR_WARNINGS})

include(CTest)
if(BUILD_TESTING)
    add_executable(lictor_tests tests/test_main.cpp)
    target_link_libraries(lictor_tests PRIVATE lictor_core)
    target_compile_options(lictor_tests PRIVATE ${LICTOR_WARNINGS})
    add_test(NAME lictor_tests
             COMMAND lictor_tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/sanitizer-cases.json
                     ${CMAKE_CURRENT_SOURCE_DIR}/tests/node-cases.json)
endif()
