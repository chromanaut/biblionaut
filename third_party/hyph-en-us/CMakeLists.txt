# Builds the American English hyphenation table, labeled `en-US`, from TeX's
# patterns, and compiles it in as a built-in table (hyphenation/built_in.h).
# layout/hyphenator.h reads the table.
#
# The patterns are not in this repository. At configure time, the build
# downloads two files from the hyph-utf8 package's repository at the commit
# named below, and checks each against its SHA-256 (cmake/BnDownload.cmake).
# The files are the package's plain-text form of hyph-en-us.tex, whose header
# states the license. One has the patterns. The other has the exceptions,
# which are words written out with their hyphenation points. During the
# build, bn-hyphen packs both files into a table, bytes.cmake writes the
# table's bytes as numbers, and american_english.cpp includes those numbers
# as an array.
#
# Before you add this directory, set BN_HYPHEN to the bn-hyphen that packs the
# patterns, as a target or a path, and BN_HYPHEN_DEPENDS to anything that the
# build must make first. The host build passes the bn-hyphen that it builds
# (tools/). The firmware build passes a bn-hyphen that it compiles for the
# build computer (app/firmware/CMakeLists.txt).
#
# BN_HYPH_EN_US_DIR is the folder to which the build copies the two files.
# Another build can set BN_HYPH_EN_US_DIR to the folder of a build that
# already has them. The firmware build does so for the separate build that
# compiles its bn-hyphen.
#
# To use another commit, change the commit and both hashes together.
if(NOT BN_HYPHEN)
  message(FATAL_ERROR "third_party/hyph-en-us needs BN_HYPHEN: the bn-hyphen that packs the patterns.")
endif()

include(BnDownload)
# Tagged CTAN-2024.12.31.
set(bn_hyph_commit 29e003ea905f6740a0d66e114db9f60b26d07516)
set(bn_hyph_url
    "https://raw.githubusercontent.com/hyphenation/tex-hyphen/${bn_hyph_commit}/hyph-utf8/tex/generic/hyph-utf8/patterns/txt")
set(BN_HYPH_EN_US_DIR "${CMAKE_BINARY_DIR}/_deps/hyph-en-us" CACHE PATH
    "The folder the American English hyphenation patterns are copied to")

# Copies the package's file `name` to BN_HYPH_EN_US_DIR.
function(bn_hyph_fetch name hash)
  bn_download_to("${bn_hyph_url}/${name}" "${hash}" "${BN_HYPH_EN_US_DIR}/${name}")
endfunction()

bn_hyph_fetch(hyph-en-us.pat.txt 0f57318b878b132547ae92db39a6e1d1cf2a05d9008874955d6ecb910007a463)
bn_hyph_fetch(hyph-en-us.hyp.txt 5e785c27e151f878c312991d937b5582615b77737ab30bac413d5967d6aa21da)

# --left and --right are the fewest letters before and after a hyphenation
# point, as hyph-en-us.tex states them (hyphenmins).
set(bn_hyph_table "${CMAKE_CURRENT_BINARY_DIR}/american_english.bnhy")
set(bn_hyph_bytes "${CMAKE_CURRENT_BINARY_DIR}/american_english_bytes.inc")
add_custom_command(
  OUTPUT "${bn_hyph_table}" "${bn_hyph_bytes}"
  COMMAND ${BN_HYPHEN} pack "${BN_HYPH_EN_US_DIR}/hyph-en-us.pat.txt" --language en-US
          --exceptions "${BN_HYPH_EN_US_DIR}/hyph-en-us.hyp.txt" --left 2 --right 3 --out "${bn_hyph_table}"
  COMMAND ${CMAKE_COMMAND} "-DIN=${bn_hyph_table}" "-DOUT=${bn_hyph_bytes}"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/bytes.cmake"
  DEPENDS ${BN_HYPHEN} ${BN_HYPHEN_DEPENDS}
          "${BN_HYPH_EN_US_DIR}/hyph-en-us.pat.txt" "${BN_HYPH_EN_US_DIR}/hyph-en-us.hyp.txt"
          "${CMAKE_CURRENT_SOURCE_DIR}/bytes.cmake"
  COMMENT "Packing the American English hyphenation patterns"
  VERBATIM)

add_library(bn_hyph_en_us STATIC american_english.cpp "${bn_hyph_bytes}")
target_include_directories(bn_hyph_en_us PUBLIC include PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(bn_hyph_en_us PRIVATE bn_options)
# The path of the table's file. The tests read the file, or pass it to a tool
# such as bn-lines.
set_target_properties(bn_hyph_en_us PROPERTIES BN_TABLE_FILE "${bn_hyph_table}")
