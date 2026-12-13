cmake_minimum_required(VERSION 3.21)
foreach(required IN ITEMS FrameMate.exe qt.conf whisper.dll ggml.dll ggml-base.dll
        myasr_ocr_engine.dll onnxruntime.dll opencv_world4120.dll
        resources/ocr/det/inference.onnx resources/ocr/det/inference.yml
        resources/ocr/rec/inference.onnx resources/ocr/rec/inference.yml
        resources/licenses/onnxruntime-MIT.txt resources/licenses/onnxruntime-ThirdPartyNotices.txt
        resources/licenses/opencv-and-paddleocr-Apache-2.0.txt
        resources/licenses/opencv-third-party/SoftFloat-COPYING.txt
        ggml-cpu-haswell.dll ggml-cpu-sse42.dll msvcp140.dll vcruntime140.dll vcruntime140_1.dll
        Qt6Core.dll Qt6Gui.dll Qt6Qml.dll Qt6Quick.dll Qt6Network.dll Qt6QuickControls2Basic.dll D3Dcompiler_47.dll
        platforms/qwindows.dll networkinformation/qnetworklistmanager.dll
        qml/QtQuick/Controls/Basic/qmldir qml/QtQuick/Controls/Basic/qtquickcontrols2basicstyleplugin.dll
        Qt6QuickControls2Fusion.dll qml/QtQuick/Controls/Fusion/qmldir
        qml/QtQuick/Controls/Fusion/qtquickcontrols2fusionstyleplugin.dll
        Qt6QuickControls2FluentWinUI3StyleImpl.dll
        qml/QtQuick/Controls/FluentWinUI3/qmldir
        qml/QtQuick/Controls/FluentWinUI3/qtquickcontrols2fluentwinui3styleplugin.dll
        resources/THIRD_PARTY.md resources/licenses/Lucide.txt resources/licenses/qtbase-LGPL-3.0-only.txt
        resources/licenses/qtbase-GPL-3.0-only.txt resources/licenses/MeCab-BSD.txt
        resources/licenses/UniDic-BSD.txt resources/licenses/UniDic-AUTHORS.txt
        resources/licenses/whisper-ggml-MIT.txt resources/licenses/silero-vad-v6.2-MIT.txt
        resources/licenses/nlohmann-json-v3.11.2-MIT.txt resources/licenses/qt-6.8.3-spdx.zip
        resources/build.sha256 libmecab.dll resources/unidic/matrix.bin.lzms resources/unidic/sys.dic.lzms)
    if(NOT EXISTS "${stage}/${required}")
        message(FATAL_ERROR "Incomplete package: ${required}")
    endif()
endforeach()

include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/OptionalQtFiles.cmake")
foreach(relative IN LISTS myasr_optional_qt_files)
    if(EXISTS "${stage}/${relative}")
        message(FATAL_ERROR "Unexpected optional Qt component: ${relative}")
    endif()
endforeach()

function(check_resource name expected)
    file(SHA256 "${stage}/${name}" actual)
    if(NOT actual STREQUAL expected)
        message(FATAL_ERROR "Incorrect ${name} SHA-256: ${actual}")
    endif()
endfunction()
check_resource(resources/vocabulary.csv 921af2383f2b5a1f2061c8ba3c4dd0e26e911fe283476d9e01bb5576e7f95e9e)
check_resource(onnxruntime.dll dec964ab1ee36cc9b0ae247d13b376627992fc57dec0454354017ab8fd84f1ea)
check_resource(resources/ocr/det/inference.onnx d73e0058b7a8086bbd57f3d10b8bcd4ff95363f67e06e2762b5e814fe9c9410e)
check_resource(resources/ocr/det/inference.yml 193f435274bf9f0b5f71a929bbfbcf148282df7e633b34e7c373e8f44741b516)
check_resource(resources/ocr/rec/inference.onnx 5435fd747c9e0efe15a96d0b378d5bd157e9492ed8fd80edf08f30d02fa24634)
check_resource(resources/ocr/rec/inference.yml ab078671bb49f06228eadccd34f1bb501e157f7a047095ffb943ba81512c77d1)
check_resource(resources/unidic/char.bin dd31396563d8924645b80fd3c9aa7b13ca089d7748f25553a1d6bc3f9b511ae8)
check_resource(resources/unidic/dicrc fcd17f35752de1417859a15e2e1f043d666da03f36dc632e8c0ed46887883a59)
check_resource(resources/unidic/mecabrc 72021ae17e5680bb4bb3b570e7e792b567e4c6758c7b17b39fbc7c8c499229b3)
check_resource(resources/unidic/unk.dic e3b92803feeb6c2712c796b905317ec192a59729d2c1e92b2728d454169541c4)
set(vad_model "${stage}/resources/vad/ggml-silero-v6.2.0.bin")
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/VerifyVad.cmake")

set(local_files opencv_world4120.dll libmecab.dll resources/unidic/matrix.bin.lzms resources/unidic/sys.dic.lzms)
file(STRINGS "${stage}/resources/build.sha256" manifest)
foreach(line IN LISTS manifest)
    if(NOT line MATCHES "^([a-f0-9]+)  (.+)$" OR NOT CMAKE_MATCH_2 IN_LIST local_files)
        message(FATAL_ERROR "Unexpected entry in build.sha256: ${line}")
    endif()
    list(REMOVE_ITEM local_files "${CMAKE_MATCH_2}")
    check_resource("${CMAKE_MATCH_2}" "${CMAKE_MATCH_1}")
endforeach()
if(local_files)
    message(FATAL_ERROR "Missing build digest for ${local_files}")
endif()
if(DEFINED packed_dir)
    check_resource(opencv_world4120.dll "${cv_digest}")
    check_resource(libmecab.dll "${mecab_digest}")
    foreach(name IN ITEMS matrix.bin.lzms sys.dic.lzms)
        file(SHA256 "${packed_dir}/${name}" digest)
        check_resource("resources/unidic/${name}" "${digest}")
    endforeach()
endif()
execute_process(COMMAND powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass
    -File "${CMAKE_CURRENT_LIST_DIR}/VerifySpdx.ps1" "${stage}/resources/licenses/qt-6.8.3-spdx.zip"
    COMMAND_ERROR_IS_FATAL ANY)

file(GLOB_RECURSE binaries RELATIVE "${stage}" "${stage}/*.bin" "${stage}/*.gguf" "${stage}/*.exe"
    "${stage}/*.qmltypes" "${stage}/*.spdx" "${stage}/*.lzms" "${stage}/sys.dic")
list(REMOVE_ITEM binaries FrameMate.exe resources/vad/ggml-silero-v6.2.0.bin
    resources/unidic/char.bin resources/unidic/matrix.bin.lzms resources/unidic/sys.dic.lzms)
if(binaries OR EXISTS "${stage}/models")
    message(FATAL_ERROR "Unexpected executable, model, or binary resource in package: ${binaries}")
endif()
file(GLOB_RECURSE ocr_models RELATIVE "${stage}" "${stage}/*.onnx")
list(REMOVE_ITEM ocr_models resources/ocr/det/inference.onnx resources/ocr/rec/inference.onnx)
if(ocr_models)
    message(FATAL_ERROR "Unexpected ONNX model in package: ${ocr_models}")
endif()
message(STATUS "Verified FrameMate release files, Qt plugins and pinned resource digests.")
