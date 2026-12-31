# books: the books on the card and what the reader does with them, with nothing
# on a screen. It holds the shelf and the library's index, the importer, the
# search for a page, a book's place, a page's pictures, and the reading
# statistics.
#
# It does not link ui, or any part with a screen, so a file of it that includes
# one of their headers does not compile. A piece that draws, or that reads the
# saved settings, belongs in settings or in the part of its screen.
add_library(bn_books STATIC
  src/book_importer.cpp
  src/book_notes.cpp
  src/book_page.cpp
  src/book_progress.cpp
  src/book_shelf.cpp
  src/book_tour.cpp
  src/built_in_tables.cpp
  src/card_paths.cpp
  src/chapter_titles.cpp
  src/contents_places.cpp
  src/cover_search.cpp
  src/displayed_page.cpp
  src/footnote_range.cpp
  src/foreground_import.cpp
  src/gray_rows.cpp
  src/import_ahead.cpp
  src/import_ahead_chooser.cpp
  src/library_index.cpp
  src/menu_contents.cpp
  src/page_count.cpp
  src/page_finder.cpp
  src/page_history.cpp
  src/page_index.cpp
  src/page_pictures.cpp
  src/page_route.cpp
  src/pagination_key.cpp
  src/reading_calendar.cpp
  src/reading_order.cpp
  src/reading_stats.cpp
  src/section_pages.cpp
  src/shelf_importer.cpp
  src/stats_store.cpp
  src/storage_meter.cpp
  src/title_reader.cpp
  src/tour_cache.cpp
  src/workspace.cpp)
target_include_directories(bn_books PUBLIC include)
# A definition that a header of these parts reads goes on bn_books, which passes
# it to every part above. Set on one of those alone, it would leave the
# libraries with different versions of the same header.
if(BN_RUNTIME_FONTS)
  target_compile_definitions(bn_books PUBLIC BN_RUNTIME_FONTS=1)
elseif(BN_LIVE_FONTS)
  target_compile_definitions(bn_books PUBLIC BN_LIVE_FONTS=1)
elseif(BN_RUNTIME_BOOK)
  target_compile_definitions(bn_books PUBLIC BN_READER_PICTURES=1 BN_RUNTIME_BOOK=1)
  if(BN_RUNTIME_SIZES)
    target_compile_definitions(bn_books PUBLIC BN_RUNTIME_SIZES=1)
  endif()
  if(BN_RUNTIME_MIXED OR BN_RUNTIME_SIZES)
    target_compile_definitions(bn_books PUBLIC BN_RUNTIME_MIXED=1)
  endif()
elseif(BN_READER_BOOK)
  target_compile_definitions(bn_books PUBLIC BN_READER_PICTURES=1)
endif()
if(BN_BOOK_RESPONSIVENESS)
  target_compile_definitions(bn_books PUBLIC BN_BOOK_RESPONSIVENESS=1)
endif()
# Only the sources use the built-in hyphenation tables.
target_link_libraries(bn_books
  PUBLIC bn_core bn_draw bn_layout bn_epub
  PRIVATE bn_hyph_en_us bn_options)
