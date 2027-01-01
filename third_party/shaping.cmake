# HarfBuzz and SheenBidi, for the book viewer and the standalone shaping
# check. The host and firmware builds both use this file, so both have the
# same Unicode data, OpenType shapers, and allocation hooks
# (fonts/src/shaped_line.cpp).
include(BnDownload)
include(FetchContent)

function(bn_shaping_source name url hash)
  bn_download("${url}" "${hash}" archive)
  FetchContent_Declare(${name} URL "${archive}" URL_HASH SHA256=${hash}
                       SOURCE_SUBDIR not-built-by-its-own-cmake)
  FetchContent_MakeAvailable(${name})
  set(${name}_SOURCE_DIR "${${name}_SOURCE_DIR}" PARENT_SCOPE)
endfunction()

bn_shaping_source(harfbuzz "https://github.com/harfbuzz/harfbuzz/releases/download/13.0.1/harfbuzz-13.0.1.tar.xz"
                  3553d943401c34ab9b8c75f35cdb8452ca660233b0e9d4a22395ce5245484bd7)
bn_shaping_source(sheenbidi "https://github.com/Tehreer/SheenBidi/archive/refs/tags/v2.9.0.tar.gz"
                  e90ae142c6fc8b94366f3526f84b349a2c10137f87093db402fe51f6eace6d13)
add_library(bn_harfbuzz STATIC "${harfbuzz_SOURCE_DIR}/src/harfbuzz.cc")
target_compile_definitions(bn_harfbuzz PRIVATE HB_TINY HB_CUSTOM_MALLOC HAVE_STDBOOL_H)
target_include_directories(bn_harfbuzz SYSTEM PUBLIC "${harfbuzz_SOURCE_DIR}/src")
add_library(bn_sheenbidi STATIC "${sheenbidi_SOURCE_DIR}/Source/SheenBidi.c")
target_compile_definitions(bn_sheenbidi PRIVATE SB_CONFIG_UNITY malloc=bn_bidi_malloc free=bn_bidi_free)
target_include_directories(bn_sheenbidi SYSTEM PUBLIC "${sheenbidi_SOURCE_DIR}/Headers")
if(NOT MSVC)
  target_compile_options(bn_harfbuzz PRIVATE -Os -w)
  target_compile_options(bn_sheenbidi PRIVATE -Os -w)
endif()

if(NOT BN_SHAPING_CHECK)
  return()
endif()

set(bn_script_fonts "https://raw.githubusercontent.com/notofonts/notofonts.github.io/d14cc173a70dc57962ed2d4ad278fc9df83bf9f3/fonts")
bn_download_to("${bn_script_fonts}/NotoNaskhArabic/unhinted/ttf/NotoNaskhArabic-Regular.ttf"
               c34fdbd98af4dbc45ca192a23d2eeb77032add83086f5fe32957d23b3f36b221 "${CMAKE_BINARY_DIR}/arabic.bin")
bn_download_to("${bn_script_fonts}/NotoSansDevanagari/unhinted/ttf/NotoSansDevanagari-Regular.ttf"
               9c7d935139ea6a1e6ad9dbac4f6d27ece1e04bca8123c8888d00a0f9df4724cd "${CMAKE_BINARY_DIR}/indic.bin")

# The shaping check must run without a card, and must never write to the
# reader's fonts partition. The build therefore extracts the style sheet and
# an embedded font from a book in corpus/, and the check includes them.
set(bn_hebrew_book "${BN_ROOT}/corpus/idpf-epub3-samples/israelsailing.epub")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${bn_hebrew_book}")
file(ARCHIVE_EXTRACT INPUT "${bn_hebrew_book}" DESTINATION "${CMAKE_BINARY_DIR}/shaping"
     PATTERNS "OEBPS/default.css" "OEBPS/Fonts/DejaVuSans.ttf")
configure_file("${CMAKE_BINARY_DIR}/shaping/OEBPS/Fonts/DejaVuSans.ttf" "${CMAKE_BINARY_DIR}/hebrew.bin" COPYONLY)
configure_file("${CMAKE_BINARY_DIR}/shaping/OEBPS/default.css" "${CMAKE_BINARY_DIR}/sheet.bin" COPYONLY)
