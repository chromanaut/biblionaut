# Courier Prime (https://quoteunquoteapps.com/courierprime), a monospace
# typeface under the SIL Open Font License 1.1. The tests use its files as
# real input for the font builder, bn-font (tools/font).
#
# The fonts are not in this repository. At configure time, the build
# downloads the regular and the bold from the typeface's repository at the
# commit named below, and checks each file against its SHA-256
# (cmake/BnDownload.cmake).
#
# BN_COURIER_PRIME_DIR is the folder from which the tests read the files.
#
# To use another commit, change the commit and both hashes together.
include(BnDownload)
set(bn_courier_commit 7fd585a2dd4c1612c79b3308e300923d1c13df93)
set(bn_courier_url "https://raw.githubusercontent.com/quoteunquoteapps/CourierPrime/${bn_courier_commit}")
set(BN_COURIER_PRIME_DIR "${CMAKE_BINARY_DIR}/_deps/courier-prime" CACHE PATH
    "The folder the Courier Prime font files are copied to")

# Copies the repository's file `from` to BN_COURIER_PRIME_DIR/`name`.
function(bn_courier_fetch from name hash)
  bn_download_to("${bn_courier_url}/${from}" "${hash}" "${BN_COURIER_PRIME_DIR}/${name}")
endfunction()

bn_courier_fetch(fonts/ttf/CourierPrime-Regular.ttf CourierPrime-Regular.ttf
                 72f793376f8e2841656bf21d77a5de010f2929bd6956a22ee848ad0c7eb978af)
bn_courier_fetch(fonts/ttf/CourierPrime-Bold.ttf CourierPrime-Bold.ttf
                 ff1f38786c849d1c41fa8e447960abdb2bd75fdfb0cfcdeb524fad65a5af3638)
