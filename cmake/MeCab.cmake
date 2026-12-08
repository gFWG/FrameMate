# Native dependency versions, sources and SHA-256 are recorded in resources/THIRD_PARTY.md.
find_path(MYASR_MECAB_ROOT NAMES mecab.h
    PATH_SUFFIXES mecab-0.996.15-msvc-x64
    DOC "Unpacked MeCab v0.996.15 Windows MSVC x64 release root")
find_path(MYASR_UNIDIC_DIRECTORY NAMES sys.dic
    PATH_SUFFIXES unidic-lite-1.0.8/unidic_lite/dicdir
    DOC "Unpacked unidic-lite 1.0.8 compiled dicdir")
if(NOT MYASR_MECAB_ROOT OR NOT EXISTS "${MYASR_MECAB_ROOT}/libmecab.lib"
        OR NOT EXISTS "${MYASR_MECAB_ROOT}/libmecab.dll")
    message(FATAL_ERROR "Set MYASR_MECAB_ROOT to the native MeCab v0.996.15 MSVC x64 root.")
endif()
if(NOT MYASR_UNIDIC_DIRECTORY)
    message(FATAL_ERROR "Set MYASR_UNIDIC_DIRECTORY to the unidic-lite 1.0.8 dicdir.")
endif()

set(myasr_mecab_dll "${MYASR_MECAB_ROOT}/libmecab.dll")
set(myasr_vocabulary_csv "${PROJECT_SOURCE_DIR}/resources/merged-vocabulary.csv")
set(myasr_unidic_files)
foreach(name IN ITEMS mecabrc dicrc char.bin matrix.bin sys.dic unk.dic)
    if(NOT EXISTS "${MYASR_UNIDIC_DIRECTORY}/${name}")
        message(FATAL_ERROR "Incomplete MYASR_UNIDIC_DIRECTORY, missing ${name}.")
    endif()
    if(NOT name STREQUAL "sys.dic")
        list(APPEND myasr_unidic_files "${MYASR_UNIDIC_DIRECTORY}/${name}")
    endif()
endforeach()

add_executable(compact_unidic tools/CompactUniDic.cpp)
target_compile_features(compact_unidic PRIVATE cxx_std_20)
# Keep this build tool outside the executable staging directory.
set_target_properties(compact_unidic PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tools/$<CONFIG>")
set(compact_directory "${CMAKE_CURRENT_BINARY_DIR}/generated/$<CONFIG>/unidic")
set(compact_sys_dic "${compact_directory}/sys.dic")
list(APPEND myasr_unidic_files "${compact_sys_dic}")
add_custom_command(OUTPUT "${compact_sys_dic}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${compact_directory}"
    COMMAND ${CMAKE_COMMAND} "-Dsource=${MYASR_UNIDIC_DIRECTORY}/sys.dic"
        "-Ddestination=${compact_sys_dic}" "-Dgenerator=$<TARGET_FILE:compact_unidic>"
        -P "${CMAKE_CURRENT_LIST_DIR}/CompactUniDic.cmake"
    DEPENDS compact_unidic "${MYASR_UNIDIC_DIRECTORY}/sys.dic" "${CMAKE_CURRENT_LIST_DIR}/CompactUniDic.cmake"
    COMMENT "Projecting and deduplicating UniDic features"
    VERBATIM)

add_library(myasr_mecab SHARED IMPORTED)
set_target_properties(myasr_mecab PROPERTIES
    IMPORTED_IMPLIB "${MYASR_MECAB_ROOT}/libmecab.lib"
    IMPORTED_LOCATION "${myasr_mecab_dll}"
    INTERFACE_INCLUDE_DIRECTORIES "${MYASR_MECAB_ROOT}")

set(myasr_runtime_dir "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>")
add_custom_target(myasr_lexicon_resources
    COMMAND ${CMAKE_COMMAND} -E make_directory "${myasr_runtime_dir}/resources/unidic"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${myasr_mecab_dll}" "${myasr_runtime_dir}/libmecab.dll"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${myasr_vocabulary_csv}" "${myasr_runtime_dir}/resources/vocabulary.csv"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${myasr_unidic_files} "${myasr_runtime_dir}/resources/unidic"
    DEPENDS "${compact_sys_dic}"
    VERBATIM)
