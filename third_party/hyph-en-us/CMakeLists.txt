# TeX's hyphenation patterns for American English, made into the table that
# layout/hyphenator.h reads, labeled with the language `en-US`, and compiled
# in among the built-in tables (hyphenation/built_in.h).
#
# None of the patterns are in this repository. When the build is
# configured, it downloads the two files below from the sources of the
# hyph-utf8 package at the named commit (cmake/BnDownload.cmake), and
# checks each against its hash. They are the package's plain-text form of
# hyph-en-us.tex, whose header gives the terms: the patterns, and the words
# written out with their breaks. During the build, bn-hyphen packs them into
# a table, bytes.cmake writes the table out as numbers, and
# american_english.cpp includes those numbers as an array.
#
# Whoever adds this directory names, in BN_HYPHEN, the bn-hyphen that packs
# them, as a target or a path. BN_HYPHEN_DEPENDS names anything that
# must be built first. The host build passes the bn-hyphen it builds
# (tools/). The firmware build compiles one for the computer it is building
# on (app/firmware/CMakeLists.txt).
#
# BN_HYPH_EN_US_DIR is the folder that the build copies the two files to,
# under their own names. Another build can point BN_HYPH_EN_US_DIR at the
# folder of a build that already has them, as the firmware build does for
# the build of bn-hyphen that it makes.
#
# To move to another commit: change it and both hashes together. The
# hashes are the SHA-256 of the files as they are at that commit.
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

# Fetches the file `name` of the package's patterns.
function(bn_hyph_fetch name hash)
  bn_download_to("${bn_hyph_url}/${name}" "${hash}" "${BN_HYPH_EN_US_DIR}/${name}")
endfunction()

bn_hyph_fetch(hyph-en-us.pat.txt 0f57318b878b132547ae92db39a6e1d1cf2a05d9008874955d6ecb910007a463)
bn_hyph_fetch(hyph-en-us.hyp.txt 5e785c27e151f878c312991d937b5582615b77737ab30bac413d5967d6aa21da)

# The minimum numbers of letters before a break and after one are the ones
# the file states (hyphenmins: 2 and 3).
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
# The table as a file, for anything that passes the same table to bn-lines
# or bn-hyphen (the end-to-end tests do).
set_target_properties(bn_hyph_en_us PROPERTIES BN_TABLE_FILE "${bn_hyph_table}")
