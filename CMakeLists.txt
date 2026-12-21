cmake_minimum_required(VERSION 3.21)

project(MyASR LANGUAGES C CXX)

install(CODE "if(NOT CMAKE_INSTALL_CONFIG_NAME STREQUAL \"Release\")
    message(FATAL_ERROR \"Build and install MyASR with --config Release.\")
endif()")

if(NOT MSVC OR NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
    message(FATAL_ERROR "MyASR requires the Microsoft C++ toolchain on Windows x64.")
endif()

include(CTest)

add_library(myasr_core STATIC
    src/cloud/CloudModelSpec.cpp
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
        workbench_selection
    )
        add_test(NAME core.caption.${replay_case} COMMAND caption_replay ${replay_case})
        set_tests_properties(core.caption.${replay_case} PROPERTIES LABELS core)
    endforeach()

    add_executable(session_replay tests/core/SessionReplay.cpp)
    target_link_libraries(session_replay PRIVATE myasr_core)
    target_compile_options(session_replay PRIVATE /W4 /permissive- /utf-8)
    foreach(replay_case IN ITEMS readiness deadline pause_drain settings_recovery capacity
            event_limit tail_history wake_exit concurrent_stop partial_prepare ordered_drafts
            capture_start_race capture_gap_freeze worker_fault drain_cooldown link_clock cloud_retry_limit caption_loss)
        add_test(NAME core.session.${replay_case} COMMAND session_replay ${replay_case})
        set_tests_properties(core.session.${replay_case} PROPERTIES LABELS session)
    endforeach()
endif()
find_package(Qt6 6.8.3 EXACT REQUIRED COMPONENTS Quick QuickControls2 Network)
add_library(myasr_desktop STATIC
    src/resources/SettingsCodec.cpp
    src/resources/SettingsStore.cpp
    src/resources/OcrLogStore.cpp
    src/resources/ThreadReturn.cpp
    src/desktop/AppComposition.cpp
    src/desktop/DesktopViewModel.cpp
    src/desktop/OverlayWindow.cpp
    src/desktop/OcrLayout.cpp
    src/desktop/OcrOverlayWindow.cpp
    src/desktop/OcrController.cpp
    src/ocr/DialogueTracker.cpp
    src/ocr/SentenceGate.cpp
    src/ocr/StrokeChange.cpp
    src/desktop/TrayIcon.cpp
    src/desktop/DesktopAvailability.cpp
)
qt_add_resources(myasr_desktop desktop_qml
    PREFIX "/desktop"
    BASE src/desktop/qml
    FILES src/desktop/qml/Overlay.qml src/desktop/qml/CaptionSurface.qml
          src/desktop/qml/WordTip.qml src/desktop/qml/OcrSurface.qml src/desktop/qml/CaptionEffects.qml
          src/desktop/qml/OverlayButtonVisual.qml src/desktop/qml/WorkbenchIcon.qml
          src/desktop/qml/ThemePalette.qml
          src/desktop/qml/images/myasr.ico
)
qt_add_executable(MyASR WIN32 src/desktop/main.cpp src/desktop/PackageCheck.cpp src/desktop/MyASR.rc)
add_library(myasr_runtime STATIC src/desktop/AppRuntime.cpp src/resources/Diagnostics.cpp)
target_link_libraries(myasr_runtime PUBLIC myasr_workbench_host PRIVATE Qt6::Network)
target_compile_options(myasr_runtime PRIVATE /utf-8 /permissive-)
set_target_properties(MyASR PROPERTIES OUTPUT_NAME FrameMate)
target_link_libraries(MyASR PRIVATE myasr_runtime Qt6::Network)
target_compile_options(MyASR PRIVATE /utf-8)
set_target_properties(myasr_desktop PROPERTIES AUTOMOC ON)
target_link_libraries(myasr_desktop PUBLIC myasr_core Qt6::Quick PRIVATE Qt6::QuickControls2 Wtsapi32 Shell32)
target_compile_options(myasr_desktop PRIVATE /utf-8 /permissive-)
target_compile_definitions(myasr_desktop PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
include(cmake/Workbench.cmake)

if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_executable(workbench_profile EXCLUDE_FROM_ALL tests/desktop/WorkbenchProfile.cpp)
    target_link_libraries(workbench_profile PRIVATE myasr_runtime Qt6::Test psapi)
    target_compile_options(workbench_profile PRIVATE /utf-8)
    add_dependencies(workbench_profile MyASR)
    add_executable(workbench_vm_test tests/desktop/WorkbenchViewModelTest.cpp)
    set_target_properties(workbench_vm_test PROPERTIES AUTOMOC ON)
    target_link_libraries(workbench_vm_test PRIVATE myasr_workbench_host Qt6::Test)
    target_compile_options(workbench_vm_test PRIVATE /utf-8)
    add_test(NAME desktop.workbench_view_model COMMAND workbench_vm_test -o -,txt)
    set_tests_properties(desktop.workbench_view_model PROPERTIES LABELS "desktop;settings" RUN_SERIAL TRUE)
    add_executable(desktop_replay tests/desktop/DesktopReplay.cpp)
    set_target_properties(desktop_replay PROPERTIES AUTOMOC ON)
    target_link_libraries(desktop_replay PRIVATE myasr_desktop Qt6::Test)
    target_compile_options(desktop_replay PRIVATE /utf-8)
    foreach(replay_case IN ITEMS nonactivation review savedPlacement foregroundClick mediaRepair cloudIndicator menuExit menuWorkbench menuWorkbenchForeground)
        add_test(NAME desktop.${replay_case} COMMAND desktop_replay ${replay_case} -o -,txt)
        set_tests_properties(desktop.${replay_case} PROPERTIES LABELS desktop RUN_SERIAL TRUE)
    endforeach()
    set_tests_properties(desktop.mediaRepair PROPERTIES LABELS "desktop;audio")
    set_tests_properties(desktop.foregroundClick desktop.menuWorkbenchForeground PROPERTIES SKIP_RETURN_CODE 77)
endif()

if(BUILD_TESTING)
    add_executable(settings_transaction tests/resources/SettingsTransaction.cpp)
    set_target_properties(settings_transaction PROPERTIES AUTOMOC ON)
    target_link_libraries(settings_transaction PRIVATE myasr_workbench_host Qt6::Test)
    target_compile_options(settings_transaction PRIVATE /utf-8)
    add_test(NAME settings.transaction COMMAND settings_transaction -o -,txt)
    set_tests_properties(settings.transaction PROPERTIES LABELS settings)
endif()

target_sources(myasr_desktop PRIVATE
    src/audio/AudioProcessor.cpp
    src/audio/CaptureQueue.cpp
    src/audio/MfResampler.cpp
    src/audio/WasapiCapture.cpp
    src/audio/WasapiEndpoint.cpp
)
target_link_libraries(myasr_desktop PRIVATE ole32 mfuuid wmcodecdspuuid)
if(BUILD_TESTING)
    function(add_audio_test name source)
        add_executable(audio_${name} tests/audio/${source}.cpp)
        target_link_libraries(audio_${name} PRIVATE myasr_desktop)
        add_test(NAME audio.${name} COMMAND audio_${name})
        set_tests_properties(audio.${name} PROPERTIES LABELS audio)
    endfunction()
    add_audio_test(timeline AudioTimeline)
    add_audio_test(resampler ResamplerTimeline)
    add_audio_test(capture CaptureTimeline)
    add_audio_test(native_prepare PrepareEndpoint)
    foreach(scenario IN ITEMS missing exports dsp release)
        add_test(NAME audio.native_${scenario} COMMAND audio_native_prepare ${scenario})
        set_tests_properties(audio.native_${scenario} PROPERTIES LABELS audio SKIP_RETURN_CODE 77)
    endforeach()
    set_tests_properties(audio.native_prepare PROPERTIES SKIP_RETURN_CODE 77)
endif()
include(cmake/Whisper.cmake)
target_sources(myasr_desktop PRIVATE src/audio/Segmenter.cpp src/audio/SileroVad.cpp src/local/CpuBackend.cpp)
set_property(SOURCE src/local/CpuBackend.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${whisper_SOURCE_DIR}/ggml/src")
target_link_libraries(myasr_desktop PRIVATE whisper)
if(BUILD_TESTING)
    add_executable(segment_replay tests/audio/SegmentReplay.cpp)
    target_link_libraries(segment_replay PRIVATE myasr_desktop whisper)
    add_test(NAME audio.segment_replay COMMAND segment_replay "${vad_model}")
    set_tests_properties(audio.segment_replay PROPERTIES LABELS segment)
endif()

add_library(myasr_net STATIC src/net/WinHttpTransport.cpp src/net/WinHttpDriver.cpp)
target_link_libraries(myasr_net PUBLIC myasr_core PRIVATE Qt6::Core winhttp)
target_compile_definitions(myasr_net PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(myasr_net PRIVATE /utf-8 /W4 /permissive-)
if(BUILD_TESTING)
    add_executable(transport_lifecycle tests/net/TransportLifecycle.cpp)
    target_link_libraries(transport_lifecycle PRIVATE myasr_net)
    foreach(scenario IN ITEMS empty_sink throw_admit throw_sink)
        add_test(NAME transport.${scenario} COMMAND transport_lifecycle ${scenario})
        set_tests_properties(transport.${scenario} PROPERTIES LABELS transport TIMEOUT 15)
    endforeach()
    add_test(NAME transport.lifecycle COMMAND transport_lifecycle)
    add_test(NAME transport.policy COMMAND transport_lifecycle policy)
    add_test(NAME transport.duplex COMMAND transport_lifecycle duplex)
    add_test(NAME transport.collisions COMMAND transport_lifecycle collisions)
    set_tests_properties(transport.lifecycle transport.policy transport.duplex transport.collisions PROPERTIES LABELS transport TIMEOUT 25)

    add_executable(transport_loopback tests/net/TransportLoopback.cpp src/net/WinHttpDriver.cpp)
    target_compile_definitions(transport_loopback PRIVATE MYASR_TEST_LOOPBACK_ONLY NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(transport_loopback PRIVATE myasr_net Qt6::Core winhttp ws2_32)
    add_test(NAME transport.loopback COMMAND transport_loopback)
    add_test(NAME transport.loopback_ws COMMAND transport_loopback websocket)
    add_test(NAME transport.loopback_held COMMAND transport_loopback http delay)
    add_test(NAME transport.loopback_ws_held COMMAND transport_loopback websocket delay)
    add_test(NAME transport.loopback_ws_unauthorized COMMAND transport_loopback websocket unauthorized)
    add_test(NAME transport.loopback_ws_forbidden COMMAND transport_loopback websocket forbidden)
    set_tests_properties(transport.loopback transport.loopback_ws transport.loopback_held transport.loopback_ws_held
        transport.loopback_ws_unauthorized transport.loopback_ws_forbidden PROPERTIES LABELS transport TIMEOUT 15)
endif()

target_sources(myasr_desktop PRIVATE src/resources/ModelCatalog.cpp src/resources/ModelStore.cpp)
target_link_libraries(myasr_desktop PUBLIC myasr_net PRIVATE ntdll)

if(BUILD_TESTING)
    add_executable(model_transaction tests/resources/ModelTransaction.cpp)
    set_target_properties(model_transaction PROPERTIES AUTOMOC ON)
    target_link_libraries(model_transaction PRIVATE myasr_workbench_host Qt6::Test winmm)
    target_compile_options(model_transaction PRIVATE /utf-8)
    add_test(NAME models.transaction COMMAND model_transaction transactions pinsDirectories preservesForeignFile independentRemoval restartAndIntegrity resumeModelProtection settingsButtons -o -,txt)
    add_test(NAME models.recovery COMMAND model_transaction isolatesInvalidIndexRows recoveryPreservesReplacedPayload indexedReplacementIsPreserved oversizedCommitKeepsReadableIndex -o -,txt)
    add_test(NAME models.junction COMMAND model_transaction rejectsDirectoryJunction literalIndexEntry -o -,txt)
    add_test(NAME models.base_lease COMMAND model_transaction realLease -o -,txt)
    set_tests_properties(models.transaction models.recovery models.junction models.base_lease PROPERTIES LABELS models)
    set_tests_properties(models.base_lease PROPERTIES SKIP_RETURN_CODE 77)
endif()

target_sources(myasr_desktop PRIVATE src/local/WhisperWorker.cpp)
set_property(SOURCE src/desktop/AppComposition.cpp APPEND PROPERTY COMPILE_DEFINITIONS
    MYASR_VAD_RELATIVE_PATH="resources/vad/${vad_name}")
add_custom_command(TARGET MyASR POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:MyASR>/resources/vad"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${vad_model}" "$<TARGET_FILE_DIR:MyASR>/resources/vad/${vad_name}"
    VERBATIM)

if(BUILD_TESTING)
    add_executable(whisper_queue tests/local/WhisperQueue.cpp)
    target_link_libraries(whisper_queue PRIVATE myasr_desktop whisper)
    target_compile_options(whisper_queue PRIVATE /utf-8)
    add_test(NAME local.queue COMMAND whisper_queue)
    add_test(NAME local.watchdog COMMAND whisper_queue watchdog)
    add_test(NAME local.contract COMMAND whisper_queue contract)
    add_test(NAME local.drain COMMAND whisper_queue drain)
    add_test(NAME local.cpu COMMAND whisper_queue real)
    # Never replace either production DLL. The test process and its deliberately
    # incompatible first candidate live together in a private executable directory.
    set(cpu_fixture_dir "${CMAKE_CURRENT_BINARY_DIR}/cpu-abi/$<CONFIG>")
    add_library(stale_cpu_backend MODULE tests/local/StaleBackend.cpp)
    target_include_directories(stale_cpu_backend PRIVATE "${whisper_SOURCE_DIR}/ggml/src" "${whisper_SOURCE_DIR}/ggml/include")
    set_target_properties(stale_cpu_backend PROPERTIES OUTPUT_NAME ggml-cpu-haswell LIBRARY_OUTPUT_DIRECTORY "${cpu_fixture_dir}")
    add_executable(cpu_backend_fallback tests/local/CpuBackendFallback.cpp)
    set_target_properties(cpu_backend_fallback PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${cpu_fixture_dir}")
    target_include_directories(cpu_backend_fallback PRIVATE "${whisper_SOURCE_DIR}/ggml/src")
    target_link_libraries(cpu_backend_fallback PRIVATE myasr_desktop ggml)
    add_custom_target(cpu_fallback_libraries
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${cpu_fixture_dir}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "$<TARGET_FILE:ggml>" "$<TARGET_FILE:ggml-base>" "$<TARGET_FILE:ggml-cpu-sse42>" "${cpu_fixture_dir}"
        DEPENDS ggml ggml-base ggml-cpu-sse42 VERBATIM)
    add_dependencies(cpu_backend_fallback stale_cpu_backend cpu_fallback_libraries)
    add_test(NAME local.cpu_abi COMMAND cpu_backend_fallback "$<TARGET_FILE:stale_cpu_backend>")
    set_tests_properties(local.cpu_abi PROPERTIES LABELS local)
    set_tests_properties(local.queue local.watchdog local.contract local.drain local.cpu PROPERTIES LABELS local TIMEOUT 150)
    set_tests_properties(local.cpu PROPERTIES SKIP_RETURN_CODE 77)
endif()
if(BUILD_TESTING)
    add_executable(file_protocol tests/cloud/FileProtocol.cpp)
    target_link_libraries(file_protocol PRIVATE myasr_desktop)
    target_compile_options(file_protocol PRIVATE /utf-8)
    foreach(scenario IN ITEMS protocol capabilities invalid limits failures backoff lifecycle interrupted_repair interrupted_cooldown repair_wake ingress_auth ingress_cooldown ingress_identity ingress_delay ingress_certificate ingress_quota ingress_rate_limit)
        add_test(NAME cloudfile.${scenario} COMMAND file_protocol ${scenario})
        set_tests_properties(cloudfile.${scenario} PROPERTIES LABELS cloudfile TIMEOUT 30)
    endforeach()
endif()
target_sources(myasr_desktop PRIVATE src/cloud/FileTranscriber.cpp)
set_property(SOURCE src/cloud/FileTranscriber.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${whisper_SOURCE_DIR}/examples")
if(BUILD_TESTING)
    add_executable(realtime_protocol tests/cloud/RealtimeProtocol.cpp)
    target_link_libraries(realtime_protocol PRIVATE myasr_desktop)
    target_include_directories(realtime_protocol PRIVATE "${whisper_SOURCE_DIR}/examples")
    target_compile_options(realtime_protocol PRIVATE /utf-8)
    foreach(scenario IN ITEMS handshake send results recovery expired_credential lifecycle bounds native timing relay loss ingress_order late_fault stop_native certificate rotation write_loss rotation_backlog rotation_drain)
        add_test(NAME realtime.${scenario} COMMAND realtime_protocol ${scenario})
        set_tests_properties(realtime.${scenario} PROPERTIES LABELS realtime TIMEOUT 45)
    endforeach()
endif()
target_sources(myasr_desktop PRIVATE src/cloud/RealtimeTranscriber.cpp src/cloud/RealtimeTurnMap.cpp)
set_property(SOURCE src/cloud/RealtimeTranscriber.cpp src/cloud/RealtimeTurnMap.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${whisper_SOURCE_DIR}/examples")

include(cmake/MeCab.cmake)
target_sources(myasr_desktop PRIVATE
    src/lexicon/VocabularyIndex.cpp src/lexicon/Tokenizer.cpp src/lexicon/LexiconWorker.cpp
    src/desktop/WordHitTest.cpp)
target_link_libraries(myasr_desktop PRIVATE myasr_mecab delayimp)
# Static-library consumers only use the delay import when they pull in Tokenizer.
target_link_options(myasr_desktop INTERFACE /DELAYLOAD:libmecab.dll /IGNORE:4199)
add_dependencies(MyASR myasr_lexicon_resources)

if(BUILD_TESTING)
    add_executable(annotation_replay tests/lexicon/AnnotationReplay.cpp)
    set_target_properties(annotation_replay PROPERTIES AUTOMOC ON)
    target_link_libraries(annotation_replay PRIVATE myasr_desktop Qt6::Test)
    target_compile_options(annotation_replay PRIVATE /utf-8)
    target_compile_definitions(annotation_replay PRIVATE
        MYASR_TEST_IPADIC_DIR="${MYASR_MECAB_ROOT}/dic/ipadic")
    add_dependencies(annotation_replay myasr_lexicon_resources)
    add_test(NAME lexicon.replay COMMAND annotation_replay -o -,txt)
    set_tests_properties(lexicon.replay PROPERTIES LABELS lexicon RUN_SERIAL TRUE)

    add_executable(lexicon_measure EXCLUDE_FROM_ALL tests/lexicon/MeasureTokenizer.cpp)
    target_link_libraries(lexicon_measure PRIVATE myasr_desktop Qt6::Core psapi)
    target_compile_options(lexicon_measure PRIVATE /utf-8)
    add_dependencies(lexicon_measure myasr_lexicon_resources)

    set(MYASR_DIALOGUE_CSV "${PROJECT_SOURCE_DIR}/resources/dialogue_2000.csv" CACHE FILEPATH
        "Optional UTF-8 id,text CSV for full dictionary regression")
    if(EXISTS "${MYASR_DIALOGUE_CSV}")
        add_executable(corpus_replay tests/lexicon/CorpusReplay.cpp)
        target_link_libraries(corpus_replay PRIVATE myasr_desktop myasr_mecab)
        add_dependencies(corpus_replay myasr_lexicon_resources)
        add_test(NAME lexicon.corpus COMMAND powershell.exe -NoProfile -ExecutionPolicy Bypass
            -File "${PROJECT_SOURCE_DIR}/tests/lexicon/CorpusReplay.ps1"
            -Executable "$<TARGET_FILE:corpus_replay>"
            -Original "${MYASR_UNIDIC_DIRECTORY}"
            -Compact "$<TARGET_FILE_DIR:corpus_replay>/resources/unidic"
            -Csv "${MYASR_DIALOGUE_CSV}"
            -Resources "${PROJECT_SOURCE_DIR}/resources")
        set_tests_properties(lexicon.corpus PROPERTIES LABELS lexicon TIMEOUT 300)
    endif()
endif()

if(BUILD_TESTING)
    add_executable(app_scenarios tests/integration/AppScenarios.cpp)
    add_dependencies(app_scenarios MyASR)
    set_target_properties(app_scenarios PROPERTIES AUTOMOC ON)
    target_link_libraries(app_scenarios PRIVATE myasr_runtime Qt6::Test Qt6::Network)
    target_compile_options(app_scenarios PRIVATE /utf-8)
    add_test(NAME integration.app COMMAND app_scenarios -o -,txt)
    set_tests_properties(integration.app PROPERTIES LABELS integration RUN_SERIAL TRUE TIMEOUT 120)
    add_test(NAME integration.workbenchLifecycle COMMAND app_scenarios workbenchLifecycle -o -,txt)
    set_tests_properties(integration.workbenchLifecycle PROPERTIES LABELS "desktop;integration" RUN_SERIAL TRUE TIMEOUT 45)
    foreach(case IN ITEMS ocrStartup ocrExclusive)
        add_test(NAME integration.${case} COMMAND app_scenarios ${case} -o -,txt)
        set_tests_properties(integration.${case} PROPERTIES LABELS "ocr;integration" RUN_SERIAL TRUE TIMEOUT 45)
    endforeach()

    include(cmake/OcrInputTest.cmake)
    include(cmake/OcrOverlayTest.cmake)
    if(MYASR_OCR_NATIVE_TESTS)
        add_test(NAME settings.screen_picker COMMAND settings_transaction colorPickerTransactions -o -,txt)
        set_tests_properties(settings.screen_picker PROPERTIES LABELS "settings;desktop;native"
            RUN_SERIAL TRUE ENVIRONMENT "MYASR_NATIVE_PICKER_TEST=1" TIMEOUT 45)
    endif()
endif()

include(cmake/OcrCapture.cmake)
include(cmake/OcrExperiment.cmake)
include(cmake/DeployWindows.cmake)
