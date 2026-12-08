# Qt 6.8's QML scanner deploys all optional QtQuick.Controls styles.
# FluentWinUI3 imports Fusion, which in turn imports Basic.
set(myasr_optional_qt_files dxcompiler.dll dxil.dll)
foreach(style IN ITEMS Imagine Material Universal Windows)
    list(APPEND myasr_optional_qt_files
        "qml/QtQuick/Controls/${style}"
        "Qt6QuickControls2${style}StyleImpl.dll")
    if(NOT style STREQUAL "Windows")
        list(APPEND myasr_optional_qt_files
            "Qt6QuickControls2${style}.dll"
            "qml/QtQuick/Dialogs/quickimpl/qml/+${style}")
    endif()
endforeach()

# Only remove files owned by the selected kit when refreshing a stage.
# Keep unexpected additions in place and report them to the caller.
function(myasr_remove_qt_component target kit_path)
    if(IS_SYMLINK "${target}")
        message(FATAL_ERROR "Unexpected symbolic link in Qt deployment: ${target}")
    elseif(IS_DIRECTORY "${target}")
        file(GLOB kit_entries RELATIVE "${kit_path}" "${kit_path}/*")
        foreach(entry IN LISTS kit_entries)
            myasr_remove_qt_component("${target}/${entry}" "${kit_path}/${entry}")
        endforeach()
        file(GLOB remaining "${target}/*")
        if(remaining)
            message(FATAL_ERROR "Additional files in optional Qt module ${target}. Install to an empty directory.")
        endif()
        file(REMOVE_RECURSE "${target}")
    elseif(EXISTS "${target}")
        file(REMOVE "${target}")
    endif()
endfunction()
