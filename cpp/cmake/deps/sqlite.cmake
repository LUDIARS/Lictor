# SQLite (node:sqlite replacement for src/agy-database.ts).
#
# sqlite.org is not reachable from every build host, so the official
# amalgamation is taken from the SQLite3 Multiple Ciphers release archive,
# which ships the unmodified upstream sqlite3.c / sqlite3.h next to its own
# cipher build. Only the upstream files are compiled here:
# SQLITE_SOURCE_ID "2025-07-30 19:33:53 4d8adfb30e03f9cf27f800a2c1ba3c48fb4ca1b08b0f5ed59a4d5ecbf45e20a3"
# (SQLite 3.50.4).
enable_language(C)
include(FetchContent)

FetchContent_Declare(lictor_sqlite_src
    URL https://github.com/utelle/SQLite3MultipleCiphers/releases/download/v2.2.4/sqlite3mc-2.2.4-sqlite-3.50.4-amalgamation.zip
    URL_HASH SHA256=60f90e7c20c4dc8d842f48492fab9a6b238b9f75279317c965f509ec7ac90536
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(lictor_sqlite_src)

# MSVC_RUNTIME_LIBRARY is initialised from CMAKE_MSVC_RUNTIME_LIBRARY (/MT),
# so the library matches the rest of the static link.
add_library(thirdparty_sqlite3 STATIC ${lictor_sqlite_src_SOURCE_DIR}/sqlite3.c)
target_include_directories(thirdparty_sqlite3 SYSTEM PUBLIC ${lictor_sqlite_src_SOURCE_DIR})
target_compile_definitions(thirdparty_sqlite3 PRIVATE
    SQLITE_THREADSAFE=1
    SQLITE_OMIT_LOAD_EXTENSION
    SQLITE_DEFAULT_FOREIGN_KEYS=1)
# Third-party C: never -Werror, and do not drown the build in its warnings.
if(MSVC)
    target_compile_options(thirdparty_sqlite3 PRIVATE /w)
else()
    target_compile_options(thirdparty_sqlite3 PRIVATE -w)
    find_package(Threads REQUIRED)
    target_link_libraries(thirdparty_sqlite3 PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
endif()
set_target_properties(thirdparty_sqlite3 PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_link_libraries(lictor_core PUBLIC thirdparty_sqlite3)
