# Makes OUT a copy of the file at URL, whose SHA-256 is HASH, from the
# downloads folder BN_DOWNLOADS (cmake/BnDownload.cmake). The build runs
# this script for one font file of a preset when it needs that file
# (CMakeLists.txt beside this one).
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/BnDownload.cmake")
bn_download_to("${URL}" "${HASH}" "${OUT}")
