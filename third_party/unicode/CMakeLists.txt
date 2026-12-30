# Builds tables from the Unicode Character Database:
#
#   - for unicode/composition.h, each character's canonical combining class,
#     the pairs of characters that canonical composition combines into one
#     (Unicode Standard Annex #15), and the combining marks;
#   - for unicode/case.h, the case mappings.
#
# Unicode's data is not in this repository. At configure time, the build
# downloads the files below, of the version named below, and checks each
# against its SHA-256 (cmake/BnDownload.cmake). During the build,
# composition.cmake and case.cmake extract the data that the tables need and
# write it as C++, which composition.cpp and case.cpp pack at compile time.
# A build with tests also downloads NormalizationTest.txt, Unicode's own test
# of normalization, and checks the mark composer against it. The tests check
# the case tables against UnicodeData.txt and SpecialCasing.txt.
#
# BN_UNICODE_DIR is the folder to which the build copies the files.
#
# To use another version, change the version and every hash together.
include(BnDownload)
set(bn_unicode_version 17.0.0)
set(bn_unicode_url "https://www.unicode.org/Public/${bn_unicode_version}/ucd")
set(BN_UNICODE_DIR "${CMAKE_BINARY_DIR}/_deps/unicode" CACHE PATH
    "The folder the Unicode Character Database's files are copied to")

# Copies the database's file `name` to BN_UNICODE_DIR.
function(bn_unicode_fetch name hash)
  bn_download_to("${bn_unicode_url}/${name}" "${hash}" "${BN_UNICODE_DIR}/${name}")
endfunction()

bn_unicode_fetch(UnicodeData.txt 2e1efc1dcb59c575eedf5ccae60f95229f706ee6d031835247d843c11d96470c)
bn_unicode_fetch(CompositionExclusions.txt 2f239196ef3b5b61db5cc476e9bd80f534d15aa1b74e1be1dea5d042a344c85f)
bn_unicode_fetch(SpecialCasing.txt efc25faf19de21b92c1194c111c932e03d2a5eaf18194e33f1156e96de4c9588)
if(BN_BUILD_TESTS)
  bn_unicode_fetch(NormalizationTest.txt 5019ffd530751a741900c849c0e010332f142a3612234639bd200b82138a87db)
endif()

set(bn_unicode_classes "${CMAKE_CURRENT_BINARY_DIR}/composition_classes.inc")
set(bn_unicode_pairs "${CMAKE_CURRENT_BINARY_DIR}/composition_pairs.inc")
set(bn_unicode_marks "${CMAKE_CURRENT_BINARY_DIR}/composition_marks.inc")
add_custom_command(
  OUTPUT "${bn_unicode_classes}" "${bn_unicode_pairs}" "${bn_unicode_marks}"
  COMMAND ${CMAKE_COMMAND} "-DDATA=${BN_UNICODE_DIR}/UnicodeData.txt"
          "-DEXCLUSIONS=${BN_UNICODE_DIR}/CompositionExclusions.txt" "-DCLASSES=${bn_unicode_classes}"
          "-DPAIRS=${bn_unicode_pairs}" "-DMARKS=${bn_unicode_marks}"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/composition.cmake"
  DEPENDS "${BN_UNICODE_DIR}/UnicodeData.txt" "${BN_UNICODE_DIR}/CompositionExclusions.txt"
          "${CMAKE_CURRENT_SOURCE_DIR}/composition.cmake"
  COMMENT "Picking out Unicode's data on composition"
  VERBATIM)

set(bn_unicode_cases "")
foreach(kind upper lower title long)
  list(APPEND bn_unicode_cases "${CMAKE_CURRENT_BINARY_DIR}/case_${kind}.inc")
endforeach()
add_custom_command(
  OUTPUT ${bn_unicode_cases}
  COMMAND ${CMAKE_COMMAND} "-DDATA=${BN_UNICODE_DIR}/UnicodeData.txt" "-DSPECIAL=${BN_UNICODE_DIR}/SpecialCasing.txt"
          "-DUPPER=${CMAKE_CURRENT_BINARY_DIR}/case_upper.inc" "-DLOWER=${CMAKE_CURRENT_BINARY_DIR}/case_lower.inc"
          "-DTITLE=${CMAKE_CURRENT_BINARY_DIR}/case_title.inc" "-DLONG=${CMAKE_CURRENT_BINARY_DIR}/case_long.inc"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/case.cmake"
  DEPENDS "${BN_UNICODE_DIR}/UnicodeData.txt" "${BN_UNICODE_DIR}/SpecialCasing.txt"
          "${CMAKE_CURRENT_SOURCE_DIR}/case.cmake"
  COMMENT "Picking out Unicode's case mappings"
  VERBATIM)

add_library(bn_unicode STATIC composition.cpp case.cpp "${bn_unicode_classes}" "${bn_unicode_pairs}"
                              "${bn_unicode_marks}" ${bn_unicode_cases})
target_include_directories(bn_unicode PUBLIC include PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(bn_unicode PRIVATE bn_options)
# composition.cpp and case.cpp pack a few thousand entries at compile time.
# That is well within the constant-evaluation steps that GCC and clang allow.
# MSVC allows far fewer by default, so the build raises its limit.
if(MSVC)
  target_compile_options(bn_unicode PRIVATE /constexpr:steps1048576)
endif()
# The version that unicode::Version() returns.
target_compile_definitions(bn_unicode PRIVATE "BN_UNICODE_VERSION=\"${bn_unicode_version}\"")
# The paths of Unicode's files against which the tests check the mark composer
# and the case tables.
set_target_properties(bn_unicode PROPERTIES BN_NORMALIZATION_TEST "${BN_UNICODE_DIR}/NormalizationTest.txt")
set_target_properties(bn_unicode PROPERTIES BN_UNICODE_DATA "${BN_UNICODE_DIR}/UnicodeData.txt"
                                            BN_SPECIAL_CASING "${BN_UNICODE_DIR}/SpecialCasing.txt")
