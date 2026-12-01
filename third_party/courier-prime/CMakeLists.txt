# Courier Prime (https://quoteunquoteapps.com/courierprime), a monospace
# typeface under the SIL Open Font License 1.1: the font files the tests
# give bn-font (tools/font) to draw, so that the font builder is tried on a
# real font.
#
# None of it is in this repository. The files below are downloaded when the
# build is configured (cmake/BnDownload.cmake), from the typeface's own
# repository at the commit named, and each is checked against its hash: the
# regular and the bold.
#
# BN_COURIER_PRIME_DIR is the folder the files are copied to, under their
# own names, for the tests to read.
#
# To move to another commit: change it and the hashes together. The hashes
# are the SHA-256 of the files as they are at that commit.
include(BnDownload)
set(bn_courier_commit 7fd585a2dd4c1612c79b3308e300923d1c13df93)
set(bn_courier_url "https://raw.githubusercontent.com/quoteunquoteapps/CourierPrime/${bn_courier_commit}")
set(BN_COURIER_PRIME_DIR "${CMAKE_BINARY_DIR}/_deps/courier-prime" CACHE PATH
    "The folder the Courier Prime font files are copied to")

# The file `from` of the typeface's repository, as `name`.
function(bn_courier_fetch from name hash)
  bn_download_to("${bn_courier_url}/${from}" "${hash}" "${BN_COURIER_PRIME_DIR}/${name}")
endfunction()

bn_courier_fetch(fonts/ttf/CourierPrime-Regular.ttf CourierPrime-Regular.ttf
                 72f793376f8e2841656bf21d77a5de010f2929bd6956a22ee848ad0c7eb978af)
bn_courier_fetch(fonts/ttf/CourierPrime-Bold.ttf CourierPrime-Bold.ttf
                 ff1f38786c849d1c41fa8e447960abdb2bd75fdfb0cfcdeb524fad65a5af3638)
