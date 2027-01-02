# layout: lays out the text of a book. This part hyphenates words, breaks
# paragraphs into lines, divides a chapter into pages, and positions the glyphs
# of a line. It never draws pixels.
#
# It depends on core, on draw (the fonts image and the measures of its glyphs),
# on epub (the segment reader and the style values), and on Unicode's combining
# classes. third_party/unicode builds the combining classes, and no header of
# this part exposes them.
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
  src/mark_placer.cpp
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
