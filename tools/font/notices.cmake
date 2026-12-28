# Writes OUT, the notices that go with a fonts image: the license files that
# LICENSES names, one after another, each with its typeface's copyright
# notice.
#
#   cmake "-DLICENSES=a.txt;b.txt" -DOUT=... -P notices.cmake
cmake_minimum_required(VERSION 3.25)

set(bn_notices "Notices for the fonts in this fonts image
=========================================

A fonts image holds glyphs that Biblionaut's font builder drew from the
typefaces below. The typefaces are under the SIL Open Font License 1.1, and
so is the image. Each license file below begins with its typeface's
copyright notice.
")
string(REPEAT "-" 78 bn_rule)
foreach(bn_license IN LISTS LICENSES)
  file(READ "${bn_license}" bn_text)
  string(REPLACE "\r\n" "\n" bn_text "${bn_text}")
  string(STRIP "${bn_text}" bn_text)
  string(APPEND bn_notices "\n\n${bn_rule}\n${bn_text}\n")
endforeach()
file(WRITE "${OUT}" "${bn_notices}")
