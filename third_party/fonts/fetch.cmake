# Copies the file at URL, whose SHA-256 is HASH, to OUT. BN_DOWNLOADS names
# the folder that keeps downloads (cmake/BnDownload.cmake). The rules in
# CMakeLists.txt run this script once for each font or license file.
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/BnDownload.cmake")
bn_download_to("${URL}" "${HASH}" "${OUT}")
