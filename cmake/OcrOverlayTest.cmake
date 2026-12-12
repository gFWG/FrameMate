if(MYASR_OCR_NATIVE_TESTS AND WIN32)
    add_executable(ocr_overlay_replay tests/desktop/OcrOverlayReplay.cpp)
    target_link_libraries(ocr_overlay_replay PRIVATE myasr_desktop Qt6::Test)
    target_compile_features(ocr_overlay_replay PRIVATE cxx_std_20)
    target_compile_options(ocr_overlay_replay PRIVATE /utf-8 /W4 /permissive-)
    target_compile_definitions(ocr_overlay_replay PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    add_dependencies(ocr_overlay_replay ocr_input_test)
    foreach(renderer IN ITEMS d3d11 software)
        add_test(NAME desktop.ocr_overlay.${renderer}
                 COMMAND ocr_overlay_replay "$<TARGET_FILE:ocr_input_test>" ${renderer})
        set_tests_properties(desktop.ocr_overlay.${renderer} PROPERTIES
            LABELS "desktop;ocr;native" RUN_SERIAL TRUE SKIP_RETURN_CODE 77 TIMEOUT 90)
    endforeach()
endif()
