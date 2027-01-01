# fonts: measures and draws glyphs from font files, shapes text, and caches
# glyphs. The firmware and the host tools both use it. The caller names its
# platform's FreeType target in BN_FONT_FREETYPE. The sources that shape text
# are in the library only if the caller has added HarfBuzz and SheenBidi
# (third_party/shaping.cmake).
add_library(bn_fonts STATIC
  src/card_glyphs.cpp
  src/face_tables.cpp
  src/file_capital.cpp
  src/glyph.cpp
  src/glyph_cache.cpp
  src/measurement.cpp
  src/metric_cache.cpp
  src/runtime_face.cpp
  src/stems.cpp)
target_include_directories(bn_fonts PUBLIC include)
target_link_libraries(bn_fonts PUBLIC bn_layout bn_draw bn_epub ${BN_FONT_FREETYPE} PRIVATE bn_options)

# The checksums of the built-in font files, which bn-builtin-pack writes for a
# custom preset. They become part of a compile command, so check that each is
# a number.
if(NOT BN_FONT_CHECKSUMS)
  set(BN_FONT_CHECKSUMS "${BN_ROOT}/tools/font/presets/builtin.crc")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${BN_FONT_CHECKSUMS}")
file(STRINGS "${BN_FONT_CHECKSUMS}" bn_checksums)
list(LENGTH bn_checksums bn_count)
if(NOT bn_count EQUAL 13)
  message(FATAL_ERROR "Expected 13 reading font checksums in ${BN_FONT_CHECKSUMS}")
endif()
foreach(value IN LISTS bn_checksums)
  string(LENGTH "${value}" length)
  if(NOT length EQUAL 8 OR NOT value MATCHES "^[0-9A-Fa-f]+$")
    message(FATAL_ERROR "Invalid reading font checksum in ${BN_FONT_CHECKSUMS}")
  endif()
endforeach()
list(JOIN bn_checksums "U,0x" bn_values)
set_property(SOURCE src/runtime_face.cpp APPEND PROPERTY COMPILE_DEFINITIONS "BN_BUILTIN_CHECKSUMS=0x${bn_values}U")

if(TARGET bn_harfbuzz)
  target_sources(bn_fonts PRIVATE
    src/book_fonts.cpp
    src/embedded_face.cpp
    src/font_sources.cpp
    src/shaped_line.cpp)
  target_link_libraries(bn_fonts PRIVATE bn_harfbuzz bn_sheenbidi)
  if(BN_COMPACT_BOOK_FONTS)
    target_compile_definitions(bn_fonts PUBLIC BN_COMPACT_BOOK_FONTS=1)
  endif()
endif()
