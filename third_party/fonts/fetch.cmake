# Makes OUT the file at URL, whose SHA-256 is HASH, from the folder of
# downloads BN_DOWNLOADS (cmake/BnDownload.cmake): one font file of a
# preset, when a build needs it (CMakeLists.txt beside this).
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/BnDownload.cmake")
bn_download_to("${URL}" "${HASH}" "${OUT}")
