# layout: book layout. Hyphenation, line breaking, the lines of a paragraph,
# the measures and settings that text is laid out with (a made-up face, and a
# fonts image's faces), the text of a list item's marker, the pages of a
# chapter read from its segment, and where each glyph of a line goes. Its
# output is lines and the positions of glyphs; it never touches pixels.
#
# Depends on core, on draw (the fonts image, and the measures of letters
# drawn from its outlines), on epub (the segment's reader, the bundle's
# totals, the style values and the kinds of face), and on Unicode's combining
# classes, which third_party/unicode builds and no header of this part exposes.
add_library(bn_layout STATIC
  src/block_cursor.cpp
  src/block_setting.cpp
  src/capital_gatherer.cpp
  src/chapter_hyphenators.cpp
  src/chapter_pager.cpp
  src/chapter_pager_rows.cpp
  src/face_measure.cpp
  src/face_setting.cpp
  src/font_coverage.cpp
  src/font_resolver.cpp
  src/hyphenator.cpp
  src/known_blocks.cpp
  src/line_breaker.cpp
  src/line_digest.cpp
  src/line_placer.cpp
  src/list_marker.cpp
  src/made_up_face.cpp
  src/made_up_setting.cpp
  src/page_chooser.cpp
  src/page_digest.cpp
  src/paragraph_setter.cpp
  src/reading_choices.cpp
  src/table_columns.cpp)
target_include_directories(bn_layout PUBLIC include)
target_link_libraries(bn_layout
  PUBLIC bn_core bn_draw bn_epub
  PRIVATE bn_unicode bn_options)
