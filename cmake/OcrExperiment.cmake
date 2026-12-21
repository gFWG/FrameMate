# Fixed OCR runtime, model and experimental tests. This module is included
# after MeCab.cmake so all consumers use the same per-configuration directory.
set(MYASR_OCR_EXPERIMENT_ROOT "" CACHE PATH "SDK and weight cache created by PrepareOcrExperiment.ps1")
if(NOT MYASR_OCR_EXPERIMENT_ROOT)
    set(MYASR_OCR_EXPERIMENT_ROOT "${PROJECT_SOURCE_DIR}/out/ocr-deps" CACHE PATH
        "SDK and weight cache created by PrepareOcrExperiment.ps1" FORCE)
endif()
set(ort_dir "${MYASR_OCR_EXPERIMENT_ROOT}/onnxruntime-win-x64-1.23.2")
set(MYASR_COMPACT_OPENCV_ROOT "${PROJECT_SOURCE_DIR}/out/ocr-compact/opencv/build" CACHE PATH
    "OpenCV installation built by PrepareCompactOpenCV.ps1")
set(cv_dir "${MYASR_COMPACT_OPENCV_ROOT}")
set(cv_bin_dir "${cv_dir}/x64/vc17/bin")
set(cv_lib_dir "${cv_dir}/x64/vc17/lib")
set(ocr_model_dir "${MYASR_OCR_EXPERIMENT_ROOT}/model")
set(cv_lib "opencv_world4120$<$<CONFIG:Debug>:d>")

function(myasr_verify_ocr_file path digest)
    if(NOT EXISTS "${path}")
        message(FATAL_ERROR "Missing OCR dependency: ${path}. Run tools/PrepareOcrExperiment.ps1.")
    endif()
    file(SHA256 "${path}" actual)
    if(NOT actual STREQUAL digest)
        message(FATAL_ERROR "Incorrect OCR dependency digest: ${path}")
    endif()
endfunction()
myasr_verify_ocr_file("${ocr_model_dir}/det/inference.onnx"
    d73e0058b7a8086bbd57f3d10b8bcd4ff95363f67e06e2762b5e814fe9c9410e)
myasr_verify_ocr_file("${ocr_model_dir}/det/inference.yml"
    193f435274bf9f0b5f71a929bbfbcf148282df7e633b34e7c373e8f44741b516)
myasr_verify_ocr_file("${ocr_model_dir}/rec/inference.onnx"
    5435fd747c9e0efe15a96d0b378d5bd157e9492ed8fd80edf08f30d02fa24634)
myasr_verify_ocr_file("${ocr_model_dir}/rec/inference.yml"
    ab078671bb49f06228eadccd34f1bb501e157f7a047095ffb943ba81512c77d1)
myasr_verify_ocr_file("${ort_dir}/lib/onnxruntime.dll"
    dec964ab1ee36cc9b0ae247d13b376627992fc57dec0454354017ab8fd84f1ea)
set(cv_hash_manifest "${cv_dir}/myasr-opencv-sha256.txt")
if(NOT EXISTS "${cv_hash_manifest}")
    message(FATAL_ERROR "Missing compact OpenCV manifest: ${cv_hash_manifest}. Run tools/PrepareCompactOpenCV.ps1.")
endif()
file(STRINGS "${cv_hash_manifest}" cv_hashes)
list(LENGTH cv_hashes cv_hash_count)
if(NOT cv_hash_count EQUAL 2)
    message(FATAL_ERROR "Invalid compact OpenCV manifest: ${cv_hash_manifest}")
endif()
list(GET cv_hashes 0 cv_release_hash)
list(GET cv_hashes 1 cv_debug_hash)
myasr_verify_ocr_file("${cv_bin_dir}/opencv_world4120.dll" "${cv_release_hash}")
myasr_verify_ocr_file("${cv_bin_dir}/opencv_world4120d.dll" "${cv_debug_hash}")
foreach(path IN ITEMS
        "${ort_dir}/include/onnxruntime_cxx_api.h" "${ort_dir}/lib/onnxruntime.lib"
        "${ort_dir}/lib/onnxruntime.dll" "${ort_dir}/LICENSE" "${ort_dir}/ThirdPartyNotices.txt"
        "${cv_dir}/include/opencv2/core.hpp" "${cv_dir}/LICENSE"
        "${cv_dir}/etc/licenses/SoftFloat-COPYING.txt"
        "${cv_lib_dir}/opencv_world4120.lib"
        "${cv_lib_dir}/opencv_world4120d.lib"
        "${cv_bin_dir}/opencv_world4120.dll"
        "${cv_bin_dir}/opencv_world4120d.dll")
    if(NOT EXISTS "${path}")
        message(FATAL_ERROR "Missing OCR dependency: ${path}. Run tools/PrepareOcrExperiment.ps1.")
    endif()
endforeach()

# No OCR SDK is imported by MyASR. It loads this module by absolute path on
# demand, so absent/broken OCR components do not prevent normal ASR startup.
add_library(myasr_ocr_engine MODULE src/ocr/OcrEngine.cpp src/ocr/SmallOcr.cpp src/ocr/Restoration.cpp)
target_compile_features(myasr_ocr_engine PRIVATE cxx_std_20)
target_compile_options(myasr_ocr_engine PRIVATE /utf-8 /W4 /permissive-)
target_compile_definitions(myasr_ocr_engine PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_include_directories(myasr_ocr_engine PRIVATE src)
target_include_directories(myasr_ocr_engine SYSTEM PRIVATE "${ort_dir}/include" "${cv_dir}/include")
target_link_libraries(myasr_ocr_engine PRIVATE Qt6::Gui "${ort_dir}/lib/onnxruntime.lib"
    "${cv_lib_dir}/${cv_lib}.lib")

add_custom_target(myasr_ocr_resources
    COMMAND ${CMAKE_COMMAND} -E make_directory "${myasr_runtime_dir}/resources/ocr/det"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${myasr_runtime_dir}/resources/ocr/rec"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${ort_dir}/lib/onnxruntime.dll" "${cv_bin_dir}/${cv_lib}.dll" "${myasr_runtime_dir}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${ocr_model_dir}/det/inference.onnx" "${ocr_model_dir}/det/inference.yml"
        "${myasr_runtime_dir}/resources/ocr/det"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${ocr_model_dir}/rec/inference.onnx" "${ocr_model_dir}/rec/inference.yml"
        "${myasr_runtime_dir}/resources/ocr/rec"
    VERBATIM)
add_dependencies(MyASR myasr_ocr_engine myasr_ocr_resources)

if(BUILD_TESTING)
    add_executable(ocr_controller_replay tests/ocr/ControllerReplay.cpp)
    set_target_properties(ocr_controller_replay PROPERTIES AUTOMOC ON)
    target_link_libraries(ocr_controller_replay PRIVATE myasr_desktop Qt6::Test)
    target_compile_options(ocr_controller_replay PRIVATE /utf-8 /permissive-)
    add_test(NAME ocr.controller.recovery COMMAND ocr_controller_replay -o -,txt)
    set_tests_properties(ocr.controller.recovery PROPERTIES LABELS "ocr;desktop")

    add_executable(ocr_log_store_test tests/ocr/OcrLogStoreTest.cpp)
    target_link_libraries(ocr_log_store_test PRIVATE myasr_desktop)
    target_compile_options(ocr_log_store_test PRIVATE /utf-8 /W4 /permissive-)
    add_test(NAME ocr.log_store.persistence COMMAND ocr_log_store_test)
    set_tests_properties(ocr.log_store.persistence PROPERTIES LABELS "ocr")

    add_executable(ocr_sentence_replay tests/ocr/SentenceReplay.cpp src/ocr/SentenceGate.cpp)
    target_compile_features(ocr_sentence_replay PRIVATE cxx_std_20)
    target_include_directories(ocr_sentence_replay PRIVATE src)
    target_compile_options(ocr_sentence_replay PRIVATE /utf-8 /W4 /permissive-)
    foreach(scenario IN ITEMS stability stale refresh motion)
        add_test(NAME ocr.sentence.${scenario} COMMAND ocr_sentence_replay ${scenario})
        set_tests_properties(ocr.sentence.${scenario} PROPERTIES LABELS "ocr;core")
    endforeach()

    add_executable(ocr_stroke_replay tests/ocr/StrokeReplay.cpp src/ocr/StrokeChange.cpp src/ocr/SentenceGate.cpp)
    target_compile_features(ocr_stroke_replay PRIVATE cxx_std_20)
    target_include_directories(ocr_stroke_replay PRIVATE src)
    target_link_libraries(ocr_stroke_replay PRIVATE Qt6::Gui)
    target_compile_options(ocr_stroke_replay PRIVATE /utf-8 /W4 /permissive-)
    add_test(NAME ocr.sentence.strokes COMMAND ocr_stroke_replay)
    set_tests_properties(ocr.sentence.strokes PROPERTIES LABELS "ocr;core")

    add_executable(ocr_dialogue_replay tests/ocr/DialogueReplay.cpp src/ocr/DialogueTracker.cpp)
    target_compile_features(ocr_dialogue_replay PRIVATE cxx_std_20)
    target_include_directories(ocr_dialogue_replay PRIVATE src)
    target_link_libraries(ocr_dialogue_replay PRIVATE Qt6::Gui)
    target_compile_options(ocr_dialogue_replay PRIVATE /utf-8 /W4 /permissive-)
    add_test(NAME ocr.sentence.dialogue COMMAND ocr_dialogue_replay)
    set_tests_properties(ocr.sentence.dialogue PROPERTIES LABELS "ocr;core")

    add_executable(ocr_restoration_replay tests/ocr/RestorationReplay.cpp src/ocr/Restoration.cpp)
    target_compile_features(ocr_restoration_replay PRIVATE cxx_std_20)
    target_compile_options(ocr_restoration_replay PRIVATE /utf-8 /W4 /permissive-)
    target_compile_definitions(ocr_restoration_replay PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_include_directories(ocr_restoration_replay PRIVATE src)
    target_include_directories(ocr_restoration_replay SYSTEM PRIVATE "${cv_dir}/include")
    target_link_libraries(ocr_restoration_replay PRIVATE Qt6::Gui "${cv_lib_dir}/${cv_lib}.lib")
    add_dependencies(ocr_restoration_replay myasr_ocr_resources)
    add_test(NAME ocr.restoration.fade COMMAND ocr_restoration_replay)
    set_tests_properties(ocr.restoration.fade PROPERTIES LABELS "ocr;core")

    add_executable(ocr_replay tests/ocr/OcrReplay.cpp tests/ocr/Compare.cpp
        tests/ocr/ComparisonSheet.cpp src/ocr/SmallOcr.cpp src/ocr/Restoration.cpp)
    target_compile_features(ocr_replay PRIVATE cxx_std_20)
    target_compile_options(ocr_replay PRIVATE /utf-8 /W4 /permissive-)
    target_compile_definitions(ocr_replay PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN
        MYASR_OCR_MODEL_DIR="${ocr_model_dir}")
    target_include_directories(ocr_replay SYSTEM PRIVATE "${ort_dir}/include" "${cv_dir}/include")
    target_link_libraries(ocr_replay PRIVATE myasr_desktop "${ort_dir}/lib/onnxruntime.lib"
        "${cv_lib_dir}/${cv_lib}.lib")
    add_dependencies(ocr_replay myasr_lexicon_resources myasr_ocr_resources)
    add_test(NAME ocr.model.reference COMMAND ocr_replay reference)
    add_test(NAME ocr.model.filtering COMMAND ocr_replay filtering)
    add_test(NAME ocr.model.db_postprocess COMMAND ocr_replay db)
    add_test(NAME ocr.render.fit COMMAND ocr_replay fit)
    set_tests_properties(ocr.model.reference PROPERTIES LABELS "ocr;model")
    set_tests_properties(ocr.model.filtering ocr.model.db_postprocess PROPERTIES LABELS "ocr;core")
    set_tests_properties(ocr.render.fit PROPERTIES LABELS "ocr;desktop")

    add_executable(ocr_engine_replay tests/ocr/EngineReplay.cpp src/desktop/OcrLayout.cpp)
    target_compile_features(ocr_engine_replay PRIVATE cxx_std_20)
    target_compile_options(ocr_engine_replay PRIVATE /utf-8 /W4 /permissive-)
    target_compile_definitions(ocr_engine_replay PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN
        MYASR_OCR_TEST_IMAGE_DIR="${PROJECT_SOURCE_DIR}/resources/test_pic")
    target_include_directories(ocr_engine_replay PRIVATE src)
    target_link_libraries(ocr_engine_replay PRIVATE Qt6::Gui psapi)
    add_dependencies(ocr_engine_replay myasr_ocr_engine myasr_ocr_resources)
    add_test(NAME ocr.replay.measure COMMAND ocr_engine_replay)
    set_tests_properties(ocr.replay.measure PROPERTIES LABELS "ocr;model" TIMEOUT 120)

    add_executable(ocr_font_sizing tests/ocr/FontSizing.cpp src/desktop/OcrLayout.cpp)
    target_compile_features(ocr_font_sizing PRIVATE cxx_std_20)
    target_compile_options(ocr_font_sizing PRIVATE /utf-8 /W4 /permissive-)
    target_compile_definitions(ocr_font_sizing PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_include_directories(ocr_font_sizing PRIVATE src)
    target_link_libraries(ocr_font_sizing PRIVATE Qt6::Gui)
    add_test(NAME ocr.render.font_sizing COMMAND ocr_font_sizing)
    set_tests_properties(ocr.render.font_sizing PROPERTIES LABELS "ocr;desktop")
endif()
