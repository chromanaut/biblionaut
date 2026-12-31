# Runtime font processing shared by the reader and host tools. The caller
# supplies FreeType for its platform. Only builds with shaping need the
# script libraries and the embedded font loader.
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
