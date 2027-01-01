# Host tests: unit tests, end-to-end tests and the fuzz targets.

# The options the sanitizer runtime receives when a test runs. The heap
# tests request impossible sizes on purpose; without this option the runtime
# aborts instead of letting malloc return null.
set(bn_test_asan_options "allocator_may_return_null=1")

# zlib, which the tests use, as does bn-font (tools/font): the tests check
# the inflater's output against it, and make their ZIP files with it. On
# Windows it is the copy that third_party/zlib fetches.
if(NOT TARGET ZLIB::ZLIB)
  find_package(ZLIB REQUIRED)
endif()
if(BN_FUZZ AND APPLE AND ZLIB_INCLUDE_DIRS MATCHES "\\.sdk/usr/include$")
  # CMake found zlib's header in a macOS SDK, and LLVM's clang may be using
  # a different SDK. Each SDK has the header, and the compiler searches its
  # own without help. If the compile line named the other SDK's directory,
  # that SDK's C headers would come ahead of the C++ library's headers, and
  # the C++ library would then fail to compile. So this tells CMake that the
  # compiler already searches that directory, which keeps the directory off
  # the compile line.
  list(APPEND CMAKE_C_IMPLICIT_INCLUDE_DIRECTORIES ${ZLIB_INCLUDE_DIRS})
  list(APPEND CMAKE_CXX_IMPLICIT_INCLUDE_DIRECTORIES ${ZLIB_INCLUDE_DIRS})
endif()

add_subdirectory(fuzz)
if(BN_FUZZ)
  # A build for fuzzing has the fuzz targets and none of the other tests.
  return()
endif()

# GoogleTest's release, which the build downloads when it is configured
# (cmake/BnDownload.cmake) and checks against the hash.
include(BnDownload)
include(FetchContent)
set(bn_googletest_hash 6e3191c1455468b3fc35a417fb565c1c5071aee1b7e7f85e30cf48a98d37d8b5)
bn_download(https://github.com/google/googletest/releases/download/v1.18.0/googletest-1.18.0.tar.gz
            ${bn_googletest_hash} bn_googletest_archive)
FetchContent_Declare(
  googletest
  URL "${bn_googletest_archive}"
  URL_HASH SHA256=${bn_googletest_hash}
  SYSTEM)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
# With MSVC, GoogleTest links the C library that the tests and the code they
# test link (CMake's choice), not the one it would choose for itself.
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
# clang-tidy checks our code, not GoogleTest's.
set(_bn_clang_tidy "${CMAKE_CXX_CLANG_TIDY}")
set(CMAKE_CXX_CLANG_TIDY "")
FetchContent_MakeAvailable(googletest)
set(CMAKE_CXX_CLANG_TIDY "${_bn_clang_tidy}")
include(GoogleTest)

# One executable per part, linked against that part only, so a test cannot
# reach further than the code it tests.
function(bn_add_unit_test name)
  cmake_parse_arguments(arg "" "" "SOURCES;LIBS;LABELS" ${ARGN})
  add_executable(${name} ${arg_SOURCES})
  target_include_directories(${name} PRIVATE support)
  target_link_libraries(${name} PRIVATE ${arg_LIBS} bn_core_runtime bn_options GTest::gtest_main)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    # When GCC 15 optimizes a test that fills a vector and then resizes it, it
    # can report, wrongly, that the vector's own code writes past the end of
    # the memory. AddressSanitizer finds any real write past an end when the
    # sanitizer build runs the same tests.
    target_compile_options(${name} PRIVATE -Wno-array-bounds -Wno-stringop-overflow)
  endif()
  gtest_discover_tests(${name} PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}" LABELS "${arg_LABELS}")
endfunction()

bn_add_unit_test(core_tests
  SOURCES
    unit/core/arena_test.cpp
    unit/core/block_file_test.cpp
    unit/core/byte_map_test.cpp
    unit/core/byte_source_test.cpp
    unit/core/byte_store_test.cpp
    unit/core/checksum_test.cpp
    unit/core/crash_test.cpp
    unit/core/date_time_test.cpp
    unit/core/endian_test.cpp
    unit/core/file_replacement_test.cpp
    unit/core/fixed_text_test.cpp
    unit/core/flags_test.cpp
    unit/core/frame_test.cpp
    unit/core/heap_test.cpp
    unit/core/inflate_test.cpp
    unit/core/input_sampler_test.cpp
    unit/core/library_checks_test.cpp
    unit/core/light_test.cpp
    unit/core/metrics_test.cpp
    unit/core/nor_flash_test.cpp
    unit/core/number_text_test.cpp
    unit/core/region_heap_test.cpp
    unit/core/slot_file_test.cpp
    unit/core/storage_test.cpp
    unit/core/text_search_test.cpp
    unit/core/text_test.cpp
    unit/core/trace_level0_test.cpp
    unit/core/trace_level1_test.cpp
    unit/core/trace_stream_test.cpp
    unit/core/trace_test.cpp
    unit/core/utf8_test.cpp
    unit/core/wall_clock_test.cpp
  LIBS bn_core)

# The inflater is checked against zlib.
target_link_libraries(core_tests PRIVATE ZLIB::ZLIB)

bn_add_unit_test(draw_tests
  SOURCES
    unit/draw/dither_test.cpp
    unit/draw/divide_test.cpp
    unit/draw/drawing_maker_test.cpp
    unit/draw/face_plan_test.cpp
    unit/draw/fill_test.cpp
    unit/draw/fixed_test.cpp
    unit/draw/flatten_test.cpp
    unit/draw/font_outlines_test.cpp
    unit/draw/font_test.cpp
    unit/draw/gif_test.cpp
    unit/draw/glyph_store_test.cpp
    unit/draw/jpeg_scans_test.cpp
    unit/draw/jpeg_test.cpp
    unit/draw/letter_test.cpp
    unit/draw/marker_test.cpp
    unit/draw/outline_test.cpp
    unit/draw/picture_cache_test.cpp
    unit/draw/picture_maker_test.cpp
    unit/draw/picture_size_test.cpp
    unit/draw/png_test.cpp
    unit/draw/scale_test.cpp
    unit/draw/spool_test.cpp
    unit/draw/stroke_test.cpp
    unit/draw/svg_declarations_test.cpp
    unit/draw/svg_number_test.cpp
    unit/draw/svg_path_test.cpp
    unit/draw/svg_render_test.cpp
    unit/draw/svg_sheet_test.cpp
    unit/draw/svg_size_test.cpp
    unit/draw/svg_tags_test.cpp
    unit/draw/svg_transform_test.cpp
    unit/draw/svg_values_test.cpp
    unit/draw/test_pattern_test.cpp
  LIBS bn_draw)
# The PNG reader's tests make their files with zlib, which compresses them
# and computes the checksums.
target_link_libraries(draw_tests PRIVATE ZLIB::ZLIB)

if(TARGET bn-shape)
  add_test(NAME font-shaping COMMAND bn-shape "${CMAKE_BINARY_DIR}/arabic.bin" "${CMAKE_BINARY_DIR}/indic.bin"
                                     "${BN_ROOT}/corpus/idpf-epub3-samples/israelsailing.epub")
endif()

# The ZIP reader's tests make their ZIP files with zlib, which compresses
# them and computes the checksums.
bn_add_unit_test(epub_tests
  SOURCES
    unit/epub/book_bundle_test.cpp
    unit/epub/book_files_test.cpp
    unit/epub/book_path_test.cpp
    unit/epub/bundle_test.cpp
    unit/epub/chapter_import_test.cpp
    unit/epub/character_set_test.cpp
    unit/epub/contents_index_test.cpp
    unit/epub/css_families_test.cpp
    unit/epub/css_rules_test.cpp
    unit/epub/css_test.cpp
    unit/epub/document_blocks_test.cpp
    unit/epub/document_names_test.cpp
    unit/epub/document_sheets_test.cpp
    unit/epub/import_characters_test.cpp
    unit/epub/import_reason_test.cpp
    unit/epub/mark_composer_test.cpp
    unit/epub/memory_budget_test.cpp
    unit/epub/package_test.cpp
    unit/epub/place_file_test.cpp
    unit/epub/quote_marks_test.cpp
    unit/epub/segment_test.cpp
    unit/epub/sheets_digest_test.cpp
    unit/epub/style_stack_test.cpp
    unit/epub/text_caser_test.cpp
    unit/epub/toc_test.cpp
    unit/epub/xml_batch_test.cpp
    unit/epub/xml_repair_test.cpp
    unit/epub/xml_test.cpp
    unit/epub/xml_token_limit_test.cpp
    unit/epub/zip_test.cpp
  LIBS bn_epub bn_unicode)
target_link_libraries(epub_tests PRIVATE ZLIB::ZLIB)
# Unicode's own tests of normalization, against which the tests check the
# composer (third_party/unicode).
target_compile_definitions(epub_tests
  PRIVATE "BN_TEST_NORMALIZATION_FILE=\"$<TARGET_PROPERTY:bn_unicode,BN_NORMALIZATION_TEST>\"")
# The files that Unicode's case mappings are made from, against which the
# tests check the case tables (third_party/unicode).
target_compile_definitions(epub_tests
  PRIVATE "BN_TEST_UNICODE_DATA_FILE=\"$<TARGET_PROPERTY:bn_unicode,BN_UNICODE_DATA>\""
          "BN_TEST_SPECIAL_CASING_FILE=\"$<TARGET_PROPERTY:bn_unicode,BN_SPECIAL_CASING>\"")

# The tests pass paragraphs that they make up to the line breaker, and check
# it against trying every way of breaking them. They pass tables that they
# write themselves to the hyphenator, and check it against applying every
# pattern at every position in a word. They pass runs of lines that they
# make up to the page chooser, and check it against adding up the lines'
# heights over the whole run. They check the American English table that
# the build generates against the file it was generated from, and against
# words whose breaks TeX reports. The measure in the faces of a fonts image
# (FaceMeasure) and the code that assigns faces to a book's blocks and runs
# (FaceSetting) receive images that the tests write.
bn_add_unit_test(layout_tests
  SOURCES
    unit/layout/american_english_test.cpp
    unit/layout/chapter_hyphenators_test.cpp
    unit/layout/block_cursor_test.cpp
    unit/layout/block_setting_test.cpp
    unit/layout/capital_gatherer_test.cpp
    unit/layout/chapter_pager_test.cpp
    unit/layout/face_measure_test.cpp
    unit/layout/font_coverage_test.cpp
    unit/layout/face_setting_test.cpp
    unit/layout/hyphenator_test.cpp
    unit/layout/line_breaker_test.cpp
    unit/layout/line_digest_test.cpp
    unit/layout/line_placer_test.cpp
    unit/layout/list_marker_test.cpp
    unit/layout/made_up_face_test.cpp
    unit/layout/made_up_setting_test.cpp
    unit/layout/page_chooser_test.cpp
    unit/layout/page_digest_test.cpp
    unit/layout/paragraph_setter_test.cpp
    unit/layout/picture_shape_test.cpp
    unit/layout/reading_choices_test.cpp
    unit/layout/table_columns_test.cpp
  LIBS bn_layout bn_hyph_en_us)
target_compile_definitions(layout_tests PRIVATE
  "BN_AMERICAN_ENGLISH_TABLE=\"$<TARGET_PROPERTY:bn_hyph_en_us,BN_TABLE_FILE>\"")

# The desktop port, which the other host programs run on. Its tests include
# its own headers the way its sources do, as "desktop/...".
bn_add_unit_test(hw_tests
  SOURCES
    unit/hw/bare_i2c_test.cpp
    ${PROJECT_SOURCE_DIR}/hw/parts/bare_i2c.cpp
    unit/hw/card_compatibility_test.cpp
    unit/hw/card_writes_test.cpp
    unit/hw/charge_end_test.cpp
    unit/hw/desktop_input_test.cpp
    unit/hw/device_layout_test.cpp
    unit/hw/device_profile_test.cpp
    unit/hw/drive_codes_test.cpp
    unit/hw/ds1307_test.cpp
    ${PROJECT_SOURCE_DIR}/hw/parts/ds1307.cpp
    unit/hw/eegoreada4_busy_test.cpp
    unit/hw/gslx680_test.cpp
    ${PROJECT_SOURCE_DIR}/hw/eegoreada4/gslx680.cpp
    unit/hw/flash_mapping_test.cpp
    unit/hw/folder_storage_test.cpp
    unit/hw/frame_clock_test.cpp
    unit/hw/late_tasks_test.cpp
    unit/hw/level_frames_test.cpp
    unit/hw/level_panel_test.cpp
    unit/hw/light_mix_test.cpp
    unit/hw/light_sleep_gate_test.cpp
    unit/hw/lm3630a_test.cpp
    unit/hw/metalio4plus_panel_lines_test.cpp
    ${PROJECT_SOURCE_DIR}/hw/eegoreada4/lm3630a.cpp
    unit/hw/panel_ghosts_test.cpp
    unit/hw/panel_view_test.cpp
    unit/hw/pcf8563_test.cpp
    ${PROJECT_SOURCE_DIR}/hw/parts/pcf8563.cpp
    ${PROJECT_SOURCE_DIR}/hw/parts/register_clock.cpp
    unit/hw/plane_panel_test.cpp
    unit/hw/scripted_input_test.cpp
    unit/hw/sim_display_test.cpp
    unit/hw/sim_wall_clock_test.cpp
    unit/hw/t5_detection_test.cpp
    unit/hw/t5_expander_start_test.cpp
    unit/hw/touch_contact_test.cpp
    unit/hw/touch_turns_test.cpp
    unit/hw/tps65185_test.cpp
    ${PROJECT_SOURCE_DIR}/hw/parts/tps65185.cpp
    unit/hw/usb_supply_test.cpp
    unit/hw/vcom_readings_test.cpp
    unit/hw/window_input_test.cpp
  LIBS bn_hw)

# The panel drivers that switch a panel's high voltages, the power ports and
# front lights of the boards that sleep lightly, and the Eegoread A4's input,
# each compiled as the firmware compiles it, over stand-ins for the parts of
# ESP-IDF that it calls (support/panel_idf/idf_model.h). They are
# a program of their own because the stand-ins define functions that the
# desktop port defines as well. No firmware is built with MSVC, so these
# drivers are not either.
if(NOT MSVC)
  bn_add_unit_test(panel_tests
    SOURCES
      support/panel_idf/idf_model.cpp
      unit/hw/bq27220_test.cpp
      unit/hw/eegoreada4_display_test.cpp
      unit/hw/eegoreada4_power_test.cpp
      unit/hw/metalio4_power_test.cpp
      unit/hw/metalio4plus_power_test.cpp
      unit/hw/metalio4plus_touch_sleep_test.cpp
      unit/hw/panel_power_order_test.cpp
      unit/hw/panel_refresh_test.cpp
      unit/hw/papers3_power_test.cpp
      unit/hw/spi_panel_link_test.cpp
      unit/hw/start_press_test.cpp
      unit/hw/t5_power_test.cpp
      unit/hw/x3_display_test.cpp
      ${PROJECT_SOURCE_DIR}/hw/device.cpp
      ${PROJECT_SOURCE_DIR}/hw/eegoreada4/cw2015.cpp
      ${PROJECT_SOURCE_DIR}/hw/eegoreada4/display.cpp
      ${PROJECT_SOURCE_DIR}/hw/eegoreada4/gslx680.cpp
      ${PROJECT_SOURCE_DIR}/hw/eegoreada4/input.cpp
      ${PROJECT_SOURCE_DIR}/hw/eegoreada4/light.cpp
      ${PROJECT_SOURCE_DIR}/hw/eegoreada4/lm3630a.cpp
      ${PROJECT_SOURCE_DIR}/hw/eegoreada4/power.cpp
      ${PROJECT_SOURCE_DIR}/hw/eegoreada4/touch.cpp
      ${PROJECT_SOURCE_DIR}/hw/esp32/light_pwm.cpp
      ${PROJECT_SOURCE_DIR}/hw/esp32/light_sleep.cpp
      ${PROJECT_SOURCE_DIR}/hw/esp32/polled_input.cpp
      ${PROJECT_SOURCE_DIR}/hw/esp32/say_line.cpp
      ${PROJECT_SOURCE_DIR}/hw/esp32/start_press.cpp
      ${PROJECT_SOURCE_DIR}/hw/esp32/usb_wait.cpp
      ${PROJECT_SOURCE_DIR}/hw/metalio4/power.cpp
      ${PROJECT_SOURCE_DIR}/hw/metalio4plus/light.cpp
      ${PROJECT_SOURCE_DIR}/hw/metalio4plus/panel.cpp
      ${PROJECT_SOURCE_DIR}/hw/metalio4plus/power.cpp
      ${PROJECT_SOURCE_DIR}/hw/metalio4plus/touch_sleep.cpp
      ${PROJECT_SOURCE_DIR}/hw/panel/drive_codes.cpp
      ${PROJECT_SOURCE_DIR}/hw/panel/frame_clock.cpp
      ${PROJECT_SOURCE_DIR}/hw/panel/level_frames.cpp
      ${PROJECT_SOURCE_DIR}/hw/panel/level_panel.cpp
      ${PROJECT_SOURCE_DIR}/hw/panel/touch_turns.cpp
      ${PROJECT_SOURCE_DIR}/hw/papers3/board.cpp
      ${PROJECT_SOURCE_DIR}/hw/papers3/panel.cpp
      ${PROJECT_SOURCE_DIR}/hw/papers3/power.cpp
      ${PROJECT_SOURCE_DIR}/hw/parts/bq27220.cpp
      ${PROJECT_SOURCE_DIR}/hw/parts/spi_panel_link.cpp
      ${PROJECT_SOURCE_DIR}/hw/parts/tca9555.cpp
      ${PROJECT_SOURCE_DIR}/hw/parts/tps65185.cpp
      ${PROJECT_SOURCE_DIR}/hw/parts/uc82xx.cpp
      ${PROJECT_SOURCE_DIR}/hw/s3panel/panel_bus.cpp
      ${PROJECT_SOURCE_DIR}/hw/s3panel/panel_controller.cpp
      ${PROJECT_SOURCE_DIR}/hw/t5/first_light.cpp
      ${PROJECT_SOURCE_DIR}/hw/t5/light.cpp
      ${PROJECT_SOURCE_DIR}/hw/t5/panel_controller.cpp
      ${PROJECT_SOURCE_DIR}/hw/t5/panel_power.cpp
      ${PROJECT_SOURCE_DIR}/hw/t5/power.cpp
      ${PROJECT_SOURCE_DIR}/hw/x3/display.cpp
      ${PROJECT_SOURCE_DIR}/hw/x3/power.cpp
    LIBS bn_core)
  target_include_directories(panel_tests PRIVATE ${PROJECT_SOURCE_DIR}/hw ${PROJECT_SOURCE_DIR}/hw/include)
  target_include_directories(panel_tests SYSTEM PRIVATE support/panel_idf)
  # A board looks for its parts once, and the tests are in one board after
  # another, so most of them stand in for kPaperS3Board
  # (unit/hw/panel_power_order_test.cpp).
  set_source_files_properties(${PROJECT_SOURCE_DIR}/hw/papers3/board.cpp PROPERTIES
    COMPILE_DEFINITIONS kPaperS3Board=kBuiltPaperS3Board)
endif()

# The inputs of the T5, the PaperS3 and the Metalio E-Ink 4 Plus, that last
# board's power port, and how the Metalio E-Ink 4 finds its board and sets its
# expander as it starts, each compiled as the firmware compiles it, over
# stand-ins for the parts of ESP-IDF that it calls and a model of the board
# (support/port_idf/port_model.h). They are a program of their own because the
# stand-ins define functions that the desktop port defines as well. No
# firmware is built with MSVC, so these are not either.
if(NOT MSVC)
  bn_add_unit_test(port_tests
    SOURCES
      support/port_idf/port_model.cpp
      unit/hw/metalio4_start_test.cpp
      unit/hw/metalio4plus_sleep_test.cpp
      unit/hw/say_line_test.cpp
      unit/hw/serial_number_test.cpp
      unit/hw/touch_search_test.cpp
      ${PROJECT_SOURCE_DIR}/hw/device.cpp
      ${PROJECT_SOURCE_DIR}/hw/esp32/bare_i2c_pins.cpp
      ${PROJECT_SOURCE_DIR}/hw/esp32/bring_up.cpp
      ${PROJECT_SOURCE_DIR}/hw/esp32/polled_input.cpp
      ${PROJECT_SOURCE_DIR}/hw/esp32/say_line.cpp
      ${PROJECT_SOURCE_DIR}/hw/esp32/serial_number.cpp
      ${PROJECT_SOURCE_DIR}/hw/metalio4/board.cpp
      ${PROJECT_SOURCE_DIR}/hw/metalio4plus/input.cpp
      ${PROJECT_SOURCE_DIR}/hw/metalio4plus/power.cpp
      ${PROJECT_SOURCE_DIR}/hw/panel/touch_turns.cpp
      ${PROJECT_SOURCE_DIR}/hw/papers3/input.cpp
      ${PROJECT_SOURCE_DIR}/hw/parts/bare_i2c.cpp
      ${PROJECT_SOURCE_DIR}/hw/parts/bq27220.cpp
      ${PROJECT_SOURCE_DIR}/hw/parts/gt911.cpp
      ${PROJECT_SOURCE_DIR}/hw/parts/point_touch.cpp
      ${PROJECT_SOURCE_DIR}/hw/parts/tca9555.cpp
      ${PROJECT_SOURCE_DIR}/hw/t5/input.cpp
    LIBS bn_core)
  target_include_directories(port_tests PRIVATE ${PROJECT_SOURCE_DIR}/hw ${PROJECT_SOURCE_DIR}/hw/include)
  target_include_directories(port_tests SYSTEM PRIVATE support/port_idf)
  # Each board's input defines the one SystemInput() of its firmware.
  foreach(board IN ITEMS Metalio4Plus PaperS3 T5)
    string(TOLOWER ${board} folder)
    set_source_files_properties(${PROJECT_SOURCE_DIR}/hw/${folder}/input.cpp PROPERTIES
      COMPILE_DEFINITIONS SystemInput=${board}SystemInput)
  endforeach()
endif()

# The tests that start threads, each a test of something two tasks share.
# Every build runs them; the threads preset builds and runs them alone,
# with ThreadSanitizer watching (docs/checks.md).
bn_add_unit_test(thread_tests
  SOURCES
    unit/checks/timed_input_threads_test.cpp
    ${PROJECT_SOURCE_DIR}/checks/src/timed_input.cpp
    support/thread_sanitizer_options.cpp
    unit/core/handoff_test.cpp
    unit/core/job_worker_test.cpp
    unit/core/metrics_threads_test.cpp
    unit/core/trace_threads_test.cpp
    unit/epub/xml_jobs_test.cpp
    unit/hw/busy_watch_test.cpp
    unit/hw/light_level_test.cpp
    unit/hw/motor_pulse_test.cpp
    unit/hw/power_on_hold_test.cpp
    unit/hw/task_numbers_test.cpp
    unit/hw/touch_gate_test.cpp
  LIBS bn_hw bn_draw bn_epub ZLIB::ZLIB
  LABELS threads)
# The checks' scripted input, without the rest of the checks: the threads
# preset then builds neither them nor the reader.
target_include_directories(thread_tests PRIVATE ${PROJECT_SOURCE_DIR}/checks/include ${PROJECT_SOURCE_DIR}/hw)
target_include_directories(hw_tests PRIVATE ${PROJECT_SOURCE_DIR}/hw)
# The SSD1677's driver calls ESP-IDF. Its test compiles it with stand-ins for
# ESP-IDF's headers, against a simulated controller. No firmware is built with
# MSVC, so the driver need not compile with it.
if(NOT MSVC)
  target_sources(hw_tests PRIVATE
    unit/hw/ssd1677_test.cpp
    ${PROJECT_SOURCE_DIR}/hw/parts/spi_panel_link.cpp
    ${PROJECT_SOURCE_DIR}/hw/parts/ssd1677.cpp)
  target_include_directories(hw_tests SYSTEM PRIVATE support/esp_idf)
endif()

bn_add_unit_test(ui_tests
  SOURCES
    unit/ui/actions_test.cpp
    unit/ui/control_menu_test.cpp
    unit/ui/control_session_test.cpp
    unit/ui/controls_test.cpp
    unit/ui/desk_test.cpp
    unit/ui/glyph_panel_test.cpp
    unit/ui/menu_test.cpp
    unit/ui/menu_drawer_test.cpp
    unit/ui/menu_session_test.cpp
    unit/ui/page_parts_test.cpp
    unit/ui/panel_cycle_test.cpp
    unit/ui/prose_lines_test.cpp
    unit/ui/screen_input_test.cpp
    unit/ui/screen_text_test.cpp
  LIBS bn_ui bn_hw)
# The tests show what they draw through the hardware layer's panel of two
# planes (hw::PlanePanel), over the fake controller, and break words with the
# built-in hyphenation table.
target_link_libraries(ui_tests PRIVATE bn_hyph_en_us)

# Keep the failure local to one viewer and out of firmware builds.
target_compile_definitions(bn_books PUBLIC BN_TEST_PAGE_RESTORE)
# The tests of the six parts of the application: books, settings, library,
# reader, trials, and app.
bn_add_unit_test(reader_tests
  SOURCES
    unit/reader/about_test.cpp
    unit/app/default_services_test.cpp
    unit/reader/app_test.cpp
    unit/reader/battery_level_test.cpp
    unit/reader/book_epub_test.cpp
    unit/reader/book_importer_test.cpp
    unit/reader/workspace_test.cpp
    unit/reader/book_menu_test.cpp
    unit/reader/book_notes_test.cpp
    unit/reader/book_page_test.cpp
    unit/reader/book_progress_test.cpp
    unit/reader/book_shelf_test.cpp
    unit/reader/book_tour_test.cpp
    unit/reader/tour_cache_test.cpp
    unit/reader/book_viewer_body_class_test.cpp
    unit/reader/book_viewer_contents_test.cpp
    unit/reader/book_viewer_draw_ahead_test.cpp
    unit/reader/book_viewer_end_test.cpp
    unit/reader/book_viewer_failures_test.cpp
    unit/reader/book_viewer_footnotes_test.cpp
    unit/reader/book_viewer_import_ahead_test.cpp
    unit/reader/book_viewer_import_test.cpp
    unit/reader/book_viewer_page_chrome_test.cpp
    unit/reader/book_viewer_page_numbers_test.cpp
    unit/reader/book_viewer_pictures_test.cpp
    unit/reader/book_viewer_places_test.cpp
    unit/reader/book_viewer_presses_test.cpp
    unit/reader/book_viewer_settings_test.cpp
    unit/reader/book_viewer_sleep_test.cpp
    unit/reader/book_viewer_test.cpp
    unit/reader/book_viewer_text_test.cpp
    unit/reader/card_paths_test.cpp
    unit/reader/chapter_titles_test.cpp
    unit/reader/controls_viewer_test.cpp
    unit/reader/device_menu_test.cpp
    unit/reader/displayed_page_test.cpp
    unit/reader/drawing_viewer_test.cpp
    unit/reader/empty_battery_test.cpp
    unit/reader/footnote_stack_test.cpp
    unit/reader/gray_rows_test.cpp
    unit/reader/import_ahead_chooser_test.cpp
    unit/reader/library_cover_test.cpp
    unit/reader/library_covers_test.cpp
    unit/reader/library_index_test.cpp
    unit/reader/license_page_test.cpp
    unit/reader/license_texts_test.cpp
    unit/reader/library_screen_test.cpp
    unit/reader/menu_contents_test.cpp
    unit/reader/title_reader_test.cpp
    unit/reader/page_chrome_test.cpp
    unit/reader/page_count_test.cpp
    unit/reader/page_index_test.cpp
    unit/reader/page_drawer_test.cpp
    unit/reader/page_finder_test.cpp
    unit/reader/page_history_test.cpp
    unit/reader/page_pictures_test.cpp
    unit/reader/page_route_test.cpp
    unit/reader/pagination_key_test.cpp
    unit/reader/panel_recovery_test.cpp
    unit/reader/pattern_viewer_test.cpp
    unit/reader/reading_order_test.cpp
    unit/reader/reading_stats_test.cpp
    unit/reader/screen_switcher_test.cpp
    unit/reader/settings_file_test.cpp
    unit/reader/settings_screen_test.cpp
    unit/reader/settings_session_test.cpp
    unit/reader/shelf_importer_test.cpp
    unit/reader/sleep_drawer_test.cpp
    unit/reader/text_choices_test.cpp
  LIBS bn_app bn_hw)
# about_test.cpp compares the About list with THIRD_PARTY.md.
set_source_files_properties(unit/reader/about_test.cpp PROPERTIES
  COMPILE_DEFINITIONS "BN_TEST_THIRD_PARTY=\"${PROJECT_SOURCE_DIR}/THIRD_PARTY.md\"")
# license_texts_test.cpp compares the texts compiled in with the kept files.
set_source_files_properties(unit/reader/license_texts_test.cpp PROPERTIES
  COMPILE_DEFINITIONS "BN_TEST_LICENSE_TEXTS=\"${PROJECT_SOURCE_DIR}/third_party/licenses/about\"")
# The screens' tests show what they draw through the hardware layer's panel
# of two planes (hw::PlanePanel), over the fake controller; bn_app does
# not link the hardware layer, so the tests link it themselves. The test of
# the services that the entry points pass the application includes the
# header that the entry points share (app/include), and needs the hardware
# layer too. The tests also use draw, epub and layout directly, all of which
# bn_app passes on: the pattern viewer's tests compare what reaches the
# panel with the picture from draw, and the book viewer's tests use epub's
# writers of a bundle and of a chapter's segment. The tests that make a ZIP
# file or a PNG, and the settings file's tests, use zlib. The tests of a
# screen's text break words with the built-in hyphenation table.
target_include_directories(reader_tests PRIVATE ${PROJECT_SOURCE_DIR}/app/include)

target_link_libraries(reader_tests PRIVATE ZLIB::ZLIB bn_hyph_en_us)

bn_add_unit_test(checks_tests
  SOURCES
    unit/checks/book_check_test.cpp
    unit/checks/book_walk_test.cpp
    unit/checks/import_check_test.cpp
    unit/checks/layout_check_test.cpp
    unit/checks/pages_check_test.cpp
    unit/checks/power_check_test.cpp
    unit/checks/setup_test.cpp
    unit/checks/storage_check_test.cpp
    unit/checks/timed_input_test.cpp
  LIBS bn_checks bn_hw)
# The tests of the checks' setup run each check in the application, over the
# fixture that the application's own tests use (support/app_fixture.h),
# whose panel is the hardware layer's. The tests also use epub, layout and
# the built-in hyphenation tables directly, all of which bn_checks passes
# on: the book check's tests use epub's ZIP reader, the layout check's tests
# lay out the text a second time with layout's paragraph setter, and the
# pages check's tests pass it tables in the form of the built-in tables. The
# book check's tests make their ZIP files with zlib.
target_link_libraries(checks_tests PRIVATE ZLIB::ZLIB)

bn_add_unit_test(tools_tests
  SOURCES
    unit/tools/hyphen_tool_test.cpp
    unit/tools/one_file_test.cpp
    unit/tools/trace_tool_test.cpp
  LIBS bn_hyphen_tool bn_trace_tool bn_host_files)
# The tests include the tools' shared headers as "support/<file>.h".
target_include_directories(tools_tests PRIVATE ${PROJECT_SOURCE_DIR}/tools)
# In a build that has the font builder (BN_FONT_TOOL), the tests try it on a
# real font: Courier Prime, which the build downloads for the tests and
# nothing else. They also try a fallback that draws from two files, Courier
# Prime and Noto Sans, one of the three Noto files that a build with tests
# downloads (third_party/fonts).
if(BN_FONT_TOOL)
  add_subdirectory(${PROJECT_SOURCE_DIR}/third_party/courier-prime ${CMAKE_BINARY_DIR}/third_party/courier-prime)
  target_sources(tools_tests PRIVATE unit/tools/font_kerning_test.cpp unit/tools/font_ligatures_test.cpp
                                     unit/tools/font_small_capitals_test.cpp unit/tools/font_size_metrics_test.cpp
                                     unit/tools/font_resident_face_test.cpp unit/tools/font_stems_test.cpp
                                     unit/tools/font_tool_test.cpp)
  # The tests check with zlib what bn-font compresses pictures to, and load
  # glyphs with FreeType to compare the stem alignment with a second one.
  target_link_libraries(tools_tests PRIVATE bn_font_tool freetype ZLIB::ZLIB)
  target_compile_definitions(tools_tests PRIVATE "BN_COURIER_PRIME_DIR=\"${BN_COURIER_PRIME_DIR}\"")
  add_dependencies(tools_tests bn_font_files_tests bn-paragraph-sample)
  add_executable(bn-reader-book reader_book.cpp)
  target_include_directories(bn-reader-book PRIVATE support)
  target_link_libraries(bn-reader-book PRIVATE bn_options ZLIB::ZLIB)
  set(bn_reader_book "${CMAKE_BINARY_DIR}/reader.epub")
  add_custom_command(OUTPUT "${bn_reader_book}"
    COMMAND bn-reader-book "${bn_reader_book}"
    DEPENDS bn-reader-book VERBATIM)
  set(bn_runtime_book "${CMAKE_BINARY_DIR}/runtime.epub")
  add_custom_command(OUTPUT "${bn_runtime_book}"
    COMMAND bn-reader-book "${bn_runtime_book}" --prose
    DEPENDS bn-reader-book VERBATIM)
  set(bn_mixed_book "${CMAKE_BINARY_DIR}/mixed.epub")
  set(bn_control_book "${CMAKE_BINARY_DIR}/mixed-control.epub")
  add_custom_command(OUTPUT "${bn_mixed_book}" "${bn_control_book}"
    COMMAND bn-reader-book "${bn_mixed_book}" --mixed
    COMMAND bn-reader-book "${bn_control_book}" --control
    DEPENDS bn-reader-book VERBATIM)
  set(bn_sizes_book "${CMAKE_BINARY_DIR}/sizes.epub")
  set(bn_range_book "${CMAKE_BINARY_DIR}/range.epub")
  set(bn_handles_book "${CMAKE_BINARY_DIR}/handles.epub")
  set(bn_pictures_book "${CMAKE_BINARY_DIR}/pictures.epub")
  set(bn_scaled_book "${CMAKE_BINARY_DIR}/scaled.epub")
  set(bn_symbols_book "${CMAKE_BINARY_DIR}/symbols.epub")
  set(bn_edges_book "${CMAKE_BINARY_DIR}/edges.epub")
  set(bn_styles_book "${CMAKE_BINARY_DIR}/styles.epub")
  set(bn_runs_book "${CMAKE_BINARY_DIR}/runs.epub")
  set(bn_menu_book "${CMAKE_BINARY_DIR}/menu.epub")
  add_custom_command(OUTPUT "${bn_handles_book}" "${bn_pictures_book}" "${bn_scaled_book}" "${bn_runs_book}" "${bn_styles_book}" "${bn_symbols_book}" "${bn_edges_book}" "${bn_sizes_book}" "${bn_range_book}" "${bn_menu_book}"
    COMMAND bn-reader-book "${bn_handles_book}" --handles
    COMMAND bn-reader-book "${bn_pictures_book}" --pictures
    COMMAND bn-reader-book "${bn_scaled_book}" --scaled
    COMMAND bn-reader-book "${bn_edges_book}" --edges
    COMMAND bn-reader-book "${bn_symbols_book}" --symbols
    COMMAND bn-reader-book "${bn_styles_book}" --styles
    COMMAND bn-reader-book "${bn_runs_book}" --runs
    COMMAND bn-reader-book "${bn_sizes_book}" --sizes
    COMMAND bn-reader-book "${bn_menu_book}" --menu
    COMMAND bn-reader-book "${bn_range_book}" --range
    DEPENDS bn-reader-book VERBATIM)
  add_custom_target(reader-book DEPENDS "${bn_reader_book}" "${bn_runtime_book}" "${bn_mixed_book}" "${bn_control_book}"
    "${bn_sizes_book}" "${bn_range_book}" "${bn_menu_book}" "${bn_runs_book}" "${bn_styles_book}" "${bn_symbols_book}" "${bn_edges_book}" "${bn_scaled_book}" "${bn_pictures_book}" "${bn_handles_book}")
  # Use the same builder as fonts with only a few installed letters.
  set(bn_test_pack "${CMAKE_BINARY_DIR}/builtin-test.bin")
  set(bn_test_preset "${CMAKE_CURRENT_SOURCE_DIR}/builtin.preset")
  set(bn_test_files "${BN_FONTS_DIR}/noto/NotoSerif-Regular.ttf" "${BN_FONTS_DIR}/noto/NotoSans-Regular.ttf"
                    "${BN_FONTS_DIR}/noto/NotoSansMono-Regular.ttf" "${BN_FONTS_DIR}/noto/NotoSansMono-Bold.ttf")
  set(bn_test_symbols "${BN_FONTS_DIR}/noto/NotoSansMath-Regular.ttf" "${BN_FONTS_DIR}/noto/NotoSansSymbols-Regular.ttf"
                      "${BN_FONTS_DIR}/noto/NotoSansSymbols2-Regular.ttf"
                      "${BN_FONTS_DIR}/noto/NotoSansHebrew-Regular.ttf" "${BN_FONTS_DIR}/noto/NotoNaskhArabic-Regular.ttf")
  set(bn_test_styles)
  foreach(family IN ITEMS Serif Sans)
    foreach(style IN ITEMS Bold Italic BoldItalic)
      list(APPEND bn_test_styles "${BN_FONTS_DIR}/noto/Noto${family}-${style}.ttf")
    endforeach()
  endforeach()
  add_custom_command(OUTPUT "${bn_test_pack}"
    BYPRODUCTS "${CMAKE_BINARY_DIR}/builtin-test.bnfn"
    COMMAND bn-font build "${bn_test_preset}" --fonts "${BN_FONTS_DIR}" --out "${CMAKE_BINARY_DIR}/builtin-test.bnfn"
    COMMAND bn-builtin-pack "${CMAKE_BINARY_DIR}/builtin-test.bnfn" "${BN_FONTS_DIR}/noto" "${bn_test_pack}"
    DEPENDS bn-font bn-builtin-pack "${bn_test_preset}" ${bn_test_files} ${bn_test_styles} ${bn_test_symbols} ${BN_FONT_FILES_noto} "${BN_FONTS_DIR}/barlow/Barlow-Regular.ttf"
    VERBATIM)
  set(bn_scaled_image "${CMAKE_BINARY_DIR}/scaled-control.bnfn")
  add_custom_command(OUTPUT "${bn_scaled_image}"
    COMMAND bn-font build "${CMAKE_CURRENT_SOURCE_DIR}/scaled.preset" --fonts "${BN_FONTS_DIR}" --out "${bn_scaled_image}"
    DEPENDS bn-font "${CMAKE_CURRENT_SOURCE_DIR}/scaled.preset" ${bn_test_files} "${BN_FONTS_DIR}/barlow/Barlow-Regular.ttf"
    VERBATIM)
  set(bn_edges_image "${CMAKE_BINARY_DIR}/edges.bnfn")
  set(bn_edges_presets "${CMAKE_CURRENT_SOURCE_DIR}/edges.preset"
    "${PROJECT_SOURCE_DIR}/tools/font/presets/noto.preset" "${PROJECT_SOURCE_DIR}/tools/font/presets/mono-noto.preset")
  add_custom_command(OUTPUT "${bn_edges_image}"
    COMMAND bn-font build ${bn_edges_presets} --fonts "${BN_FONTS_DIR}" --out "${bn_edges_image}"
    DEPENDS bn-font ${bn_edges_presets} ${bn_test_files} ${bn_test_styles}
      "${BN_FONTS_DIR}/noto/NotoSansMono-Bold.ttf" "${BN_FONTS_DIR}/barlow/Barlow-Regular.ttf"
    VERBATIM)
  add_custom_target(test-font-pack DEPENDS "${bn_edges_image}" "${bn_test_pack}" "${bn_scaled_image}")
  # Exercise the real viewer with the runtime font tools only in this test.
  bn_add_unit_test(font_reader_tests
    SOURCES unit/tools/font_reader_test.cpp unit/tools/builtin_face_test.cpp
    LIBS bn_app bn_hw bn_font_tool bn_font_trials freetype ZLIB::ZLIB bn_hyph_en_us)
  target_compile_definitions(font_reader_tests PRIVATE "BN_TEST_NOTO_DIR=\"${BN_FONTS_DIR}/noto\"")
  target_compile_definitions(font_reader_tests PRIVATE "BN_TEST_READER_PLAN=\"${CMAKE_BINARY_DIR}/serif.plan\"")
  target_compile_definitions(font_reader_tests PRIVATE "BN_TEST_BODY_SEED=\"${CMAKE_BINARY_DIR}/body.seed\"")
  target_compile_definitions(font_reader_tests PRIVATE "BN_TEST_READER_SEED=\"${CMAKE_BINARY_DIR}/serif.seed\"")
  target_compile_definitions(font_reader_tests PRIVATE "BN_TEST_READER_BOOK=\"${bn_reader_book}\"")
  target_compile_definitions(font_reader_tests PRIVATE "BN_TEST_RUNTIME_BOOK=\"${bn_runtime_book}\"")
  target_compile_definitions(font_reader_tests PRIVATE "BN_TEST_MIXED_BOOK=\"${bn_mixed_book}\""
    "BN_TEST_CONTROL_BOOK=\"${bn_control_book}\"")
  target_compile_definitions(font_reader_tests PRIVATE "BN_TEST_SIZES_BOOK=\"${bn_sizes_book}\"")
  target_compile_definitions(font_reader_tests PRIVATE "BN_TEST_RANGE_BOOK=\"${bn_range_book}\"")
  target_compile_definitions(font_reader_tests PRIVATE "BN_TEST_SCALED_BOOK=\"${bn_scaled_book}\""
    "BN_TEST_HANDLES_BOOK=\"${bn_handles_book}\""
    "BN_TEST_PICTURES_BOOK=\"${bn_pictures_book}\""
    "BN_TEST_SCALED_IMAGE=\"${bn_scaled_image}\"")
  target_compile_definitions(font_reader_tests PRIVATE "BN_TEST_SYMBOLS_BOOK=\"${bn_symbols_book}\"" "BN_TEST_EDGES_BOOK=\"${bn_edges_book}\""
    "BN_TEST_EDGES_IMAGE=\"${bn_edges_image}\"")
  target_compile_definitions(font_reader_tests PRIVATE "BN_TEST_STYLES_BOOK=\"${bn_styles_book}\"")
  target_compile_definitions(font_reader_tests PRIVATE "BN_TEST_RUNS_BOOK=\"${bn_runs_book}\"")
  target_compile_definitions(font_reader_tests PRIVATE "BN_TEST_MENU_BOOK=\"${bn_menu_book}\"")
  target_compile_definitions(font_reader_tests PRIVATE "BN_TEST_PACK=\"${bn_test_pack}\"")
  target_compile_definitions(font_reader_tests PRIVATE "BN_RUNTIME_PACK=\"${CMAKE_BINARY_DIR}/builtin/fonts.bin\"")
  target_compile_definitions(font_reader_tests PRIVATE "BN_RUNTIME_UPDATE=\"${CMAKE_BINARY_DIR}/builtin/fonts-update.bin\"")
  if(BN_SHAPING_CHECK)
    target_compile_definitions(font_reader_tests PRIVATE
      "BN_TEST_ARABIC=\"${CMAKE_BINARY_DIR}/arabic.bin\""
      "BN_TEST_INDIC=\"${CMAKE_BINARY_DIR}/indic.bin\""
      "BN_TEST_HEBREW_BOOK=\"${BN_ROOT}/corpus/idpf-epub3-samples/israelsailing.epub\""
      "BN_TEST_EMBEDDED_FACE=\"${CMAKE_BINARY_DIR}/hebrew.bin\"")
  endif()
  add_dependencies(font_reader_tests reader-plan reader-book test-font-pack builtin-fonts)
  foreach(image IN ITEMS fonts.bin fonts-update.bin installed.bnfn)
    add_test(NAME e2e.RuntimeImage.${image} COMMAND ${CMAKE_COMMAND}
      "-DIMAGE=${CMAKE_BINARY_DIR}/builtin/${image}" "-DOUT=${CMAKE_CURRENT_BINARY_DIR}/check-${image}"
      -DPARTITION_BYTES=0xe00000 -DREQUIRE_BUILTINS=ON -P "${PROJECT_SOURCE_DIR}/app/firmware/fonts_image.cmake")
  endforeach()
  set_tests_properties(e2e.RuntimeImage.installed.bnfn PROPERTIES WILL_FAIL TRUE)
  # Comparing with the desktop raster faces also requires raster-fonts at run time.
  if(BN_FONTS STREQUAL "noto" AND BN_FONTS_MONO STREQUAL "courier-prime")
    add_executable(bn-reader-coverage reader_coverage.cpp reader_eligibility.cpp)
    target_include_directories(bn-reader-coverage PRIVATE support)
    target_link_libraries(bn-reader-coverage PRIVATE bn_app bn_hw bn_font_tool freetype ZLIB::ZLIB
                          bn_hyph_en_us bn_core_runtime bn_options GTest::gtest_main)
    target_compile_definitions(bn-reader-coverage PRIVATE
      "BN_TEST_CORPUS=\"${PROJECT_SOURCE_DIR}/corpus\""
      "BN_TEST_BUILD=\"${CMAKE_BINARY_DIR}\""
      "BN_TEST_NOTO_DIR=\"${BN_FONTS_DIR}/noto\"")
    if(BN_SHAPING_CHECK)
      target_compile_definitions(bn-reader-coverage PRIVATE BN_TEST_BOOK_FONTS=1)
    endif()
    add_dependencies(bn-reader-coverage reader-plan builtin-fonts)
    # Exercise the production pack on both memory budgets, without the
    # cost of thousands of page turns in every sanitizer configuration.
    if(CMAKE_BUILD_TYPE MATCHES "^(Release|RelWithDebInfo)$")
      add_test(NAME RuntimeCoverage.TurnsAndResumesWithFileFaces
        COMMAND bn-reader-coverage --gtest_filter=RuntimeCoverage.TurnsAndResumesWithFileFaces)
      set_tests_properties(RuntimeCoverage.TurnsAndResumesWithFileFaces PROPERTIES TIMEOUT 300)
    endif()
  endif()
  # Compare the three X4 preparation paths before embedding their results.
  add_test(NAME e2e.FontParagraph
    COMMAND bn-paragraph-sample "${BN_FONTS_DIR}/noto/NotoSans-Regular.ttf" "${CMAKE_CURRENT_BINARY_DIR}/paragraph.bin")
  set_tests_properties(e2e.FontParagraph PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")
  target_compile_definitions(tools_tests PRIVATE "BN_TEST_NOTO_DIR=\"${BN_FONTS_DIR}/noto\"")
  # The tests also read the repository's own presets, each with either
  # monospace face.
  target_compile_definitions(tools_tests PRIVATE
    "BN_FONT_PRESETS_DIR=\"${PROJECT_SOURCE_DIR}/tools/font/presets\"")
endif()

# The whole diagnostic path on the desktop: application -> capture file ->
# bn-trace -> timeline.
add_test(
  NAME e2e.TraceRoundTrip
  COMMAND ${CMAKE_COMMAND}
    -DAPP=$<TARGET_FILE:biblionaut-desktop>
    -DTOOL=$<TARGET_FILE:bn-trace>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/e2e/trace_roundtrip.cmake)

# The application, the simulated panel and the scripted buttons together,
# through a switch-off of the panel's drive voltages.
add_test(
  NAME e2e.PanelSwitchOff
  COMMAND ${CMAKE_COMMAND}
    -DAPP=$<TARGET_FILE:biblionaut-desktop>
    -DTOOL=$<TARGET_FILE:bn-trace>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/e2e/panel_switch_off.cmake)

# The same on the X3, whose panel copies its planes and does not restore
# them at a switch-off.
add_test(
  NAME e2e.PanelSwitchOffX3
  COMMAND ${CMAKE_COMMAND}
    -DAPP=$<TARGET_FILE:biblionaut-desktop>
    -DTOOL=$<TARGET_FILE:bn-trace>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}
    -DDEVICE=x3
    -P ${CMAKE_CURRENT_SOURCE_DIR}/e2e/panel_switch_off.cmake)

# Check page turns, the swipe menu and a redraw on each touch panel.
function(add_touch_test name device png_size)
  add_test(
    NAME e2e.${name}Touch
    COMMAND ${CMAKE_COMMAND}
      -DAPP=$<TARGET_FILE:biblionaut-desktop>
      -DTOOL=$<TARGET_FILE:bn-trace>
      -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}
      -DDEVICE=${device}
      -DPNG_SIZE=${png_size}
      -P ${CMAKE_CURRENT_SOURCE_DIR}/e2e/panel_touch.cmake)
endfunction()
# Width and height as two big-endian integers in the PNG header.
add_touch_test(T5 t5 000003c00000021c)  # 960 by 540
add_touch_test(A4 a4 0000030000000228)  # 768 by 552
add_touch_test(A4Lite a4lite 0000030000000228)
add_touch_test(Metalio4 metalio4 00000320000001e0)  # 800 by 480

# The Power button on the desktop: the device goes to sleep, and wakes into
# a new run.
add_test(
  NAME e2e.PowerSleep
  COMMAND ${CMAKE_COMMAND}
    -DAPP=$<TARGET_FILE:biblionaut-desktop>
    -DTOOL=$<TARGET_FILE:bn-trace>
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/e2e/power_sleep.cmake)

# The application with its window, on SDL's dummy video driver, against the
# same application without a window: the same scripted presses must put the
# same pictures on the panel. Only a build with a window has this test.
if(BN_DESKTOP_WINDOW)
  add_test(
    NAME e2e.Window
    COMMAND ${CMAKE_COMMAND}
      -DAPP=$<TARGET_FILE:biblionaut-desktop>
      -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}
      -P ${CMAKE_CURRENT_SOURCE_DIR}/e2e/window.cmake)
  set_tests_properties(e2e.Window PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")
endif()

find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND AND TARGET font_reader_tests)
  add_test(NAME e2e.RuntimeImage.Custom
    COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/e2e/reading_fonts.py"
            $<TARGET_FILE:bn-builtin-pack> "${BN_FONTS_DIR}" "${CMAKE_BINARY_DIR}/builtin" "${CMAKE_COMMAND}")
endif()
# The scripts for the device and the heavy checks, which run on macOS and
# Linux: bn-symbolize runs ESP-IDF's tools, tools/queued makes those checks
# take turns with a computer's processors, tools/device-port finds a device
# where macOS and Linux list devices, and tools/measure-size.py and
# tools/check-firmware-symbols.sh run programs of the firmware's compiler. On
# Windows, developers run all of them in WSL, where they build the firmware
# (docs/building.md).
if(Python3_Interpreter_FOUND AND NOT WIN32)
  # tools/bn-symbolize against a stand-in ELF archive and addr2line.
  add_test(
    NAME e2e.Symbolize
    COMMAND ${CMAKE_COMMAND}
      -DPYTHON=${Python3_EXECUTABLE}
      -DSCRIPT=${PROJECT_SOURCE_DIR}/tools/bn-symbolize
      -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}
      -P ${CMAKE_CURRENT_SOURCE_DIR}/e2e/symbolize.cmake)

  # tools/queued, which makes the heavy checks take turns: the test starts
  # jobs that end when it lets them, and checks that they run one at a time
  # and in the order they arrived, and what happens to the queue when one is
  # killed.
  add_test(
    NAME e2e.Queued
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/queued.py
      ${PROJECT_SOURCE_DIR}/tools/queued ${CMAKE_CURRENT_BINARY_DIR}/queued)

  # What tools/fuzz.py decides before it fuzzes: the groups that the fuzz
  # workflow fuzzes the targets in, which the workflow's own plan step
  # prints, and how many processors a build uses inside a turn of
  # tools/queued. The test gives it stand-ins for cmake, clang and the
  # targets, and builds and fuzzes nothing.
  add_test(
    NAME e2e.FuzzTool
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/fuzz_tool.py
      ${PROJECT_SOURCE_DIR}/tools ${CMAKE_CURRENT_BINARY_DIR}/fuzz_tool)

  # tools/setup-idf.sh, which installs the pinned ESP-IDF, given a repository
  # that the test makes in place of ESP-IDF's: the test downloads nothing.
  # It needs git, which a machine that builds the firmware has.
  find_program(BN_GIT git)
  if(BN_GIT)
    add_test(
      NAME e2e.SetupIdf
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/setup_idf.py
        ${PROJECT_SOURCE_DIR}/tools ${CMAKE_CURRENT_BINARY_DIR}/setup_idf)
  endif()

  # tools/device-port, which finds a device's serial port by its name, and
  # the checks in tools/idf that use it to reject a command, given a registry
  # of devices that the test writes, in macOS's form and Linux's. The test
  # flashes nothing.
  add_test(
    NAME e2e.DevicePort
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/device_port.py
      ${PROJECT_SOURCE_DIR}/tools ${CMAKE_CURRENT_BINARY_DIR}/device_port)

  # tools/measure-size.py, which measures a class or a source file's code
  # with a firmware build's compiler, in a project that the test writes with
  # stand-ins for the compiler, nm and readelf.
  add_test(
    NAME e2e.MeasureSize
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/measure_size.py
      ${PROJECT_SOURCE_DIR}/tools ${CMAKE_CURRENT_BINARY_DIR}/measure_size)

  # tools/check-firmware-tidy.py, which runs clang-tidy on what a firmware
  # build compiles, in a project that the test writes with stand-ins for the
  # compiler and clang-tidy.
  add_test(
    NAME e2e.CheckFirmwareTidy
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/check_firmware_tidy.py
      ${PROJECT_SOURCE_DIR}/tools ${CMAKE_CURRENT_BINARY_DIR}/check_firmware_tidy)

  # tools/check-firmware-symbols.sh, which fails a firmware build whose
  # portable parts call something that can throw, on builds that the test
  # writes, with a stand-in for nm.
  add_test(
    NAME e2e.CheckFirmwareSymbols
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/check_firmware_symbols.py
      ${PROJECT_SOURCE_DIR}/tools ${CMAKE_CURRENT_BINARY_DIR}/check_firmware_symbols)
endif()

if(Python3_Interpreter_FOUND)
  add_test(
    NAME e2e.ClearTourCache
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/clear_tour_cache.py)

  add_test(
    NAME e2e.ClockCheck
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/clock_check.py)

  add_test(
    NAME e2e.X4Responsiveness
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/x4_responsiveness.py)

  # Check workload analysis on synthetic traces. Real book timings are opt-in.
  add_test(
    NAME e2e.ReaderWorkloads
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/reader_workloads.py)

  # tools/check-docs.py, which checks the documents and the comments in
  # headers, on files that the test writes.
  add_test(
    NAME e2e.CheckDocs
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/check_docs.py
      ${PROJECT_SOURCE_DIR}/tools ${CMAKE_CURRENT_BINARY_DIR}/check_docs)

  # cmake/write_version.cmake, which writes the version header, on a Git
  # repository that the test makes.
  if(GIT_FOUND)
    add_test(
      NAME e2e.WriteVersion
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/write_version.py
        ${CMAKE_COMMAND} ${GIT_EXECUTABLE} ${PROJECT_SOURCE_DIR}/cmake/write_version.cmake
        ${CMAKE_CURRENT_BINARY_DIR}/write_version)
  endif()

  add_test(
    NAME e2e.CheckHardware
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/check_hardware.py)

  # tools/check-banned.py, which rejects constructs that the portable parts
  # must not use, on sources the test writes.
  add_test(
    NAME e2e.CheckBanned
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/check_banned.py
      ${PROJECT_SOURCE_DIR}/tools ${CMAKE_CURRENT_BINARY_DIR}/check_banned)

  # tests/fuzz/make_seeds.py, which makes the fuzz targets' seed inputs: the
  # kept ones must be the ones it makes. And tests/fuzz/targets.txt must list
  # every target, with a length that each of its kept inputs fits. CTest lists
  # the test as skipped where this Python's zlib let it compare some of the
  # seeds only by name.
  add_test(
    NAME e2e.FuzzSeeds
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/fuzz_seeds.py
      ${CMAKE_CURRENT_SOURCE_DIR}/fuzz ${PROJECT_SOURCE_DIR}/tools/fuzz.py ${CMAKE_CURRENT_BINARY_DIR}/fuzz_seeds)
  set_tests_properties(e2e.FuzzSeeds PROPERTIES SKIP_RETURN_CODE 77)

  # The fuzz workflow's path filter, which decides which pull requests are
  # fuzzed: it must cover every file that a fuzz target is built from.
  add_test(
    NAME e2e.FuzzFilter
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/fuzz_filter.py ${PROJECT_SOURCE_DIR})

  # tools/check-deps.py, which reports which pinned dependency has a newer
  # release. The test passes it the newest versions instead of letting it
  # query GitHub.
  add_test(
    NAME e2e.CheckDeps
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/check_deps.py
      ${PROJECT_SOURCE_DIR}/tools)

  # tools/stop-conflicting-runs.py, which cancels the runs of pull requests
  # that conflict with main. The test gives it a made-up repository in place
  # of GitHub.
  add_test(
    NAME e2e.StopConflictingRuns
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/stop_conflicting_runs.py
      ${PROJECT_SOURCE_DIR}/tools)

  # tools/check-sdkconfig.py, which stops a firmware build whose ESP-IDF
  # settings differ from its defaults, on files the test writes.
  add_test(
    NAME e2e.CheckSdkconfig
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/check_sdkconfig.py
      ${PROJECT_SOURCE_DIR}/tools ${CMAKE_CURRENT_BINARY_DIR}/check_sdkconfig)

  # tools/check-firmware-size.py, which fails a firmware build that uses more
  # flash or RAM than its limits allow, on builds, size reports and limits
  # that the test writes.
  add_test(
    NAME e2e.CheckFirmwareSize
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/check_firmware_size.py
      ${PROJECT_SOURCE_DIR}/tools ${CMAKE_CURRENT_BINARY_DIR}/check_firmware_size)

  # tools/firmware-notices.py, which writes the notices that go with a
  # firmware from what its build linked, on builds that the test writes, and
  # its table of projects, against THIRD_PARTY.md.
  add_test(
    NAME e2e.FirmwareNotices
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/firmware_notices.py
      ${PROJECT_SOURCE_DIR} ${CMAKE_COMMAND} ${CMAKE_CURRENT_BINARY_DIR}/firmware_notices)

  # tools/battery-model.py, which works out a battery's model from a power
  # check's record, on records that the test writes.
  add_test(
    NAME e2e.BatteryModel
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/battery_model.py
      ${PROJECT_SOURCE_DIR}/tools ${CMAKE_CURRENT_BINARY_DIR}/battery_model)

  # bn-zip, and through it the ZIP reader, against ZIP files made by
  # something else: Python's zipfile module, and the zip command where
  # there is one.
  add_test(
    NAME e2e.ZipTool
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/zip_tool.py
      $<TARGET_FILE:bn-zip> ${CMAKE_CURRENT_BINARY_DIR}/zip_tool)
  set_tests_properties(e2e.ZipTool PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # bn-epub, and through it the package reader, against Python's reading of
  # the same books. Run with isolated Python to check the script finds its
  # helpers, and set a device whose budget the largest book exceeds to check
  # that only a device the test requests reaches bn-epub.
  add_test(
    NAME e2e.EpubTool
    COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/e2e/epub_tool.py
      $<TARGET_FILE:bn-epub> ${CMAKE_CURRENT_BINARY_DIR}/epub_tool)
  set_tests_properties(e2e.EpubTool PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options};BN_DEVICE=x4")

  # bn-xml, and through it the XML parser, against Python's own expat on
  # the same documents, event for event.
  add_test(
    NAME e2e.XmlTool
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/xml_tool.py
      $<TARGET_FILE:bn-xml> ${CMAKE_CURRENT_BINARY_DIR}/xml_tool)
  set_tests_properties(e2e.XmlTool PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # bn-css, and through it the CSS reader, against the test's own second
  # reading of the same style sheets, line for line.
  add_test(
    NAME e2e.CssTool
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/css_tool.py
      $<TARGET_FILE:bn-css> ${CMAKE_CURRENT_BINARY_DIR}/css_tool)
  set_tests_properties(e2e.CssTool PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # bn-css cascade, and through it the table of rules and the cascade,
  # against a second computation of what the rules produce for each element
  # of a document, which keeps the whole document and tries everything.
  add_test(
    NAME e2e.CssCascade
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/css_cascade_tool.py
      $<TARGET_FILE:bn-css> ${CMAKE_CURRENT_BINARY_DIR}/css_cascade_tool)
  set_tests_properties(e2e.CssCascade PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # bn-css cascade --styles, and through it the styles each element of a
  # document resolves to, against a second computation that keeps the
  # document as a tree and has its own list of the styles that HTML assigns
  # to its elements.
  add_test(
    NAME e2e.Styles
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/styles_tool.py
      $<TARGET_FILE:bn-css> ${CMAKE_CURRENT_BINARY_DIR}/styles_tool)
  set_tests_properties(e2e.Styles PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # bn-css cascade --blocks, and through it the code that finds a document's
  # blocks, against a second computation that turns the whole document into
  # one list of places and answers every question from that list.
  add_test(
    NAME e2e.Blocks
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/blocks_tool.py
      $<TARGET_FILE:bn-css> ${CMAKE_CURRENT_BINARY_DIR}/blocks_tool)
  set_tests_properties(e2e.Blocks PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # bn-bundle, and through it the code that makes a book's bundle, against a
  # second reading of the bundle's bytes, compared with a reading of the
  # book by zipfile and ElementTree.
  add_test(
    NAME e2e.BundleTool
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/bundle_tool.py
      $<TARGET_FILE:bn-bundle> ${CMAKE_CURRENT_BINARY_DIR}/bundle_tool)
  set_tests_properties(e2e.BundleTool PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # bn-bundle write-chapter, chapter and find, and through them the segment
  # writer and the segment reader, each against the test's own writer and
  # reader: what one writes, the other reads, for chapters the test makes
  # up.
  add_test(
    NAME e2e.SegmentTool
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/segment_tool.py
      $<TARGET_FILE:bn-bundle> ${CMAKE_CURRENT_BINARY_DIR}/segment_tool)
  set_tests_properties(e2e.SegmentTool PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # bn-bundle import, and through it the chapter importer, against a second
  # computation that keeps the whole document and gathers the contents of
  # each block into one list. The test runs it on a book it makes, of
  # documents written for the test and documents generated at random.
  add_test(
    NAME e2e.ImportTool
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/import_tool.py
      $<TARGET_FILE:bn-bundle> $<TARGET_FILE:bn-css> ${CMAKE_CURRENT_BINARY_DIR}/import_tool)
  set_tests_properties(e2e.ImportTool PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # bn-bundle import, and through it how the importer carries a paragraph
  # longer than a block may be on in the blocks after it. The test reads the
  # bundle with its own reader of the format and checks it against what the
  # rules promise, from the document's own text.
  add_test(
    NAME e2e.CarryTool
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/carry_tool.py
      $<TARGET_FILE:bn-bundle> ${CMAKE_CURRENT_BINARY_DIR}/carry_tool)
  set_tests_properties(e2e.CarryTool PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # bn-pages, and through it a chapter that the segment reader reads and
  # that the paragraph setter and the page chooser lay out in pages: the
  # lines of each block against the test's own copy of the block, and the
  # pages against pages that the test chooses by adding up the lines'
  # heights over the whole chapter.
  add_test(
    NAME e2e.PagesTool
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/pages_tool.py
      $<TARGET_FILE:bn-pages> $<TARGET_FILE:bn-bundle> ${CMAKE_CURRENT_BINARY_DIR}/pages_tool)
  set_tests_properties(e2e.PagesTool PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # bn-css sheets and bn-css document, and through them the code that finds
  # the style sheets a document requests, against a second computation in
  # the test, for books it makes: each document's list, how many things of
  # each kind were left out, and what the rules then produce.
  add_test(
    NAME e2e.SheetsTool
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/sheets_tool.py
      $<TARGET_FILE:bn-css> ${CMAKE_CURRENT_BINARY_DIR}/sheets_tool)
  set_tests_properties(e2e.SheetsTool PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # bn-svg, and through it the code that reads and flattens SVG path data,
  # against a second reading of the same paths that computes their curves in
  # floating point; and the pictures bn-svg fills against a second way of
  # filling the same shapes.
  add_test(
    NAME e2e.SvgTool
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/svg_tool.py
      $<TARGET_FILE:bn-svg> ${CMAKE_CURRENT_BINARY_DIR}/svg_tool)
  set_tests_properties(e2e.SvgTool PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # bn-svg again, drawing whole files: drawings generated at random and
  # written out as SVG, against the picture each should produce, computed
  # from the drawing and not from the file.
  add_test(
    NAME e2e.SvgDraw
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/svg_draw.py
      $<TARGET_FILE:bn-svg> ${CMAKE_CURRENT_BINARY_DIR}/svg_draw)
  set_tests_properties(e2e.SvgDraw PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # bn-png, and through it the PNG reader, against a second reading of the
  # same pictures: the test parses the whole file at once, decompresses its
  # data with Python's zlib, and converts each pixel to gray the simple way.
  add_test(
    NAME e2e.PngTool
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/png_tool.py
      $<TARGET_FILE:bn-png> ${CMAKE_CURRENT_BINARY_DIR}/png_tool)
  set_tests_properties(e2e.PngTool PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # bn-gif, and through it the GIF reader, against a second reading of the
  # same pictures: the test parses the whole file at once, decodes its codes
  # with a table of whole strings, and builds the screen a row at a time. An
  # encoder of the test's own makes the pictures.
  add_test(
    NAME e2e.GifTool
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/gif_tool.py
      $<TARGET_FILE:bn-gif> ${CMAKE_CURRENT_BINARY_DIR}/gif_tool)
  set_tests_properties(e2e.GifTool PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # bn-jpeg, and through it the JPEG reader, against a second reading of the
  # same pictures: the test parses the whole file at once, decodes its codes
  # a symbol at a time, and turns its blocks into pixels in whole numbers at
  # an eighth of the size and in real numbers at the other sizes. An encoder
  # of the test's own makes the pictures.
  add_test(
    NAME e2e.JpegTool
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/jpeg_tool.py
      $<TARGET_FILE:bn-jpeg> ${CMAKE_CURRENT_BINARY_DIR}/jpeg_tool)
  set_tests_properties(e2e.JpegTool PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # bn-hyphen, and through it the hyphenator and the tables it reads,
  # against a second way of breaking the same words: the test keeps the
  # patterns as they were written and looks up every piece of a word among
  # them.
  add_test(
    NAME e2e.HyphenTool
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/hyphen_tool.py
      $<TARGET_FILE:bn-hyphen> ${CMAKE_CURRENT_BINARY_DIR}/hyphen_tool)
  set_tests_properties(e2e.HyphenTool PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # bn-font, and through it the font builder and the code that reads the
  # fonts image, against a second reading of the image it makes of a real
  # font, and of that font's own tables of characters and widths.
  if(BN_FONT_TOOL)
    add_test(
      NAME e2e.FontTool
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/font_tool.py
        $<TARGET_FILE:bn-font> ${BN_COURIER_PRIME_DIR} ${CMAKE_CURRENT_BINARY_DIR}/font_tool
        ${PROJECT_SOURCE_DIR})
    set_tests_properties(e2e.FontTool PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

    # The kerning bn-font reads from a font and writes into an image, against
    # a second reading of the tables of two real fonts that kern, which the
    # build downloads (third_party/fonts, the target bn_font_files_tests).
    add_test(
      NAME e2e.FontKerning
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/font_kerning.py
        $<TARGET_FILE:bn-font> ${BN_FONTS_DIR}/noto ${CMAKE_CURRENT_BINARY_DIR}/font_kerning)
    set_tests_properties(e2e.FontKerning PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

    # The outlines of capitals that bn-font keeps, against a second reading
    # of the outlines of three real fonts; and letters filled from those
    # outlines as the firmware fills one, against FreeType's own drawing of
    # each.
    add_test(
      NAME e2e.FontOutlines
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/font_outlines.py
        $<TARGET_FILE:bn-font> ${BN_COURIER_PRIME_DIR} ${BN_FONTS_DIR}/noto
        ${CMAKE_CURRENT_BINARY_DIR}/font_outlines)
    set_tests_properties(e2e.FontOutlines PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

    # bn-pages --fonts: chapters laid out in the faces of an image made of
    # the same two fonts and Courier Prime, against a second computation of
    # each run's face, of what each block measures, and of the pages.
    add_test(
      NAME e2e.PagesInFaces
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/pages_in_faces.py
        $<TARGET_FILE:bn-pages> $<TARGET_FILE:bn-bundle> $<TARGET_FILE:bn-font> ${BN_FONTS_DIR}/noto
        ${BN_COURIER_PRIME_DIR} $<TARGET_PROPERTY:bn_hyph_en_us,BN_TABLE_FILE>
        ${CMAKE_CURRENT_BINARY_DIR}/pages_in_faces)
    set_tests_properties(e2e.PagesInFaces PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

    # bn-bundle figures and characters: the characters of chapters written
    # into two bundles, and which of them an image of the same fonts lacks,
    # against a second computation from the text and the fonts' own tables.
    add_test(
      NAME e2e.BookCharacters
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/book_characters.py
        $<TARGET_FILE:bn-bundle> $<TARGET_FILE:bn-font> ${BN_FONTS_DIR}/noto ${BN_COURIER_PRIME_DIR}
        ${CMAKE_CURRENT_BINARY_DIR}/book_characters)
    set_tests_properties(e2e.BookCharacters PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

    # A handful of pages of the books in corpus/, and the reader's screens,
    # drawn by bn-pages in images of the same fonts, against the baseline in
    # tests/drawn-pages/: their lines, their glyphs and a checksum of their
    # pixels (docs/drawn-pages.md).
    add_test(
      NAME e2e.DrawnPages
      COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/check-drawn-pages.py
        --pages $<TARGET_FILE:bn-pages> --bundle $<TARGET_FILE:bn-bundle> --font $<TARGET_FILE:bn-font>
        --noto ${BN_FONTS_DIR}/noto --courier ${BN_COURIER_PRIME_DIR}
        --table $<TARGET_PROPERTY:bn_hyph_en_us,BN_TABLE_FILE> --work ${CMAKE_CURRENT_BINARY_DIR}/drawn_pages)
    set_tests_properties(e2e.DrawnPages PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

    # The ligatures bn-font reads from a font, against a second reading of
    # the same two fonts' tables.
    add_test(
      NAME e2e.FontLigatures
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/font_ligatures.py
        $<TARGET_FILE:bn-font> ${BN_FONTS_DIR}/noto ${CMAKE_CURRENT_BINARY_DIR}/font_ligatures)
    set_tests_properties(e2e.FontLigatures PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

    # The small capitals bn-font draws for a to z, against a second reading
    # of the same two fonts' tables, and Courier Prime, which has none.
    add_test(
      NAME e2e.FontSmallCapitals
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/font_small_capitals.py
        $<TARGET_FILE:bn-font> ${BN_COURIER_PRIME_DIR} ${BN_FONTS_DIR}/noto ${CMAKE_CURRENT_BINARY_DIR}/font_small_capitals)
    set_tests_properties(e2e.FontSmallCapitals PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

    # The controls viewer, run by the desktop application with an image of
    # Courier Prime: the buttons of an X4 and the finger of a T5 set its
    # sliders, and its last page shows what they set.
    add_test(
      NAME e2e.ControlsViewer
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/controls_viewer.py
        $<TARGET_FILE:biblionaut-desktop> $<TARGET_FILE:bn-font> $<TARGET_FILE:bn-trace> ${BN_COURIER_PRIME_DIR}
        ${CMAKE_CURRENT_BINARY_DIR}/controls_viewer)
    set_tests_properties(e2e.ControlsViewer PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

    # The book viewer, run by the desktop application with an image of
    # Courier Prime over a bundle bn-bundle makes: its pages against bn-pages'
    # for the same bundle, and the ink on the panel against the ink bn-font
    # renders for each letter of a page's text.
    add_test(
      NAME e2e.BookViewer
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/book_viewer.py
        $<TARGET_FILE:biblionaut-desktop> $<TARGET_FILE:bn-bundle> $<TARGET_FILE:bn-pages> $<TARGET_FILE:bn-font>
        $<TARGET_FILE:bn-trace> ${BN_COURIER_PRIME_DIR} $<TARGET_PROPERTY:bn_hyph_en_us,BN_TABLE_FILE>
        ${CMAKE_CURRENT_BINARY_DIR}/book_viewer)
    set_tests_properties(e2e.BookViewer PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")
  endif()

  # bn-lines, and through it the paragraph setter, against a second reading
  # of the same paragraphs: the test parses each one whole, and finds the
  # cheapest way of ending its lines by trying them all.
  add_test(
    NAME e2e.LinesTool
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/lines_tool.py
      $<TARGET_FILE:bn-lines> $<TARGET_FILE:bn-hyphen> ${CMAKE_CURRENT_BINARY_DIR}/lines_tool)
  set_tests_properties(e2e.LinesTool PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # The layout check, run by the desktop application over a folder that
  # stands in for the card, against bn-lines on the same text and table; and
  # the script that makes the text, against a book whose paragraphs are
  # known.
  add_test(
    NAME e2e.LayoutCheck
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/layout_check.py
      $<TARGET_FILE:biblionaut-desktop> $<TARGET_FILE:bn-trace> $<TARGET_FILE:bn-lines> $<TARGET_FILE:bn-hyphen>
      ${PROJECT_SOURCE_DIR}/tools/layout-text.py $<TARGET_PROPERTY:bn_hyph_en_us,BN_TABLE_FILE>
      ${CMAKE_CURRENT_BINARY_DIR}/layout_check)
  set_tests_properties(e2e.LayoutCheck PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # The pages check, run by the desktop application over bundles the test
  # makes, against bn-pages figures on the same bundles and table.
  add_test(
    NAME e2e.PagesCheck
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/pages_check.py
      $<TARGET_FILE:biblionaut-desktop> $<TARGET_FILE:bn-trace> $<TARGET_FILE:bn-pages> $<TARGET_FILE:bn-bundle>
      $<TARGET_PROPERTY:bn_hyph_en_us,BN_TABLE_FILE> ${CMAKE_CURRENT_BINARY_DIR}/pages_check)
  set_tests_properties(e2e.PagesCheck PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # The import check, run by the desktop application over books the test
  # makes, against the bundles bn-bundle makes of the same books and what
  # bn-bundle figures reports for them.
  add_test(
    NAME e2e.ImportCheck
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/import_check.py
      $<TARGET_FILE:biblionaut-desktop> $<TARGET_FILE:bn-trace> $<TARGET_FILE:bn-bundle>
      ${CMAKE_CURRENT_BINARY_DIR}/import_check)
  set_tests_properties(e2e.ImportCheck PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # The drawing viewer, run by the desktop application over a folder of
  # drawings and pictures, against bn-svg's drawing of each drawing and
  # bn-png's and bn-jpeg's reading of each picture, turned onto the panel.
  add_test(
    NAME e2e.DrawingViewer
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/drawing_viewer.py
      $<TARGET_FILE:biblionaut-desktop> $<TARGET_FILE:bn-svg> $<TARGET_FILE:bn-png> $<TARGET_FILE:bn-jpeg>
      $<TARGET_FILE:bn-gif> $<TARGET_FILE:bn-trace> ${CMAKE_CURRENT_BINARY_DIR}/drawing_viewer)
  set_tests_properties(e2e.DrawingViewer PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # The book check, run by the desktop application over a folder of books,
  # against bn-zip, bn-xml, bn-epub, bn-css and zipfile on the same files.
  add_test(
    NAME e2e.BookCheck
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/book_check.py
      $<TARGET_FILE:biblionaut-desktop> $<TARGET_FILE:bn-trace> $<TARGET_FILE:bn-zip> $<TARGET_FILE:bn-xml>
      $<TARGET_FILE:bn-epub> $<TARGET_FILE:bn-css> ${CMAKE_CURRENT_BINARY_DIR}/book_check)
  set_tests_properties(e2e.BookCheck PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # The power check, run by the desktop application over a folder that
  # stands in for the card, with a battery that reads whatever the test
  # sets: the record it keeps, the part of the previous record that it
  # sends, and how it switches off.
  add_test(
    NAME e2e.PowerCheck
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/power_check.py
      $<TARGET_FILE:biblionaut-desktop> $<TARGET_FILE:bn-trace> ${CMAKE_CURRENT_BINARY_DIR}/power_check)
  set_tests_properties(e2e.PowerCheck PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # bn-zip, bn-xml, bn-epub, bn-css, bn-png, bn-gif, bn-jpeg and bn-bundle
  # over the real books in corpus/, each against Python's reading of the
  # same book; what the script could not compare against the counts in
  # corpus/NOT-COMPARED; and the books themselves against the list of what
  # they should be.
  add_test(
    NAME e2e.Corpus
    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/check-books.py
      --zip $<TARGET_FILE:bn-zip> --xml $<TARGET_FILE:bn-xml> --epub $<TARGET_FILE:bn-epub>
      --css $<TARGET_FILE:bn-css> --png $<TARGET_FILE:bn-png> --gif $<TARGET_FILE:bn-gif>
      --jpeg $<TARGET_FILE:bn-jpeg> --bundle $<TARGET_FILE:bn-bundle> --pages $<TARGET_FILE:bn-pages>
      ${PROJECT_SOURCE_DIR}/corpus)
  set_tests_properties(e2e.Corpus PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # What importing the books in corpus/ and laying them out in pages costs,
  # as the import check and the pages check count it in the desktop
  # application, against the baseline in tests/corpus-costs.txt: every book
  # in an optimized build, and the few books the script names in any other
  # build, which lays out pages many times slower.
  if(BN_SANITIZE OR NOT CMAKE_BUILD_TYPE MATCHES "^Rel")
    set(bn_costs_books --few)
  else()
    set(bn_costs_books)
  endif()
  add_test(
    NAME e2e.CorpusCosts
    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/check-costs.py ${bn_costs_books}
      --app $<TARGET_FILE:biblionaut-desktop> --trace $<TARGET_FILE:bn-trace>
      --work ${CMAKE_CURRENT_BINARY_DIR}/corpus_costs)
  set_tests_properties(e2e.CorpusCosts PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # What tools/check-books.py counts in the documents of a spine, their
  # paragraphs and their ids, which it compares with no tool: against two
  # books that the test makes, counted by hand when they were written.
  add_test(
    NAME e2e.DocumentCount
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/document_count.py
      ${PROJECT_SOURCE_DIR}/tools/check-books.py $<TARGET_FILE:bn-zip> $<TARGET_FILE:bn-xml> $<TARGET_FILE:bn-epub>
      $<TARGET_FILE:bn-css> $<TARGET_FILE:bn-png> $<TARGET_FILE:bn-gif> $<TARGET_FILE:bn-jpeg> $<TARGET_FILE:bn-bundle>
      $<TARGET_FILE:bn-pages> ${CMAKE_CURRENT_BINARY_DIR}/document_count)
  set_tests_properties(e2e.DocumentCount PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # What tools/check-books.py reports about a book's chapters: how the
  # import of each document of the spine ends, and a walk of the pages of
  # the first. The test runs it on a book it makes, whose documents end in
  # every possible way, and with tools that report something wrong, which
  # the script must notice.
  add_test(
    NAME e2e.BookChapters
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/book_chapters.py
      ${PROJECT_SOURCE_DIR}/tools/check-books.py $<TARGET_FILE:bn-zip> $<TARGET_FILE:bn-xml> $<TARGET_FILE:bn-epub>
      $<TARGET_FILE:bn-css> $<TARGET_FILE:bn-png> $<TARGET_FILE:bn-gif> $<TARGET_FILE:bn-jpeg> $<TARGET_FILE:bn-bundle>
      $<TARGET_FILE:bn-pages> ${CMAKE_CURRENT_BINARY_DIR}/book_chapters)
  set_tests_properties(e2e.BookChapters PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")

  # What tools/check-books.py makes of what it cannot compare in a book: the
  # counts that a file beside the books states, on a book that the test
  # makes, with a bn-bundle that imports its chapter wrongly in one way at a
  # time; and which books it says that an X4 refuses.
  add_test(
    NAME e2e.BookCounts
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/e2e/book_counts.py
      ${PROJECT_SOURCE_DIR}/tools/check-books.py $<TARGET_FILE:bn-zip> $<TARGET_FILE:bn-xml> $<TARGET_FILE:bn-epub>
      $<TARGET_FILE:bn-css> $<TARGET_FILE:bn-png> $<TARGET_FILE:bn-gif> $<TARGET_FILE:bn-jpeg> $<TARGET_FILE:bn-bundle>
      $<TARGET_FILE:bn-pages> ${CMAKE_CURRENT_BINARY_DIR}/book_counts)
  set_tests_properties(e2e.BookCounts PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")
endif()
