# What the Unicode Character Database says of how a letter and the marks
# after it compose, made into the tables that unicode/composition.h reads:
# each character's canonical combining class, and the pairs of characters
# that canonical composition makes one (Unicode Standard Annex #15).
#
# None of Unicode's data is in this repository. The files below are
# downloaded when the build is configured (cmake/BnDownload.cmake), from
# the Unicode Character Database of the version named, and each is checked
# against its hash. composition.cmake picks out of them, as the build goes,
# each character's class and each pair of characters that composes, and
# writes them out as C++ that composition.cpp packs into its tables as it
# compiles.
# NormalizationTest.txt, Unicode's own test of normalization, is downloaded
# only for a build with tests, which hold the tables to it.
#
# BN_UNICODE_DIR is the folder the files are copied to, under their own
# names.
#
# To move to another version: change it and every hash together. The hashes
# are the SHA-256 of the files as Unicode publishes them for that version.
include(BnDownload)
set(bn_unicode_version 17.0.0)
set(bn_unicode_url "https://www.unicode.org/Public/${bn_unicode_version}/ucd")
set(BN_UNICODE_DIR "${CMAKE_BINARY_DIR}/_deps/unicode" CACHE PATH
    "The folder the Unicode Character Database's files are copied to")

# The file `name` of the database.
function(bn_unicode_fetch name hash)
  bn_download_to("${bn_unicode_url}/${name}" "${hash}" "${BN_UNICODE_DIR}/${name}")
endfunction()

bn_unicode_fetch(UnicodeData.txt 2e1efc1dcb59c575eedf5ccae60f95229f706ee6d031835247d843c11d96470c)
bn_unicode_fetch(CompositionExclusions.txt 2f239196ef3b5b61db5cc476e9bd80f534d15aa1b74e1be1dea5d042a344c85f)
if(BN_BUILD_TESTS)
  bn_unicode_fetch(NormalizationTest.txt 5019ffd530751a741900c849c0e010332f142a3612234639bd200b82138a87db)
endif()

set(bn_unicode_classes "${CMAKE_CURRENT_BINARY_DIR}/composition_classes.inc")
set(bn_unicode_pairs "${CMAKE_CURRENT_BINARY_DIR}/composition_pairs.inc")
add_custom_command(
  OUTPUT "${bn_unicode_classes}" "${bn_unicode_pairs}"
  COMMAND ${CMAKE_COMMAND} "-DDATA=${BN_UNICODE_DIR}/UnicodeData.txt"
          "-DEXCLUSIONS=${BN_UNICODE_DIR}/CompositionExclusions.txt" "-DCLASSES=${bn_unicode_classes}"
          "-DPAIRS=${bn_unicode_pairs}" -P "${CMAKE_CURRENT_SOURCE_DIR}/composition.cmake"
  DEPENDS "${BN_UNICODE_DIR}/UnicodeData.txt" "${BN_UNICODE_DIR}/CompositionExclusions.txt"
          "${CMAKE_CURRENT_SOURCE_DIR}/composition.cmake"
  COMMENT "Picking out Unicode's data on composition"
  VERBATIM)

add_library(bn_unicode STATIC composition.cpp "${bn_unicode_classes}" "${bn_unicode_pairs}")
target_include_directories(bn_unicode PUBLIC include PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(bn_unicode PRIVATE bn_options)
# composition.cpp packs a few thousand entries as it compiles, in single
# passes, well within the steps GCC and clang allow it; MSVC allows far
# fewer by default, so it is given as many.
if(MSVC)
  target_compile_options(bn_unicode PRIVATE /constexpr:steps1048576)
endif()
# The version, for whatever says which one the tables are of.
target_compile_definitions(bn_unicode PRIVATE "BN_UNICODE_VERSION=\"${bn_unicode_version}\"")
# Unicode's test of normalization, for the tests that hold the tables to it.
set_target_properties(bn_unicode PROPERTIES BN_NORMALIZATION_TEST "${BN_UNICODE_DIR}/NormalizationTest.txt")
