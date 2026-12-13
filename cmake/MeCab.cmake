# Native dependency versions, sources and SHA-256 are recorded in resources/THIRD_PARTY.md.
set(MYASR_COMPACT_MECAB_ROOT "${PROJECT_SOURCE_DIR}/out/compact-mecab" CACHE PATH
    "Custom MeCab v0.996.15 built with PrepareCompactMeCab.ps1")
find_path(MYASR_UNIDIC_DIRECTORY NAMES sys.dic
    PATH_SUFFIXES unidic-lite-1.0.8/unidic_lite/dicdir
    DOC "Unpacked unidic-lite 1.0.8 compiled dicdir")
foreach(name IN ITEMS mecab.h libmecab.dll libmecab.lib BSD myasr-mecab-sha256.txt)
    if(NOT EXISTS "${MYASR_COMPACT_MECAB_ROOT}/${name}")
        message(FATAL_ERROR "Missing compact MeCab ${name}. Run tools/PrepareCompactMeCab.ps1.")
    endif()
endforeach()
if(BUILD_TESTING)
    find_path(MYASR_MECAB_ROOT NAMES dic/ipadic/sys.dic
        PATH_SUFFIXES mecab-0.996.15-msvc-x64
        DOC "Original MeCab package with IPADIC for the wrong-schema regression")
    if(NOT EXISTS "${MYASR_MECAB_ROOT}/dic/ipadic/sys.dic")
        message(FATAL_ERROR "Set MYASR_MECAB_ROOT to the original MSVC x64 kit for IPADIC tests.")
    endif()
endif()
if(NOT MYASR_UNIDIC_DIRECTORY)
    message(FATAL_ERROR "Set MYASR_UNIDIC_DIRECTORY to the unidic-lite 1.0.8 dicdir.")
endif()

set(myasr_mecab_dll "${MYASR_COMPACT_MECAB_ROOT}/libmecab.dll")
set(mecab_manifest "${MYASR_COMPACT_MECAB_ROOT}/myasr-mecab-sha256.txt")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${myasr_mecab_dll}" "${mecab_manifest}")
file(STRINGS "${mecab_manifest}" mecab_release_hash)
file(SHA256 "${myasr_mecab_dll}" actual)
if(NOT actual STREQUAL mecab_release_hash)
    message(FATAL_ERROR "Compact MeCab DLL does not match its build manifest.")
endif()
set(myasr_vocabulary_csv "${PROJECT_SOURCE_DIR}/resources/merged-vocabulary.csv")
set(myasr_unidic_files)
foreach(name IN ITEMS mecabrc dicrc char.bin matrix.bin sys.dic unk.dic)
    if(NOT EXISTS "${MYASR_UNIDIC_DIRECTORY}/${name}")
        message(FATAL_ERROR "Incomplete MYASR_UNIDIC_DIRECTORY, missing ${name}.")
    endif()
    if(NOT name STREQUAL "sys.dic" AND NOT name STREQUAL "matrix.bin")
        list(APPEND myasr_unidic_files "${MYASR_UNIDIC_DIRECTORY}/${name}")
    endif()
endforeach()

add_executable(compact_unidic tools/CompactUniDic.cpp)
target_compile_features(compact_unidic PRIVATE cxx_std_20)
add_executable(pack_unidic tools/PackUniDic.cpp)
target_compile_features(pack_unidic PRIVATE cxx_std_20)
target_link_libraries(pack_unidic PRIVATE bcrypt cabinet)
target_compile_options(pack_unidic PRIVATE /W4 /utf-8 /permissive-)
# Keep this build tool outside the executable staging directory.
set_target_properties(compact_unidic pack_unidic PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tools/$<CONFIG>")
set(compact_directory "${CMAKE_CURRENT_BINARY_DIR}/generated/$<CONFIG>/unidic")
set(compact_sys_dic "${compact_directory}/sys.dic")
add_custom_command(OUTPUT "${compact_sys_dic}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${compact_directory}"
    COMMAND ${CMAKE_COMMAND} "-Dsource=${MYASR_UNIDIC_DIRECTORY}/sys.dic"
        "-Ddestination=${compact_sys_dic}" "-Dgenerator=$<TARGET_FILE:compact_unidic>"
        -P "${CMAKE_CURRENT_LIST_DIR}/CompactUniDic.cmake"
    DEPENDS compact_unidic "${MYASR_UNIDIC_DIRECTORY}/sys.dic" "${CMAKE_CURRENT_LIST_DIR}/CompactUniDic.cmake"
    COMMENT "Projecting and deduplicating UniDic features"
    VERBATIM)

set(packed_files)
foreach(name IN ITEMS matrix.bin sys.dic)
    if(name STREQUAL "matrix.bin")
        set(source "${MYASR_UNIDIC_DIRECTORY}/matrix.bin")
        set(digest 88fb99efe1075d9b8b40e01bb2751e4095f1612618f2490af776eb5ed39190a9)
    else()
        set(source "${compact_sys_dic}")
        set(digest c64b0552a5874774973a22b83a618dc0820441417b34993465b1c576b00fee0e)
    endif()
    set(packed "${compact_directory}/${name}.lzms")
    add_custom_command(OUTPUT "${packed}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${compact_directory}"
        COMMAND ${CMAKE_COMMAND} "-Dsource=${source}" "-Dexpected=${digest}"
            "-Ddestination=${packed}" "-Dgenerator=$<TARGET_FILE:pack_unidic>"
            -P "${CMAKE_CURRENT_LIST_DIR}/PackUniDic.cmake"
        DEPENDS pack_unidic "${source}" "${CMAKE_CURRENT_LIST_DIR}/PackUniDic.cmake"
        COMMENT "Packing and verifying UniDic ${name}"
        VERBATIM)
    list(APPEND packed_files "${packed}")
endforeach()
list(APPEND myasr_unidic_files ${packed_files})

add_library(myasr_mecab SHARED IMPORTED)
set_target_properties(myasr_mecab PROPERTIES
    IMPORTED_IMPLIB "${MYASR_COMPACT_MECAB_ROOT}/libmecab.lib"
    IMPORTED_LOCATION "${myasr_mecab_dll}"
    INTERFACE_INCLUDE_DIRECTORIES "${MYASR_COMPACT_MECAB_ROOT}")

set(myasr_runtime_dir "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>")
add_custom_target(myasr_lexicon_resources
    COMMAND ${CMAKE_COMMAND} -E make_directory "${myasr_runtime_dir}/resources/unidic"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${myasr_mecab_dll}" "${myasr_runtime_dir}/libmecab.dll"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${myasr_vocabulary_csv}" "${myasr_runtime_dir}/resources/vocabulary.csv"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${myasr_unidic_files} "${myasr_runtime_dir}/resources/unidic"
    DEPENDS ${packed_files}
    VERBATIM)
