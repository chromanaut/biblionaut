# reader: the application. It holds App, which runs the screen or the checks
# that it is given; the functions that set up each viewer in it (viewers.h);
# the screens (the test pattern, and the viewers of drawings, text and
# books); the books a viewer shows, and the code that finds and draws a
# book's page. It makes its screens with ui, and uses core, epub, draw and
# layout. It names no device check: those are a part of their own (checks), which uses this one. It
# does not link the hardware layer: it reaches the hardware
# through the interfaces of core that an entry point passes it
# (reader::Services, app/include/app/default_services.h).
#
# The reader is two libraries, and both have their headers in include/reader.
# bn_reader_base holds the pieces that need no screen: the importer, the book
# shelf and the library's index, the search for a page, a page's pictures, the
# settings, and the reading statistics. It does not link ui, so a file of it
# that includes a header of ui, or a header of a screen, does not compile. A
# file that needs one belongs in bn_reader, below. A few headers of bn_reader
# include nothing of ui, so tests/CMakeLists.txt also links bn_reader_base
# without bn_reader.
add_library(bn_reader_base STATIC
  src/battery_level.cpp
  src/card_paths.cpp
  src/tour_cache.cpp
  src/book_importer.cpp
  src/book_notes.cpp
  src/book_page.cpp
  src/book_progress.cpp
  src/book_shelf.cpp
  src/book_tour.cpp
  src/built_in_tables.cpp
  src/chapter_titles.cpp
  src/contents_places.cpp
  src/cover_search.cpp
  src/device_settings.cpp
  src/displayed_page.cpp
  src/footnote_range.cpp
  src/foreground_import.cpp
  src/gray_rows.cpp
  src/import_ahead.cpp
  src/import_ahead_chooser.cpp
  src/library_index.cpp
  src/license_texts.cpp
  src/menu_contents.cpp
  src/title_reader.cpp
  src/page_count.cpp
  src/page_index.cpp
  src/page_finder.cpp
  src/page_history.cpp
  src/page_pictures.cpp
  src/workspace.cpp
  src/section_pages.cpp
  src/page_route.cpp
  src/pagination_key.cpp
  src/reader_settings.cpp
  src/reading_order.cpp
  src/reading_calendar.cpp
  src/reading_stats.cpp
  src/settings_file.cpp
  src/settings_keeper.cpp
  src/settings_session.cpp
  src/shelf_importer.cpp
  src/stats_store.cpp
  src/storage_meter.cpp)
target_include_directories(bn_reader_base PUBLIC include)
# Writes the license texts that the About list shows as the tables that
# license_texts.cpp compiles in (third_party/licenses/texts.cmake). The build
# looks for new texts each time it runs.
set(bn_license_dir "${CMAKE_CURRENT_BINARY_DIR}/licenses")
set(bn_license_texts "${BN_ROOT}/third_party/licenses/about")
file(GLOB bn_license_files CONFIGURE_DEPENDS "${bn_license_texts}/*.txt")
set(bn_license_tables "")
foreach(table bytes paragraphs numbers names)
  list(APPEND bn_license_tables "${bn_license_dir}/license_${table}.inc")
endforeach()
add_custom_command(
  OUTPUT ${bn_license_tables}
  COMMAND "${CMAKE_COMMAND}" "-DTEXTS=${bn_license_texts}" "-DBYTES=${bn_license_dir}/license_bytes.inc"
          "-DPARAGRAPHS=${bn_license_dir}/license_paragraphs.inc" "-DNUMBERS=${bn_license_dir}/license_numbers.inc"
          "-DNAMES=${bn_license_dir}/license_names.inc" -P "${BN_ROOT}/third_party/licenses/texts.cmake"
  DEPENDS ${bn_license_files} "${BN_ROOT}/third_party/licenses/texts.cmake"
  COMMENT "Writing the license texts that the About list shows"
  VERBATIM)
target_sources(bn_reader_base PRIVATE ${bn_license_tables})
set_source_files_properties(src/license_texts.cpp PROPERTIES INCLUDE_DIRECTORIES "${bn_license_dir}")
# A definition that a header of the reader reads goes on bn_reader_base, which
# passes it to bn_reader and to everything that uses the reader. Set on
# bn_reader alone, it would leave the two libraries with different versions of
# the same header.
if(BN_LIVE_FONTS)
  target_compile_definitions(bn_reader_base PUBLIC BN_LIVE_FONTS=1)
elseif(BN_RUNTIME_BOOK)
  target_compile_definitions(bn_reader_base PUBLIC BN_READER_PICTURES=1 BN_RUNTIME_BOOK=1)
  if(BN_RUNTIME_SIZES)
    target_compile_definitions(bn_reader_base PUBLIC BN_RUNTIME_SIZES=1)
  endif()
  if(BN_RUNTIME_MIXED OR BN_RUNTIME_SIZES)
    target_compile_definitions(bn_reader_base PUBLIC BN_RUNTIME_MIXED=1)
  endif()
elseif(BN_READER_BOOK)
  target_compile_definitions(bn_reader_base PUBLIC BN_READER_PICTURES=1)
endif()
if(BN_BOOK_RESPONSIVENESS)
  target_compile_definitions(bn_reader_base PUBLIC BN_BOOK_RESPONSIVENESS=1)
endif()
# Only the reader's sources use the built-in hyphenation tables.
target_link_libraries(bn_reader_base
  PUBLIC bn_core bn_draw bn_layout bn_epub
  PRIVATE bn_hyph_en_us bn_options)

# The screens, what draws them, and the application that runs them.
add_library(bn_reader STATIC
  src/about.cpp
  src/app.cpp
  src/book_menu.cpp
  src/book_menu_stats.cpp
  src/book_viewer.cpp
  src/clock_menu.cpp
  src/controls_viewer.cpp
  src/device_menu.cpp
  src/drawing_viewer.cpp
  src/import_memory.cpp
  src/library_cover.cpp
  src/library_covers.cpp
  src/library_screen.cpp
  src/library_stats.cpp
  src/license_page.cpp
  src/page_chrome.cpp
  src/page_drawer.cpp
  src/page_memory.cpp
  src/workspace_sizes.cpp
  src/page_preparation.cpp
  src/panel_recovery.cpp
  src/pattern_viewer.cpp
  src/reading_progress.cpp
  src/settings_menu.cpp
  src/settings_screen.cpp
  src/shell.cpp
  src/sleep_drawer.cpp
  src/stats_rows.cpp
  src/version.cpp
  src/viewer_diagnostics.cpp
  src/viewer_menu.cpp
  src/viewer_sleep.cpp
  src/viewers.cpp)
# Writes the version header (reader/version.h). This target runs at every build,
# but rewrites the header only when the version changes. Only version.cpp includes
# it, so a new commit recompiles one file.
set(bn_version_dir "${CMAKE_CURRENT_BINARY_DIR}/version")
add_custom_target(bn_version
  COMMAND "${CMAKE_COMMAND}" "-DBN_ROOT=${BN_ROOT}" "-DBN_GIT=${GIT_EXECUTABLE}" "-DBN_RELEASE=${BN_VERSION_BASE}"
          "-DBN_HEADER=${bn_version_dir}/build_version.h" -P "${BN_ROOT}/cmake/write_version.cmake"
  BYPRODUCTS "${bn_version_dir}/build_version.h"
  COMMENT "Reading the current commit"
  VERBATIM)
add_dependencies(bn_reader bn_version)
set_source_files_properties(src/version.cpp PROPERTIES INCLUDE_DIRECTORIES "${bn_version_dir}")
# The reader's headers include headers of every part listed as PUBLIC: many
# of them include epub, layout and ui headers. So whatever includes a reader
# header gets those parts' include directories with it.
target_link_libraries(bn_reader
  PUBLIC bn_reader_base bn_core bn_draw bn_layout bn_epub bn_ui
  PRIVATE bn_hyph_en_us bn_options)
