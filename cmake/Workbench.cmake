# Keep the desktop resources separate. The window host links the static QML
# plugin explicitly so the production and test executables use the same module.
qt_policy(SET QTP0001 NEW)
qt_policy(SET QTP0004 NEW)
set(workbench_qml
    Workbench.qml WorkbenchMetrics.qml WorkbenchTheme.qml NavigationPane.qml
    VoicePage.qml OcrPage.qml DictionaryPage.qml LogsPage.qml StyleEditor.qml ColorField.qml
    SettingsGroup.qml SettingsRow.qml SettingsExpander.qml PageHeading.qml SaveBar.qml
    WorkbenchHeading.qml WorkbenchButton.qml WorkbenchCombo.qml WorkbenchNumber.qml WorkbenchSwitch.qml
    WorkbenchFieldFrame.qml WorkbenchTextField.qml WorkbenchSummary.qml)
list(TRANSFORM workbench_qml PREPEND "src/desktop/qml/workbench/")
list(APPEND workbench_qml src/desktop/qml/WorkbenchIcon.qml src/desktop/qml/ThemePalette.qml)
foreach(path IN LISTS workbench_qml)
    get_filename_component(name "${path}" NAME)
    set_source_files_properties("${path}" PROPERTIES QT_RESOURCE_ALIAS "${name}")
endforeach()
set_source_files_properties(src/desktop/qml/workbench/WorkbenchMetrics.qml
    src/desktop/qml/workbench/WorkbenchTheme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
add_library(myasr_workbench STATIC)
set_target_properties(myasr_workbench PROPERTIES AUTOMOC ON)
qt_add_qml_module(myasr_workbench
    URI MyASR.Workbench
    CLASS_NAME MyASRWorkbenchPlugin
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/MyASR/Workbench"
    SOURCES src/desktop/WorkbenchViewModel.h src/desktop/WorkbenchViewModel.cpp
    QML_FILES ${workbench_qml})
target_include_directories(myasr_workbench PRIVATE src/desktop)
target_link_libraries(myasr_workbench PUBLIC myasr_desktop PRIVATE Qt6::QuickControls2)
target_compile_options(myasr_workbench PRIVATE /utf-8 /permissive-)
# With VS, Qt 6.8's standalone registration target can run before the
# backing library's moc --collect-json rule has populated the metadata.
if(CMAKE_GENERATOR MATCHES "Visual Studio")
    add_dependencies(myasr_workbench_qmltyperegistration myasr_workbench)
endif()

add_library(myasr_workbench_host STATIC src/desktop/WorkbenchWindow.cpp)
target_link_libraries(myasr_workbench_host PUBLIC myasr_workbench PRIVATE myasr_workbenchplugin)
target_compile_options(myasr_workbench_host PRIVATE /utf-8 /permissive-)
