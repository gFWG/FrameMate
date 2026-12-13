# Keep the full, unmodified SPDX records together, separate from the plain
# text licenses. The archive contains only the three names below.
get_filename_component(stage "${stage}" ABSOLUTE)
set(sbom_zip "${stage}/resources/licenses/qt-6.8.3-spdx.zip")
execute_process(COMMAND "${CMAKE_COMMAND}" -E tar cf "${sbom_zip}" --format=zip
    qtbase-6.8.3.spdx qtdeclarative-6.8.3.spdx qtsvg-6.8.3.spdx
    WORKING_DIRECTORY "${kit}/sbom" COMMAND_ERROR_IS_FATAL ANY)

# The two locally built DLLs and Windows-compressed streams can vary by
# compiler/OS. Compare with the build inputs, not a hard-coded binary release.
file(SHA256 "${packed_dir}/matrix.bin.lzms" matrix_digest)
file(SHA256 "${packed_dir}/sys.dic.lzms" sys_digest)
file(WRITE "${stage}/resources/build.sha256"
    "${cv_digest}  opencv_world4120.dll\n"
    "${mecab_digest}  libmecab.dll\n"
    "${matrix_digest}  resources/unidic/matrix.bin.lzms\n"
    "${sys_digest}  resources/unidic/sys.dic.lzms\n")
