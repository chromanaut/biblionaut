# epub reads EPUB files and imports their chapters into bundles. It contains the
# readers of ZIP, XML, the package, the table of contents, and CSS, the chapter
# importer, and the writers and readers of the files that the importer fills.
#
# It depends on core, expat, and Unicode's composition tables.
# third_party/expat and third_party/unicode download and build the last two, and
# no header of epub exposes them.
add_library(bn_epub STATIC
  src/book_bundle.cpp
  src/book_files.cpp
  src/book_path.cpp
  src/bundle.cpp
  src/chapter_import.cpp
  src/character_set.cpp
  src/contents_index.cpp
  src/css.cpp
  src/css_declarations.cpp
  src/css_families.cpp
  src/css_names.cpp
  src/css_rules.cpp
  src/css_selectors.cpp
  src/document_blocks.cpp
  src/document_names.cpp
  src/document_sheets.cpp
  src/html_entities.cpp
  src/import_characters.cpp
  src/import_links.cpp
  src/import_pictures.cpp
  src/import_reason.cpp
  src/import_sources.cpp
  src/import_styles.cpp
  src/mark_composer.cpp
  src/package.cpp
  src/package_digest.cpp
  src/place_file.cpp
  src/quote_marks.cpp
  src/segment.cpp
  src/segment_reader.cpp
  src/segment_writer.cpp
  src/sheets_digest.cpp
  src/style_stack.cpp
  src/text_caser.cpp
  src/toc.cpp
  src/toc_digest.cpp
  src/xml.cpp
  src/xml_digest.cpp
  src/xml_batch.cpp
  src/xml_repair.cpp
  src/xml_token_limit.cpp
  src/zip.cpp)
if(NOT ESP_PLATFORM OR BN_IMPORT_JOBS OR BN_IMPORT_JOB_CHECK)
  target_sources(bn_epub PRIVATE src/xml_jobs.cpp)
  target_compile_definitions(bn_epub PUBLIC BN_IMPORT_JOBS=1)
endif()
target_include_directories(bn_epub PUBLIC include)
target_link_libraries(bn_epub
  PUBLIC bn_core
  PRIVATE bn_expat bn_unicode bn_options)
