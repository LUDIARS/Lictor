# Lictor (C++). The TypeScript version was removed on 2026-12-30.
# History: spec/plan/2026-12-13-cpp-migration.md.
cmake_minimum_required(VERSION 3.24)
project(lictor_cpp VERSION 0.0.1 LANGUAGES CXX)

# Warnings stop the build on this repository's own targets (all of them are in
# the compliant list below). Not on MSVC: the Portus headers still warn at /W4.
if(MSVC)
    set(LICTOR_WERROR_DEFAULT OFF)
else()
    set(LICTOR_WERROR_DEFAULT ON)
endif()
option(LUDIARS_CXX_WARNINGS_AS_ERRORS "Treat warnings as errors" ${LICTOR_WERROR_DEFAULT})
# The baseline checks that clang-tidy and Anatomia can read the compile commands.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# The C++ standard, /utf-8, warnings and hardening (AIFormat RULE_CODE_CPP §C4).
# Before every target and add_subdirectory.
include(cmake/LudiarsCxxBaseline.cmake)

# src/fs_rpc.cpp uses std::expected; clang 18 with libstdc++ 13 has none.
include(CheckCXXSourceCompiles)
# The variable is for this check only: targets get the standard from the baseline.
set(CMAKE_CXX_STANDARD ${LUDIARS_CXX_STANDARD})
check_cxx_source_compiles("
#include <version>
#ifndef __cpp_lib_expected
#error
#endif
int main() { return 0; }" LICTOR_HAS_STD_EXPECTED)
unset(CMAKE_CXX_STANDARD)
if(NOT LICTOR_HAS_STD_EXPECTED)
    message(FATAL_ERROR "std::expected is missing: use GCC 13+, clang 19+ (or libc++) or MSVC 2022+")
endif()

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

# The version is the one line in cpp/VERSION (it came from package.json until
# the TypeScript version was removed).
file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/VERSION LICTOR_VERSION_FROM_PACKAGE LIMIT_COUNT 1)
string(STRIP "${LICTOR_VERSION_FROM_PACKAGE}" LICTOR_VERSION_FROM_PACKAGE)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/VERSION)

add_library(lictor_core STATIC)
# Every source is listed here: a new file is built only after it is added.
target_sources(lictor_core PRIVATE
    src/active_repos.cpp
    src/agy_binding.cpp
    src/agy_database.cpp
    src/agy_pty.cpp
    src/agy_steps.cpp
    src/agy_transcript.cpp
    src/agy_turns.cpp
    src/agy_wire.cpp
    src/answer_code.cpp
    src/ask_json.cpp
    src/ask_marker.cpp
    src/ask_marker_activation.cpp
    src/ask_question_hook.cpp
    src/ask_question_relay.cpp
    src/attach/attach_args.cpp
    src/attach/attach_delivery.cpp
    src/attach/attach_hook.cpp
    src/attach/attach_mailbox.cpp
    src/attach/attach_policy.cpp
    src/attach/attach_port.cpp
    src/attach/attach_reactor.cpp
    src/attach/attach_registry.cpp
    src/attach/attach_runtime.cpp
    src/attach/deliver_hook.cpp
    src/attach/run_attached.cpp
    src/auto_title.cpp
    src/chat_input.cpp
    src/claude_json.cpp
    src/claude_session_launch.cpp
    src/client.cpp
    src/codex_app_server_client.cpp
    src/codex_app_server_session.cpp
    src/codex_config_file.cpp
    src/codex_event_frames.cpp
    src/codex_launch_policy.cpp
    src/codex_resume_binding.cpp
    src/codex_session_bootstrap.cpp
    src/codex_transcript_successor.cpp
    src/collaboration_transport.cpp
    src/concordia.cpp
    src/concordia_session.cpp
    src/concordia_types.cpp
    src/conflict_watcher.cpp
    src/contracts/contract_runtime.cpp
    src/cost_one_shot.cpp
    src/delegation_inject.cpp
    src/delivery_channel.cpp
    src/event_reactor.cpp
    src/exit_deadline.cpp
    src/fs_rpc.cpp
    src/graceful_exit.cpp
    src/grok_transcript_frames.cpp
    src/grok_transcript_pin.cpp
    src/grok_turn_frames.cpp
    src/harness_hook.cpp
    src/hook_post.cpp
    src/http.cpp
    src/implementation_bind.cpp
    src/service_operation.cpp
    src/initial_prompt.cpp
    src/initial_prompt_echo.cpp
    src/inject_origin.cpp
    src/inject_report.cpp
    src/js_date.cpp
    src/js_json.cpp
    src/jsutil.cpp
    src/launch_stages.cpp
    src/lictor_command.cpp
    src/link/client.cpp
    src/link/message.cpp
    src/link/server.cpp
    src/live_state.cpp
    src/local_agent/compaction.cpp
    src/local_agent/config.cpp
    src/local_agent/hooks.cpp
    src/local_agent/index.cpp
    src/local_agent/ollama.cpp
    src/local_agent/repl.cpp
    src/local_agent/transcript.cpp
    src/memory_loader.cpp
    src/meta.cpp
    src/node_path.cpp
    src/notification_hook.cpp
    src/osc.cpp
    src/pending_question_gate.cpp
    src/pending_stat_instructions.cpp
    src/pending_tasks.cpp
    src/permission_answer.cpp
    src/permission_audit.cpp
    src/permission_audit_report.cpp
    src/permission_evasion.cpp
    src/permission_hold.cpp
    src/permission_hook.cpp
    src/permission_log.cpp
    src/permission_notify.cpp
    src/permission_pending.cpp
    src/permission_rules.cpp
    src/permission_runtime.cpp
    src/platform.cpp
    src/pr_submit.cpp
    src/process.cpp
    src/process_tree.cpp
    src/provider.cpp
    src/provider_runtime_metadata.cpp
    src/pty.cpp
    src/repo_origin.cpp
    src/report_append_error.cpp
    src/rt.cpp
    src/runtime_model_effort.cpp
    src/send_file_hook.cpp
    src/send_file_relay.cpp
    src/session_archive.cpp
    src/session_channel.cpp
    src/delivery_guard.cpp
    src/handled_events.cpp
    src/session_collaboration.cpp
    src/session_dir.cpp
    src/session_end_skill.cpp
    src/session_event_relay.cpp
    src/session_id_hook.cpp
    src/session_identity_env.cpp
    src/session_secret.cpp
    src/session_shutdown.cpp
    src/session_state_authority.cpp
    src/session_state_skill.cpp
    src/session_store.cpp
    src/sidecar.cpp
    src/sidecar_chains.cpp
    src/skill_injector.cpp
    src/spawn_context.cpp
    src/startup_inject_gate.cpp
    src/stat.cpp
    src/structor/structor_runner.cpp
    src/structor/worktree_request.cpp
    src/submit_watchdog.cpp
    src/task_inquiry.cpp
    src/task_relay.cpp
    src/task_set_args.cpp
    src/task_set_repo.cpp
    src/terminal.cpp
    src/text.cpp
    src/transcript_path_report.cpp
    src/transcript_sink.cpp
    src/transcript_tail.cpp
    src/turn_result.cpp
    src/user_activity.cpp
    src/version.cpp
    src/vestigium.cpp
    src/work_chains.cpp
    src/working_target_relay.cpp
    src/workspace_trust_seed.cpp
    src/wrap.cpp
)
# <name>_win.cpp / <name>_posix.cpp hold the per-platform half of a source.
if(WIN32)
    target_sources(lictor_core PRIVATE
        src/fs_stat_win.cpp
        src/jsutil_win.cpp
        src/link/os_access_win.cpp
        src/link/pipe_win.cpp
        src/platform_win.cpp
        src/process_win.cpp
        src/pty_win.cpp
        src/signals_win.cpp
        src/win_text_win.cpp
    )
else()
    target_sources(lictor_core PRIVATE
        src/fs_stat_posix.cpp
        src/jsutil_posix.cpp
        src/link/os_access_posix.cpp
        src/link/pipe_posix.cpp
        src/platform_posix.cpp
        src/process_posix.cpp
        src/pty_posix.cpp
        src/signals_posix.cpp
    )
endif()
# Used by src/version.cpp only.
target_compile_definitions(lictor_core PRIVATE LICTOR_VERSION_STRING="${LICTOR_VERSION_FROM_PACKAGE}")
target_include_directories(lictor_core PUBLIC include)
target_link_libraries(lictor_core PUBLIC ludiars_cxx_usage portus::portus PRIVATE ludiars_cxx_warnings)
if(WIN32)
    target_link_libraries(lictor_core PUBLIC advapi32 shell32 userenv)
else()
    target_link_libraries(lictor_core PUBLIC util)
endif()
# Lorica's hardening covers Windows and Linux and refuses any other platform. On
# macOS the toolchain's own defaults apply, and the configure step says so.
if(APPLE)
    message(STATUS "Lictor: Lorica hardening does not support ${CMAKE_SYSTEM_NAME}; building with the toolchain defaults")
else()
    lorica_harden_target(lictor_core)
endif()

# Third-party libraries, one file each under cmake/deps/ (FetchContent with a
# pinned URL and hash). Each file links its library into lictor_core.
include(cmake/deps/miniz.cmake)
include(cmake/deps/sqlite.cmake)

add_executable(lictor-cpp src/main.cpp)
target_link_libraries(lictor-cpp PRIVATE lictor_core ludiars_cxx_usage ludiars_cxx_warnings)

# The link to a session registry: a process of its own account that holds Lictor's key for the service
# link (Celeritas). lictor-cpp only speaks to it over a pipe, so it needs neither. Off by default: the
# packages do not carry the link until the registry is in use. Celeritas' contracts runtime
# (Lorica::contracts) is a shared library, which has to lie beside lictor-link on Windows.
option(LICTOR_BUILD_REGISTRY_LINK "Build lictor-link and its tests" OFF)
if(LICTOR_BUILD_REGISTRY_LINK)
    include(cmake/deps/celeritas.cmake)
    add_library(lictor_registry STATIC src/link/settings.cpp src/registry/registry_link.cpp)
    target_link_libraries(lictor_registry PUBLIC ludiars_cxx_usage lictor_core PRIVATE Celeritas::celeritas ludiars_cxx_warnings)
    lorica_harden_target(lictor_registry)
    add_executable(lictor-link src/link/link_main.cpp)
    target_link_libraries(lictor-link PRIVATE lictor_registry ludiars_cxx_usage ludiars_cxx_warnings)
    ludiars_cxx_mark_warnings_compliant(lictor_registry lictor-link)
    lictor_copy_contracts_runtime(lictor-link)
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(lictor_tests tests/test_main.cpp tests/test_session_secret.cpp tests/test_permission_answer.cpp tests/test_service_operation.cpp tests/test_session_registry.cpp
        tests/test_launch_stages.cpp tests/test_work_chains.cpp tests/test_link_pipe.cpp tests/test_handled_events.cpp)
    target_link_libraries(lictor_tests PRIVATE lictor_core ludiars_cxx_usage ludiars_cxx_warnings)
    ludiars_cxx_mark_warnings_compliant(lictor_tests)
    add_test(NAME lictor_tests
             COMMAND lictor_tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/sanitizer-cases.json
                     ${CMAKE_CURRENT_SOURCE_DIR}/tests/node-cases.json)
    if(LICTOR_BUILD_REGISTRY_LINK)
        find_package(OpenSSL 3 REQUIRED COMPONENTS Crypto)
        add_executable(lictor_registry_tests tests/test_registry_link.cpp tests/link_fakes.cpp)
        target_link_libraries(lictor_registry_tests PRIVATE lictor_registry Celeritas::celeritas OpenSSL::Crypto ludiars_cxx_usage ludiars_cxx_warnings)
        ludiars_cxx_mark_warnings_compliant(lictor_registry_tests)
        lictor_copy_contracts_runtime(lictor_registry_tests)
        add_test(NAME lictor_registry_tests COMMAND lictor_registry_tests)
        set_tests_properties(lictor_registry_tests PROPERTIES TIMEOUT 120)
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            find_package(OpenSSL 3 REQUIRED COMPONENTS SSL)
            add_executable(lictor_registry_v4 tests/test_registry_v4.cpp tests/link_fakes.cpp)
            target_link_libraries(lictor_registry_v4 PRIVATE lictor_registry Celeritas::celeritas OpenSSL::SSL ludiars_cxx_usage ludiars_cxx_warnings)
            ludiars_cxx_mark_warnings_compliant(lictor_registry_v4)
            function(lictor_v4_case id)
                add_test(NAME sfpc4.${id} COMMAND lictor_registry_v4 ${id})
                set_tests_properties(sfpc4.${id} PROPERTIES TIMEOUT 25 LABELS sfpc4)
            endfunction()
            foreach(side request response)
                foreach(id 0501 0502 0503 0901 0902 0903 0904 0905 0906 0907 0908 0909 090a 090b 090c 090d 090e 090f
                           fragment order duplicate timeout crc zero-id limit length)
                    lictor_v4_case(${side}.${id})
                endforeach()
            endforeach()
            foreach(id 0901 0902 0903 0904 0905 0906 0907)
                lictor_v4_case(response.error-${id})
            endforeach()
            foreach(id request.unknown request.invalid-auth response.bad-messages response.bad-reply response.duplicate-answer
                       both.v3 both.parallel both.expired both.reconnect
                       request.direct request.unapproved request.mismatch response.no-ledger response.replayed
                       response.conflict response.changed-pin both.restart both.concurrent)
                lictor_v4_case(${id})
            endforeach()
        endif()
        # Needs an administrator and several accounts: tests/link-accounts.sh and .ps1 run it, not ctest.
        add_executable(lictor_link_accounts_test tests/link_accounts_test.cpp tests/link_fakes.cpp $<IF:$<BOOL:${WIN32}>,tests/run_as_win.cpp,tests/run_as_posix.cpp>)
        target_link_libraries(lictor_link_accounts_test PRIVATE lictor_registry Celeritas::celeritas OpenSSL::Crypto ludiars_cxx_usage ludiars_cxx_warnings)
        ludiars_cxx_mark_warnings_compliant(lictor_link_accounts_test)
        lictor_copy_contracts_runtime(lictor_link_accounts_test)
    endif()
endif()

ludiars_cxx_mark_warnings_compliant(lictor_core lictor-cpp)
ludiars_cxx_check_targets(PREFIX lictor MODE FATAL_ERROR)
