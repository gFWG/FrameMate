cmake_minimum_required(VERSION 3.21)

project(MyASR LANGUAGES CXX)

if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "MyASR requires the Microsoft C++ toolchain on Windows x64.")
endif()

include(CTest)

add_library(myasr_core STATIC
    src/core/SessionController.cpp
    src/core/ResultInbox.cpp
    src/core/CaptionReducer.cpp
    src/core/HistoryStore.cpp
)
target_include_directories(myasr_core PUBLIC src)
target_compile_features(myasr_core PUBLIC cxx_std_20)
set_target_properties(myasr_core PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(myasr_core PRIVATE /W4 /permissive- /utf-8)

if(BUILD_TESTING)
    add_executable(caption_replay tests/core/CaptionReplay.cpp)
    target_link_libraries(caption_replay PRIVATE myasr_core)
    target_compile_options(caption_replay PRIVATE /W4 /permissive- /utf-8)

    foreach(replay_case IN ITEMS
        out_of_order_finals
        deferred_eviction
        draft_ordering
        text_limits
        fault_settlement
        protocol_faults
        buffered_gap_conflict
        buffered_terminal_epoch
        terminal_race
        gap_release
        open_limit
        versioned_annotations
        retained_annotation_candidates
        default_history_limit
    )
        add_test(NAME core.caption.${replay_case} COMMAND caption_replay ${replay_case})
        set_tests_properties(core.caption.${replay_case} PROPERTIES LABELS core)
    endforeach()

    add_executable(session_replay tests/core/SessionReplay.cpp)
    target_link_libraries(session_replay PRIVATE myasr_core)
    target_compile_options(session_replay PRIVATE /W4 /permissive- /utf-8)
    foreach(replay_case IN ITEMS readiness deadline pause_drain settings_recovery capacity
            event_limit tail_history wake_exit concurrent_stop partial_prepare ordered_drafts
            capture_start_race worker_fault drain_cooldown)
        add_test(NAME core.session.${replay_case} COMMAND session_replay ${replay_case})
        set_tests_properties(core.session.${replay_case} PROPERTIES LABELS session)
    endforeach()
endif()
