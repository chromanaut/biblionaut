# reader: the application. The switchboard that runs the screen or the check
# a build asks for (App), the screens (the test pattern, and the viewers of
# drawings, text and books), the books a viewer shows and the finding and
# drawing of a book's page, the showing of a page from the list of its
# glyphs and its pictures, and the device checks. The only part that knows
# about all the others and wires them together.
add_library(bn_reader STATIC
  src/actions.cpp
  src/app.cpp
  src/book_check.cpp
  src/book_epub.cpp
  src/book_importer.cpp
  src/book_shelf.cpp
  src/book_viewer.cpp
  src/built_in_tables.cpp
  src/drawing_viewer.cpp
  src/glyph_panel.cpp
  src/gray_rows.cpp
  src/import_check.cpp
  src/layout_check.cpp
  src/menu.cpp
  src/menu_drawer.cpp
  src/page_drawer.cpp
  src/page_finder.cpp
  src/page_pictures.cpp
  src/pages_check.cpp
  src/pattern_viewer.cpp
  src/power_check.cpp
  src/storage_check.cpp
  src/storage_meter.cpp
  src/text_viewer.cpp)
target_include_directories(bn_reader PUBLIC include)
target_compile_definitions(bn_reader PRIVATE BN_VERSION_STRING="${BN_VERSION_STRING}")
target_link_libraries(bn_reader
  PUBLIC bn_core bn_draw
  PRIVATE bn_layout bn_epub bn_hw bn_hyph_en_us bn_options)
