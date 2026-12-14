# Feasibility prototype for the Lictor C++ port.
# See spec/plan/2026-12-13-cpp-migration.md. Not wired into npm or bin/lictor.mjs.
cmake_minimum_required(VERSION 3.24)
project(lictor_cpp VERSION 0.0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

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

if(WIN32)
    message(FATAL_ERROR "lictor_cpp prototype: ConPTY host not written yet (POSIX only)")
endif()

add_library(lictor_core STATIC src/text.cpp src/js_json.cpp src/node_path.cpp src/hooks.cpp src/file_hooks.cpp src/terminal.cpp src/pty_posix.cpp src/sidecar.cpp)
target_include_directories(lictor_core PUBLIC include)
target_link_libraries(lictor_core PUBLIC portus::portus util)
target_compile_options(lictor_core PRIVATE -Wall -Wextra -Werror)
if(COMMAND lorica_harden_target)
    lorica_harden_target(lictor_core)
endif()

add_executable(lictor-cpp src/main.cpp)
target_link_libraries(lictor-cpp PRIVATE lictor_core)
target_compile_options(lictor-cpp PRIVATE -Wall -Wextra -Werror)

include(CTest)
if(BUILD_TESTING)
    add_executable(lictor_tests tests/test_main.cpp)
    target_link_libraries(lictor_tests PRIVATE lictor_core)
    add_test(NAME lictor_tests
             COMMAND lictor_tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/sanitizer-cases.json
                     ${CMAKE_CURRENT_SOURCE_DIR}/tests/node-cases.json)
endif()
