# reader: the application. It holds App, which runs the screen or the checks
# that it is given; the functions that set up each check and each viewer in
# it (checks.h, viewers.h); the screens (the test pattern, and the viewers of
# drawings, text and books); the books a viewer shows, and the code that
# finds and draws a book's page; the code that shows a page from the list
# of its glyphs and its pictures; and the device checks. It uses every other
# portable part. It does not link the hardware layer: it reaches the hardware
# through the interfaces of core that an entry point passes it
# (reader::Services, app/include/app/default_services.h).
add_library(bn_reader STATIC
  src/actions.cpp
  src/app.cpp
  src/battery_level.cpp
  src/book_check.cpp
  src/card_paths.cpp
  src/book_importer.cpp
  src/book_shelf.cpp
  src/book_viewer.cpp
  src/built_in_tables.cpp
  src/chapter_titles.cpp
  src/checks.cpp
  src/controls.cpp
  src/controls_viewer.cpp
  src/drawing_viewer.cpp
  src/glyph_panel.cpp
  src/gray_rows.cpp
  src/import_check.cpp
  src/layout_check.cpp
  src/menu.cpp
  src/menu_drawer.cpp
  src/page_count.cpp
  src/page_drawer.cpp
  src/page_finder.cpp
  src/page_pictures.cpp
  src/pages_check.cpp
  src/pattern_viewer.cpp
  src/power_check.cpp
  src/settings_file.cpp
  src/shelf_importer.cpp
  src/storage_check.cpp
  src/storage_meter.cpp
  src/text_viewer.cpp
  src/viewers.cpp)
target_include_directories(bn_reader PUBLIC include)
target_compile_definitions(bn_reader PRIVATE BN_VERSION_STRING="${BN_VERSION_STRING}")
# The reader's headers include headers of every part listed as PUBLIC: many
# of them include epub and layout headers, and pages_check.h includes the
# built-in hyphenation tables' header. So whatever includes a reader header
# gets those parts' include directories with it.
target_link_libraries(bn_reader
  PUBLIC bn_core bn_draw bn_layout bn_epub bn_hyph_en_us
  PRIVATE bn_options)
