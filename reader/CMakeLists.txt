# reader: the application. It holds App, which runs the screen or the checks
# that it is given; the functions that set up each viewer in it (viewers.h);
# the screens (the test pattern, and the viewers of drawings, text and
# books); the books a viewer shows, and the code that finds and draws a
# book's page; and the code that shows a page from the list of its glyphs
# and its pictures. It uses core, epub, draw and layout. It names no device
# check: those are a part of their own (checks), which uses this one. It
# does not link the hardware layer: it reaches the hardware
# through the interfaces of core that an entry point passes it
# (reader::Services, app/include/app/default_services.h).
add_library(bn_reader STATIC
  src/actions.cpp
  src/app.cpp
  src/battery_level.cpp
  src/card_paths.cpp
  src/tour_cache.cpp
  src/book_importer.cpp
  src/book_input.cpp
  src/book_menu.cpp
  src/book_notes.cpp
  src/book_progress.cpp
  src/book_shelf.cpp
  src/book_viewer.cpp
  src/built_in_tables.cpp
  src/chapter_titles.cpp
  src/contents_places.cpp
  src/control_session.cpp
  src/controls.cpp
  src/controls_viewer.cpp
  src/cover_search.cpp
  src/desk.cpp
  src/device_menu.cpp
  src/device_settings.cpp
  src/displayed_page.cpp
  src/drawing_viewer.cpp
  src/foreground_import.cpp
  src/glyph_panel.cpp
  src/gray_rows.cpp
  src/import_ahead.cpp
  src/import_memory.cpp
  src/import_ahead_chooser.cpp
  src/log_line.cpp
  src/library_cover.cpp
  src/library_covers.cpp
  src/library_index.cpp
  src/library_screen.cpp
  src/title_reader.cpp
  src/menu.cpp
  src/menu_drawer.cpp
  src/menu_session.cpp
  src/page_count.cpp
  src/page_index.cpp
  src/page_drawer.cpp
  src/page_look.cpp
  src/page_parts.cpp
  src/page_finder.cpp
  src/page_history.cpp
  src/page_memory.cpp
  src/workspace.cpp
  src/page_pictures.cpp
  src/page_preparation.cpp
  src/section_pages.cpp
  src/page_route.cpp
  src/pagination_key.cpp
  src/panel_recovery.cpp
  src/part_spots.cpp
  src/pattern_viewer.cpp
  src/reader_settings.cpp
  src/reading_order.cpp
  src/reading_progress.cpp
  src/reading_stats.cpp
  src/screen_text.cpp
  src/settings_file.cpp
  src/settings_keeper.cpp
  src/settings_session.cpp
  src/shelf_importer.cpp
  src/shapes.cpp
  src/shell.cpp
  src/sleep_drawer.cpp
  src/storage_meter.cpp
  src/text_viewer.cpp
  src/viewer_diagnostics.cpp
  src/viewer_menu.cpp
  src/viewer_sleep.cpp
  src/viewers.cpp)
target_include_directories(bn_reader PUBLIC include)
if(BN_BOOK_RESPONSIVENESS)
  target_compile_definitions(bn_reader PUBLIC BN_BOOK_RESPONSIVENESS=1)
endif()
# Only app.cpp uses the version. The string changes with every commit
# (cmake/BnVersion.cmake), so a definition for the whole part would compile
# every file of it again after each one.
set_source_files_properties(src/app.cpp PROPERTIES COMPILE_DEFINITIONS BN_VERSION_STRING="${BN_VERSION_STRING}")
# The reader's headers include headers of every part listed as PUBLIC: many
# of them include epub and layout headers. So whatever includes a reader
# header gets those parts' include directories with it. Only the reader's
# sources use the built-in hyphenation tables.
target_link_libraries(bn_reader
  PUBLIC bn_core bn_draw bn_layout bn_epub
  PRIVATE bn_hyph_en_us bn_options)
