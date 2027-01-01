# reader: the book viewer, its menu, and what prepares and draws a book's pages.
#
# It does not link the library, nor the library it: app shows one or the other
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
