# Collect exactly the release CRT directory belonging to the selected MSVC kit.
set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
include(InstallRequiredSystemLibraries)
set(MYASR_MSVC_CRT_DIRECTORY "${MSVC_CRT_DIR}" CACHE PATH "MSVC x64 Release redistributable CRT directory")
if(NOT EXISTS "${MYASR_MSVC_CRT_DIRECTORY}/vcruntime140_1.dll")
    message(FATAL_ERROR "Set MYASR_MSVC_CRT_DIRECTORY to the x64 Microsoft.VC143.CRT Redist directory.")
endif()
file(GLOB crt_dlls CONFIGURE_DEPENDS "${MYASR_MSVC_CRT_DIRECTORY}/*.dll")

install(TARGETS MyASR RUNTIME DESTINATION .)
install(TARGETS myasr_ocr_engine LIBRARY DESTINATION . RUNTIME DESTINATION .)
install(FILES "${ort_dir}/lib/onnxruntime.dll" "${cv_dir}/x64/vc16/bin/opencv_world4120.dll" DESTINATION .)
install(FILES "${ocr_model_dir}/det/inference.onnx" "${ocr_model_dir}/det/inference.yml"
    DESTINATION resources/ocr/det)
install(FILES "${ocr_model_dir}/rec/inference.onnx" "${ocr_model_dir}/rec/inference.yml"
    DESTINATION resources/ocr/rec)
install(FILES "${ort_dir}/LICENSE" DESTINATION resources/licenses RENAME onnxruntime-MIT.txt)
install(FILES "${ort_dir}/ThirdPartyNotices.txt" DESTINATION resources/licenses RENAME onnxruntime-ThirdPartyNotices.txt)
install(FILES "${cv_dir}/LICENSE" DESTINATION resources/licenses RENAME opencv-and-paddleocr-Apache-2.0.txt)
install(DIRECTORY "${cv_dir}/etc/licenses/" DESTINATION resources/licenses/opencv-third-party)
foreach(target IN LISTS myasr_inference_targets)
    install(FILES "$<TARGET_FILE:${target}>" DESTINATION .)
endforeach()
install(FILES ${crt_dlls} "${myasr_mecab_dll}" DESTINATION .)
install(FILES ${myasr_unidic_files} DESTINATION resources/unidic)
# Build and deploy the same named copy, including when upgrading an existing stage.
install(FILES "$<TARGET_FILE_DIR:MyASR>/resources/vocabulary.csv" DESTINATION resources)
install(FILES resources/THIRD_PARTY.md DESTINATION resources)
install(DIRECTORY resources/licenses/ DESTINATION resources/licenses)
install(FILES "${whisper_SOURCE_DIR}/LICENSE" DESTINATION resources/licenses RENAME whisper-ggml-MIT.txt)
install(FILES "${MYASR_MECAB_ROOT}/BSD" DESTINATION resources/licenses RENAME MeCab-BSD.txt)
install(FILES "${MYASR_UNIDIC_DIRECTORY}/BSD" DESTINATION resources/licenses RENAME UniDic-BSD.txt)
install(FILES "${MYASR_UNIDIC_DIRECTORY}/AUTHORS" DESTINATION resources/licenses RENAME UniDic-AUTHORS.txt)
install(FILES resources/qt.conf DESTINATION .)
foreach(module IN ITEMS qtbase qtdeclarative qtsvg)
    install(FILES "$<TARGET_FILE_DIR:Qt6::windeployqt>/../sbom/${module}-6.8.3.spdx"
        DESTINATION resources/licenses)
endforeach()

# Use the tool belonging to the exact find_package(Qt6) kit. Install prefixes
# supplied by cmake --install --prefix are resolved at installation time.
install(CODE "
    set(stage \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}\")
    execute_process(COMMAND \"$<TARGET_FILE:Qt6::windeployqt>\" --release --no-compiler-runtime
        --no-translations --no-system-dxc-compiler --skip-plugin-types qmltooling
        --qmldir \"${PROJECT_SOURCE_DIR}/src/desktop/qml\" \"\${stage}/MyASR.exe\"
        COMMAND_ERROR_IS_FATAL ANY)
    include(\"${PROJECT_SOURCE_DIR}/cmake/OptionalQtFiles.cmake\")
    foreach(relative IN LISTS myasr_optional_qt_files)
        myasr_remove_qt_component(\"\${stage}/\${relative}\"
            \"$<TARGET_FILE_DIR:Qt6::windeployqt>/../\${relative}\")
    endforeach()
    include(\"${PROJECT_SOURCE_DIR}/tests/package/VerifyStage.cmake\")
")
if(BUILD_TESTING)
    set(MYASR_PACKAGE_STAGE "${PROJECT_SOURCE_DIR}/out/stage" CACHE PATH "Release directory to verify")
    add_test(NAME package.contents COMMAND "${CMAKE_COMMAND}" "-Dstage=${MYASR_PACKAGE_STAGE}"
        -P "${PROJECT_SOURCE_DIR}/tests/package/VerifyStage.cmake" CONFIGURATIONS Release)
    foreach(renderer IN ITEMS d3d11 software)
        add_test(NAME package.${renderer} COMMAND "${CMAKE_COMMAND}" "-Dstage=${MYASR_PACKAGE_STAGE}"
            "-Drenderer=${renderer}" -P "${PROJECT_SOURCE_DIR}/tests/package/LaunchStage.cmake"
            CONFIGURATIONS Release)
    endforeach()
    set_tests_properties(package.contents package.d3d11 package.software PROPERTIES
        LABELS package RUN_SERIAL TRUE TIMEOUT 45)
endif()
