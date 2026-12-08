# Courier Prime (https://quoteunquoteapps.com/courierprime), a monospace
# typeface under the SIL Open Font License 1.1: the font files that the
# tests give bn-font (tools/font) to draw, so that they exercise the font
# builder on a real font.
#
# None of it is in this repository. When the build is configured, it
# downloads the two files below, the regular and the bold, from the
# typeface's own repository at the named commit (cmake/BnDownload.cmake),
# and checks each against its hash.
#
# BN_COURIER_PRIME_DIR is the folder that the build copies the files to,
# under their own names, for the tests to read.
#
# To move to another commit: change it and the hashes together. The hashes
# are the SHA-256 of the files as they are at that commit.
include(BnDownload)
set(bn_courier_commit 7fd585a2dd4c1612c79b3308e300923d1c13df93)
set(bn_courier_url "https://raw.githubusercontent.com/quoteunquoteapps/CourierPrime/${bn_courier_commit}")
set(BN_COURIER_PRIME_DIR "${CMAKE_BINARY_DIR}/_deps/courier-prime" CACHE PATH
    "The folder the Courier Prime font files are copied to")

# Fetches the file `from` of the typeface's repository, as `name`.
function(bn_courier_fetch from name hash)
  bn_download_to("${bn_courier_url}/${from}" "${hash}" "${BN_COURIER_PRIME_DIR}/${name}")
endfunction()

bn_courier_fetch(fonts/ttf/CourierPrime-Regular.ttf CourierPrime-Regular.ttf
                 72f793376f8e2841656bf21d77a5de010f2929bd6956a22ee848ad0c7eb978af)
bn_courier_fetch(fonts/ttf/CourierPrime-Bold.ttf CourierPrime-Bold.ttf
                 ff1f38786c849d1c41fa8e447960abdb2bd75fdfb0cfcdeb524fad65a5af3638)
