include(FetchContent)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
set(BUILD_SHARED_LIBS ON CACHE BOOL "" FORCE)
set(GGML_BACKEND_DL ON CACHE BOOL "" FORCE)
set(GGML_CPU_ALL_VARIANTS ON CACHE BOOL "" FORCE)
foreach(feature IN ITEMS WHISPER_BUILD_EXAMPLES WHISPER_BUILD_TESTS WHISPER_BUILD_SERVER
        WHISPER_OPENVINO WHISPER_VITISAI GGML_NATIVE GGML_CUDA GGML_VULKAN GGML_SYCL
        GGML_HIP GGML_OPENCL GGML_RPC GGML_BLAS GGML_OPENMP)
    set(${feature} OFF CACHE BOOL "" FORCE)
endforeach()
FetchContent_Declare(whisper
    URL https://codeload.github.com/ggml-org/whisper.cpp/tar.gz/refs/tags/v1.9.6
    URL_HASH SHA256=7ab15dc88022d2425ad94dcffd8abbf1b6d7018089b4e48d6b40780738e0b445
)
# Unoptimized Debug kernels can miss the real-time watchdog even on short
# utterances. Keep symbols, Debug CRT and assertions, and optimize the pinned
# engine only. The caller's application and tests retain their full Debug flags.
function(myasr_add_whisper)
    foreach(lang IN ITEMS C CXX)
        string(REGEX REPLACE "(^| )/(RTC[^ ]*|Od|Ob0)" "" cleaned "${CMAKE_${lang}_FLAGS_DEBUG}")
        set(CMAKE_${lang}_FLAGS_DEBUG "${cleaned} /O2 /Ob2")
    endforeach()
    FetchContent_MakeAvailable(whisper)
    set(whisper_SOURCE_DIR "${whisper_SOURCE_DIR}" PARENT_SCOPE)
endfunction()
myasr_add_whisper()
# Only MyASR deploys the selected runtime binaries. The remaining upstream
# variants and upstream development/install targets do not belong in the package.
set_property(DIRECTORY "${whisper_SOURCE_DIR}" PROPERTY EXCLUDE_FROM_ALL TRUE)
set(myasr_inference_targets whisper ggml ggml-base ggml-cpu-haswell ggml-cpu-sse42)
foreach(target IN LISTS myasr_inference_targets)
    set_target_properties(${target} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/$<CONFIG>"
        LIBRARY_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/$<CONFIG>")
endforeach()

set(vad_name ggml-silero-v6.2.0.bin)
set(vad_model "${PROJECT_SOURCE_DIR}/resources/vad/${vad_name}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${vad_model}")
include("${CMAKE_CURRENT_LIST_DIR}/VerifyVad.cmake")
install(FILES "${vad_model}" DESTINATION resources/vad COMPONENT Detector)
install(CODE "
    set(vad_model \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/resources/vad/${vad_name}\")
    include(\"${CMAKE_CURRENT_LIST_DIR}/VerifyVad.cmake\")
" COMPONENT Detector)
