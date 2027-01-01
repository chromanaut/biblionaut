# reader: the book viewer and its menu, and the classes that prepare and draw
# the pages of a book.
#
# reader and library do not link each other. app switches between their screens
# (app/screen_switcher.h).
add_library(bn_reader STATIC
  src/book_menu.cpp
  src/book_menu_end.cpp
  src/book_menu_stats.cpp
  src/book_viewer.cpp
  src/import_memory.cpp
  src/page_chrome.cpp
  src/page_drawer.cpp
  src/page_memory.cpp
  src/page_preparation.cpp
  src/panel_recovery.cpp
  src/reading_progress.cpp
  src/sleep_drawer.cpp
  src/text_choices.cpp
  src/viewer_diagnostics.cpp
  src/viewer_sleep.cpp
  src/workspace_sizes.cpp)
target_include_directories(bn_reader PUBLIC include)
# Only the sources use the built-in hyphenation tables.
target_link_libraries(bn_reader
  PUBLIC bn_settings bn_books bn_core bn_draw bn_layout bn_epub bn_ui
  PRIVATE bn_hyph_en_us bn_options)
