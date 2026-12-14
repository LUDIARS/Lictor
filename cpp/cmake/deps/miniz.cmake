# miniz (deflate + CRC-32) for src/session-archive.ts's gzipSync. The release
# zip is the amalgamated miniz.c / miniz.h pair (no CMakeLists.txt), so it is
# built here as a small static library. Only the deflate/inflate core is
# compiled in: no zip archive API, no stdio, and no zlib-compatible names so it
# can never clash with a zlib that another dependency links.
include(FetchContent)
enable_language(C)

FetchContent_Declare(lictor_miniz
    URL https://github.com/richgel999/miniz/releases/download/3.1.0/miniz-3.1.0.zip
    URL_HASH SHA256=f9d3e769ec5fd5583955a3c22eea457fe806be0d507805966d1a5b0410c77dda
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(lictor_miniz)

add_library(lictor_miniz STATIC ${lictor_miniz_SOURCE_DIR}/miniz.c)
# Third-party C: compiled with the toolchain defaults (no -Werror / /WX), and
# the header is a SYSTEM include so the -Werror C++ sources do not trip on it.
target_include_directories(lictor_miniz SYSTEM PUBLIC ${lictor_miniz_SOURCE_DIR})
target_compile_definitions(lictor_miniz PUBLIC
    MINIZ_NO_ARCHIVE_APIS
    MINIZ_NO_STDIO
    MINIZ_NO_TIME
    MINIZ_NO_ZLIB_COMPATIBLE_NAMES)
set_target_properties(lictor_miniz PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(lictor_miniz PRIVATE /utf-8)
endif()

target_link_libraries(lictor_core PUBLIC lictor_miniz)
