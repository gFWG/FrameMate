include(FetchContent)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
foreach(feature IN ITEMS WHISPER_BUILD_EXAMPLES WHISPER_BUILD_TESTS WHISPER_BUILD_SERVER
        WHISPER_OPENVINO WHISPER_VITISAI GGML_NATIVE GGML_CUDA GGML_VULKAN GGML_SYCL
        GGML_HIP GGML_OPENCL GGML_RPC GGML_BACKEND_DL GGML_BLAS GGML_OPENMP)
    set(${feature} OFF CACHE BOOL "" FORCE)
endforeach()
FetchContent_Declare(whisper
    URL https://codeload.github.com/ggml-org/whisper.cpp/tar.gz/refs/tags/v1.9.6
    URL_HASH SHA256=7ab15dc88022d2425ad94dcffd8abbf1b6d7018089b4e48d6b40780738e0b445
)
FetchContent_MakeAvailable(whisper)
# Install only MyASR runtime resources. Linked static targets still build on demand.
set_property(DIRECTORY "${whisper_SOURCE_DIR}" PROPERTY EXCLUDE_FROM_ALL TRUE)

set(vad_name ggml-silero-v6.2.0.bin)
set(vad_model "${PROJECT_SOURCE_DIR}/resources/vad/${vad_name}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${vad_model}")
include("${CMAKE_CURRENT_LIST_DIR}/VerifyVad.cmake")
install(FILES "${vad_model}" DESTINATION resources/vad COMPONENT Detector)
install(CODE "
    set(vad_model \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/resources/vad/${vad_name}\")
    include(\"${CMAKE_CURRENT_LIST_DIR}/VerifyVad.cmake\")
" COMPONENT Detector)
