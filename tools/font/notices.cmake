# Writes the notices of a fonts image to OUT: an introduction, and then the
# license files in LICENSES, each of which begins with its typeface's copyright
# notice. SCRIPT_FONTS adds the copyright notices of the script fonts.
# CUSTOM_READING replaces the introduction, for an image whose reading fonts
# come from the person who builds it.
#
#   cmake "-DLICENSES=a.txt;b.txt" -DOUT=... [-DSCRIPT_FONTS=ON]
#         [-DCUSTOM_READING=ON] -P notices.cmake
cmake_minimum_required(VERSION 3.25)

set(bn_notices "Notices for the fonts in this fonts image
=========================================

This image contains font files, glyphs drawn from them, or both. The typefaces are under the SIL Open Font License 1.1, and
so is the image. Each license file below begins with its typeface's
copyright notice.
")
if(CUSTOM_READING)
  set(bn_notices "Notices for the standard fonts in this image
============================================

These notices cover the bundled Noto and Barlow fonts only.
The person who supplied the reading fonts must check their terms and
provide any additional notices before sharing this image.
")
endif()
if(SCRIPT_FONTS)
  string(APPEND bn_notices "
Noto Sans Hebrew: Copyright 2024 The Noto Project Authors (https://github.com/notofonts/hebrew)
Noto Naskh Arabic: Copyright 2022 The Noto Project Authors (https://github.com/notofonts/arabic)
Noto Sans Devanagari: Copyright 2022 The Noto Project Authors (https://github.com/notofonts/devanagari)
Noto Sans Bengali: Copyright 2025 The Noto Project Authors (https://github.com/notofonts/bengali)
Noto Sans Gurmukhi: Copyright 2022 The Noto Project Authors (https://github.com/notofonts/gurmukhi)
Noto Sans Gujarati: Copyright 2022 The Noto Project Authors (https://github.com/notofonts/gujarati)
Noto Sans Tamil: Copyright 2022 The Noto Project Authors (https://github.com/notofonts/tamil)
Noto Sans Telugu: Copyright 2022 The Noto Project Authors (https://github.com/notofonts/telugu)
Noto Sans Kannada: Copyright 2022 The Noto Project Authors (https://github.com/notofonts/kannada)
Noto Sans Malayalam: Copyright 2022 The Noto Project Authors (https://github.com/notofonts/malayalam)
Noto Sans Thai: Copyright 2022 The Noto Project Authors (https://github.com/notofonts/thai)
Noto Sans Lao: Copyright 2022 The Noto Project Authors (https://github.com/notofonts/lao)
Noto Sans Khmer: Copyright 2022 The Noto Project Authors (https://github.com/notofonts/khmer)
Noto Sans Armenian: Copyright 2022 The Noto Project Authors (https://github.com/notofonts/armenian)
Noto Sans Georgian: Copyright 2022 The Noto Project Authors (https://github.com/notofonts/georgian)
These fonts use the SIL Open Font License 1.1 below.
")
endif()
string(REPEAT "-" 78 bn_rule)
foreach(bn_license IN LISTS LICENSES)
  file(READ "${bn_license}" bn_text)
  string(REPLACE "\r\n" "\n" bn_text "${bn_text}")
  string(STRIP "${bn_text}" bn_text)
  string(APPEND bn_notices "\n\n${bn_rule}\n${bn_text}\n")
endforeach()
file(WRITE "${OUT}" "${bn_notices}")
