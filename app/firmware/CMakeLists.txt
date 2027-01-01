# The ESP-IDF project for the firmware. It builds the firmware for one board
# (BN_BOARD, below). docs/building.md explains the build and its switches.
#
#   idf.py -C app/firmware build
#   tools/idf --board t5 build          (in app/firmware/build-t5)
#
# The ESP-IDF components are in this directory (main, components/bn_hw). This
# file adds the portable parts outside any component, as the plain CMake
# libraries that the host build also uses, so they get no ESP-IDF include
# paths.
cmake_minimum_required(VERSION 3.22)

get_filename_component(BN_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
list(APPEND CMAKE_MODULE_PATH "${BN_ROOT}/cmake")

# A firmware that crashes on purpose, to check crash reports on a device
# (main/crash_test.h).
#
#   tools/idf -DBN_CRASH_TEST=fault build flash     (back to normal: -DBN_CRASH_TEST=)
set(BN_CRASH_TEST "" CACHE STRING
    "Crash on purpose after ten seconds: fault, abort, oom, stack or hang. Empty: never.")
set_property(CACHE BN_CRASH_TEST PROPERTY STRINGS "" fault abort oom stack hang)

# A firmware that checks that the panel's two image planes hold what
# hw::PlanePanel expects (docs/panel-and-buttons.md). It reads both planes back
# whenever the panel becomes idle after something has changed them.
#
#   tools/idf -DBN_PLANE_CHECK=ON build flash    (back to normal: -DBN_PLANE_CHECK=OFF)
option(BN_PLANE_CHECK "Read the panel's planes back and check them whenever it comes to rest" OFF)

# A firmware that checks at start that the panel's controller accepts windows
# narrower than whole rows, and times them (main/window_check.h). The
# application then starts as usual.
#
#   tools/idf -DBN_WINDOW_CHECK=ON build flash    (back to normal: -DBN_WINDOW_CHECK=OFF)
option(BN_WINDOW_CHECK "Check at start that the panel takes windows narrower than whole rows" OFF)

# A firmware that shows a picture in the panel's grays at start, for a person to
# inspect, and times the gray pass (main/gray_check.h). The application then
# starts as usual.
#
#   tools/idf -DBN_GRAY_CHECK=ON build flash    (back to normal: -DBN_GRAY_CHECK=OFF)
option(BN_GRAY_CHECK "Show a picture in the panel's grays at start, in stages, and time the gray pass" OFF)

# A firmware that answers tools/clock-check.py over USB at start, before the
# application, so that a computer can read and set the device's clock
# (docs/wall-clock.md, The clock check).
#
#   tools/idf -DBN_CLOCK_CHECK=ON build flash
option(BN_CLOCK_CHECK "Let a computer read and set the device's clock over USB at start" OFF)

# The next five switches each add a device check to the application, which runs
# it at start and again at each press of the Power button. Use one at a time:
# the build rejects any two of them.

# Tests that the SD card is reliable, and times it (docs/storage.md, The storage
# check). The check writes to the card.
#
#   tools/idf -DBN_STORAGE_CHECK=ON build flash    (back to normal: -DBN_STORAGE_CHECK=OFF)
option(BN_STORAGE_CHECK "Put the SD card through its paces at start and at each press of Power" OFF)

# Reads every EPUB in /books on the card from end to end, and times it
# (docs/book-check.md). The check writes nothing to the card.
#
#   tools/idf -DBN_BOOK_CHECK=ON build flash    (back to normal: -DBN_BOOK_CHECK=OFF)
option(BN_BOOK_CHECK "Read every book on the SD card at start and at each press of Power" OFF)

# Makes the book check take seconds instead of minutes. It reads only each
# book's package, its table of contents, and a few places in the book.
#
#   tools/idf -DBN_BOOK_CHECK=ON -DBN_BOOK_CHECK_BRIEF=ON build flash
option(BN_BOOK_CHECK_BRIEF "With BN_BOOK_CHECK: open every book and read none through" OFF)

# Times the line breaker, the hyphenator, and the paragraph setter, and lays out
# the text in /layout/paragraphs.txt on the card in lines
# (docs/layout-check.md). The check writes nothing to the card.
#
#   tools/idf -DBN_LAYOUT_CHECK=ON build flash    (back to normal: -DBN_LAYOUT_CHECK=OFF)
option(BN_LAYOUT_CHECK "Time the layout code, and set the text on the SD card, at start and at each press of Power" OFF)

# Lays out every chapter of the bundles in /.biblionaut/bundles on the card in
# pages, in each way that a reader can reach a page, and times it
# (docs/pages-check.md). The check writes nothing to the card, so make the
# bundles on a computer first (bn-bundle).
#
#   tools/idf -DBN_PAGES_CHECK=ON build flash    (back to normal: -DBN_PAGES_CHECK=OFF)
option(BN_PAGES_CHECK "Set the chapters of the bundles on the SD card in pages, and time them, at start and at each press of Power" OFF)

# Imports every chapter of every EPUB under /books on the card, times the
# imports, and reads the chapters back (docs/import-check.md). The check writes
# a bundle for each book to /imported on the card, or to the folder that
# BN_IMPORT_CHECK_FOLDER names. The book viewer and the pages check look for
# bundles in /.biblionaut/bundles.
#
#   tools/idf -DBN_IMPORT_CHECK=ON build flash    (back to normal: -DBN_IMPORT_CHECK=OFF)
option(BN_IMPORT_CHECK "Make a bundle of every book on the SD card and import its chapters, at start and at each press of Power" OFF)
set(BN_IMPORT_CHECK_FOLDER "" CACHE STRING "With BN_IMPORT_CHECK: the folder of the SD card the bundles are made in, if not /imported")

# The next three switches each add a viewer, which the application shows in
# place of the test pattern. Use one at a time, and without the five checks
# above: the build rejects any other combination.

# Shows the SVG, PNG, JPEG, and GIF files in /drawings on the card, one at a time
# (docs/drawing-viewer.md).
#
#   tools/idf -DBN_DRAWING_VIEWER=ON build flash    (back to normal: -DBN_DRAWING_VIEWER=OFF)
#
# With BN_DRAWING_TOUR, the viewer shows and times every file twice, without
# button presses. The second time, it reads each from its cache on the card.
#
#   tools/idf -DBN_DRAWING_VIEWER=ON -DBN_DRAWING_TOUR=ON build flash
option(BN_DRAWING_VIEWER "Show the SVG, PNG, JPEG and GIF files in /drawings on the SD card in place of the test pattern"
       OFF)
option(BN_DRAWING_TOUR "With BN_DRAWING_VIEWER: go round the drawings twice by itself" OFF)

# Shows a page of two sliders that change no setting, to try the controls on a
# panel (docs/controls.md). The viewer draws with the faces of the fonts image in
# the fonts partition, and does not use the card.
#
#   tools/idf -DBN_CONTROLS_VIEWER=ON build flash    (back to normal: -DBN_CONTROLS_VIEWER=OFF)
option(BN_CONTROLS_VIEWER "Show a page of sliders drawn in the fonts partition's faces, in place of the test pattern" OFF)

# The firmware for reading books, which opens the EPUBs in /books on the card
# (docs/book-viewer.md). The card must be writable, because the viewer stores
# the imported books, the reader's places, and the settings in /.biblionaut.
# The viewer draws book text from the TrueType files in the fonts partition, and
# menus with the bitmaps there.
#
#   tools/idf -DBN_BOOK_VIEWER=ON build flash    (back to normal: -DBN_BOOK_VIEWER=OFF)
#
# With BN_BOOK_TOUR, the viewer shows and times some pages of each book, without
# button presses (docs/book-tour.md).
#
#   tools/idf -DBN_BOOK_VIEWER=ON -DBN_BOOK_TOUR=ON build flash
option(BN_LIVE_FONTS "Read books on the card with the built-in TrueType files and separate reader data" OFF)
option(BN_BOOK_VIEWER "Show the books in the bundles on the SD card set in the fonts partition's faces, in place of the test pattern" OFF)
set(BN_RUNTIME_BOOK "" CACHE FILEPATH "Run the isolated TrueType reader with a sample EPUB")
option(BN_SHAPING_CHECK "Run the standalone multilingual font check" OFF)
option(BN_SHAPING_STRESS "Exercise the installed script fonts without the panel or card" OFF)
option(BN_SHAPING_PANEL "Show the verified samples once on a supervised X4 or T5" OFF)
set(BN_PARAGRAPH_CHECK "" CACHE FILEPATH "Embed the host paragraph.bin and run the standalone X4 font check")
option(BN_GLYPH_TRIAL "Run scripted font comparisons on the isolated sample book" OFF)
option(BN_BOOK_TOUR "With BN_BOOK_VIEWER: go through some pages of each book by itself" OFF)
option(BN_BOOK_RESPONSIVENESS "Run USB-selected book input scenarios instead of the automatic tour" OFF)
set(BN_REFRESH_TRIAL "" CACHE STRING "Test refresh policy for BN_BOOK_RESPONSIVENESS: baseline, turns, books or both")
if(NOT BN_REFRESH_TRIAL STREQUAL "" AND
   (NOT BN_BOOK_RESPONSIVENESS OR NOT BN_REFRESH_TRIAL MATCHES "^(baseline|turns|books|both)$"))
  message(FATAL_ERROR "Use BN_REFRESH_TRIAL only with BN_BOOK_RESPONSIVENESS and baseline, turns, books or both.")
endif()
if(BN_BOOK_RESPONSIVENESS AND (NOT BN_BOOK_VIEWER OR BN_BOOK_TOUR OR NOT BN_TRACE_LEVEL STREQUAL "3"))
  message(FATAL_ERROR "Use BN_BOOK_RESPONSIVENESS with BN_BOOK_VIEWER=ON, BN_BOOK_TOUR=OFF and BN_TRACE_LEVEL=3.")
endif()

# The fonts image that `fonts-flash` writes to the fonts partition. The target
# `fonts` makes one for the book viewer, and `raster-fonts` makes one for the
# controls viewer (docs/fonts.md).
#
#   tools/idf -DBN_FONTS_IMAGE=/a/path/builtin/fonts.bin fonts-flash
#
# Flashing a firmware does not write the image, which takes megabytes and stays
# in the partition from one firmware to the next.
set(BN_FONT_CHECKSUMS "" CACHE FILEPATH "Reading font checksums from the host packer, empty for Noto")
set(BN_FONTS_IMAGE "" CACHE FILEPATH "The fonts image that the target fonts-flash writes to the fonts partition")

# A firmware that checks the fonts partition at start, and times reading it
# (main/partition_check.h).
#
#   tools/idf -DBN_PARTITION_CHECK=ON build flash    (back to normal: -DBN_PARTITION_CHECK=OFF)
#
# Flashing such a build overwrites the whole fonts partition with the pattern
# that the check expects. Flash the fonts image again afterward (fonts-flash).
option(BN_PARTITION_CHECK "Fill the fonts partition with a pattern when flashing, and check it at start" OFF)

# A firmware that measures at start the cost of drawing glyphs from font files,
# and of writing to flash while the firmware runs (docs/render-check.md).
#
#   tools/idf -DBN_RENDER_CHECK=ON "-DBN_RENDER_CHECK_FONTS=/a/Serif.ttf;/a/Sans.otf" build flash
#
# Flashing such a build overwrites the start of the fonts partition with the
# named font files, and the check writes to the partition's last megabyte. Flash
# the fonts image again afterward (fonts-flash).
option(BN_RENDER_CHECK "Draw glyphs from font files in the fonts partition, and write to it, at start" OFF)
set(BN_RENDER_CHECK_FONTS "" CACHE STRING "The font files that the render check draws from, separated by semicolons")
# The runs that the check makes (docs/render-check.md describes each):
#   check    the check of each font that `bn-font render-check` makes
#   sets, all, list, spread, profile    the glyph trials
#   region   drawing from a face that stays open, with FreeType's memory in one
#            block of BN_RENDER_CHECK_REGION bytes
#   writes   erasing and writing the last megabyte of the fonts partition
# The sizes that it draws at are in pixels.
#
#   tools/idf -DBN_RENDER_CHECK=ON "-DBN_RENDER_CHECK_RUNS=sets;profile" "-DBN_RENDER_CHECK_SIZES=30" ... build
set(BN_RENDER_CHECK_RUNS "check;writes" CACHE STRING "What the render check does, separated by semicolons")
set(BN_RENDER_CHECK_SIZES "22;30;38" CACHE STRING "The sizes that the render check draws at, in pixels")
set(BN_RENDER_CHECK_REGION "112640" CACHE STRING "The bytes of the block that the render check's region run gives FreeType")
# The bytes of stack that FreeType's rasterizer uses in a render check. Empty
# selects FreeType's own 16384 (third_party/freetype/device.cmake).
set(BN_FREETYPE_RENDER_POOL "" CACHE STRING "The bytes of stack that FreeType's rasterizer works in; empty for FreeType's own")
# A render check can run some of its code from RAM, to show how much of a step's
# time the processor spends fetching that code from flash. The heap shrinks by
# the size of the code. The first option moves the stem alignment. The second
# moves source files of FreeType, each named without ".c": "autofit" is the
# hinter, "ftbase" has the arithmetic and the outline functions, and "smooth" is
# the rasterizer.
#
#   tools/idf -DBN_RENDER_CHECK_STEMS_IN_RAM=ON "-DBN_RENDER_CHECK_FREETYPE_IN_RAM=autofit;ftbase" build
option(BN_RENDER_CHECK_STEMS_IN_RAM "Run the render check's stem alignment from RAM" OFF)
set(BN_RENDER_CHECK_FREETYPE_IN_RAM "" CACHE STRING "FreeType source files that the render check runs from RAM")
# Moves single functions of FreeType to RAM. Write each as its source file's name
# and its own name: "autofit:af_latin_hints_apply".
set(BN_RENDER_CHECK_FUNCTIONS_IN_RAM "" CACHE STRING "Functions of FreeType that the render check runs from RAM")

# A firmware that records the battery on the card, in /biblionaut-power, while it
# spends its idle time in one mode (docs/power.md, Keeping a record of the
# battery). `awake` keeps the chip awake at full speed, `light` lets it sleep
# between turns of the loop, and `clock` lowers its clock instead. A board's
# power port may refuse `light` or `clock`.
#
#   tools/idf -B "$PWD/build/fw-power-light" -DSDKCONFIG="$PWD/build/fw-power-light/sdkconfig" \
#     -DBN_POWER_CHECK=light build flash
#
# A build directory keeps the switches it was configured with, so build each
# mode in its own directory, as above.
#
# The check writes a line a minute, and switches the device off after three lines
# in a row with a battery voltage under BN_POWER_CHECK_STOP_MV millivolts. With
# BN_POWER_CHECK_TURN_S, it alternates 15 minutes without page turns and 15
# minutes with a page turned every BN_POWER_CHECK_TURN_S seconds.
# With BN_POWER_CHECK_BUSY, which needs `awake`, it keeps the processor busy most
# of the time on the battery, so that a measurement of the battery takes less
# time (docs/battery-calibration.md).
set(BN_POWER_CHECK "" CACHE STRING
    "Keep a record of the battery on the SD card, spending idle time as named: awake, light or clock. Empty: no.")
set_property(CACHE BN_POWER_CHECK PROPERTY STRINGS "" awake light clock)
set(BN_POWER_CHECK_STOP_MV "3400" CACHE STRING
    "With BN_POWER_CHECK: the battery voltage, in millivolts, under which the device is switched off.")
set(BN_POWER_CHECK_TURN_S "0" CACHE STRING
    "With BN_POWER_CHECK: seconds between page turns in every other 15 minutes. 0: no page turns.")
option(BN_POWER_CHECK_BUSY "With BN_POWER_CHECK=awake: keep the processor busy for 25 of every 30 minutes on the battery" OFF)

# The board that the firmware is built for. It selects the chip and the
# hardware layer's code (app/firmware/components/bn_hw):
#
#   xteink  the Xteink X4 and X3 (an ESP32-C3): one image for both, which
#           detects its device at start. The default.
#   t5      LilyGo's T5 S3 Pro Lite (an ESP32-S3).
#   papers3 M5Stack's PaperS3 (an ESP32-S3).
#   metalio4plus  Metalio's E-Ink 4 Plus (an ESP32-S31).
#   eegoreada4  Eegoread's A4 and A4 Lite: one image for both (an ESP32-S3).
#   metalio4  Metalio's E-Ink 4 (an ESP32-S3).
#
# Build every board other than xteink in its own directory, with its ESP-IDF
# settings there (tools/idf --board NAME does both), because a build directory
# holds one chip's settings and ESP-IDF rejects another chip's.
set(BN_BOARD "xteink" CACHE STRING
    "The board the firmware is built for: xteink (the X4 and the X3), t5, papers3, metalio4plus, eegoreada4 or metalio4")
set_property(CACHE BN_BOARD PROPERTY STRINGS xteink t5 papers3 metalio4plus eegoreada4 metalio4)
if(BN_BOARD STREQUAL "xteink")
  set(bn_board_target esp32c3)
elseif(BN_BOARD STREQUAL "t5" OR BN_BOARD STREQUAL "papers3" OR BN_BOARD STREQUAL "eegoreada4" OR
       BN_BOARD STREQUAL "metalio4")
  set(bn_board_target esp32s3)
elseif(BN_BOARD STREQUAL "metalio4plus")
  set(bn_board_target esp32s31)
else()
  message(FATAL_ERROR "BN_BOARD must be xteink, t5, papers3, metalio4plus, eegoreada4 or metalio4, not '${BN_BOARD}'")
endif()
if(DEFINED ENV{IDF_TARGET} AND NOT "$ENV{IDF_TARGET}" STREQUAL "${bn_board_target}")
  message(FATAL_ERROR "The board ${BN_BOARD} is an ${bn_board_target}, and IDF_TARGET says $ENV{IDF_TARGET}")
endif()
set(IDF_TARGET ${bn_board_target})
if(NOT BN_BOARD STREQUAL "xteink" AND NOT SDKCONFIG)
  set(SDKCONFIG "${CMAKE_BINARY_DIR}/sdkconfig")
endif()

# The T5's first light: before the application starts, the firmware switches on
# the panel's voltages, then drives frames, and then shows test pictures. Each
# step waits for a press of the user key (docs/t5.md, First light). It switches
# on the panel's high voltages: flash it only while the device's owner is
# watching.
#
#   tools/idf --board t5 -DBN_T5_FIRST_LIGHT=ON build
#
# BN_T5_VCOM_MV (below) is the panel's VCOM, in millivolts below 0. Its default
# is the value that the power chip of one T5 measured on its own panel (step 2 of
# first light). LilyGo's code for the board uses 1600, and each panel's own value
# is printed on its flex, inside the case. A build directory keeps the value it
# was first configured with. To use a new default, pass -DBN_T5_VCOM_MV or make
# a new directory.
option(BN_T5_FIRST_LIGHT "T5: first light on the panel, a step at a time, at start" OFF)
# The T5's display driver (docs/t5.md, The panel). Without it, the panel's
# controller behaves as if it were absent, and nothing drives the panel. The
# driver switches on the panel's high voltages at every refresh: flash it only
# while the device's owner is watching.
#
#   tools/idf --board t5 -DBN_T5_PANEL=ON build
option(BN_T5_PANEL "T5: drive the panel, as the display" OFF)
# The level of the T5's front light at start, as a percentage of its full
# current. At 0, the default, the light is off (docs/t5.md, The light).
#
#   tools/idf --board t5 -DBN_T5_LIGHT=2 build
set(BN_T5_LIGHT "0" CACHE STRING "T5: the front light at start, a percentage of its full current")
if(NOT BN_T5_LIGHT MATCHES "^[0-9]+$" OR BN_T5_LIGHT GREATER 100)
  message(FATAL_ERROR "BN_T5_LIGHT is a percentage, from 0 to 100, not '${BN_T5_LIGHT}'")
endif()
set(BN_T5_VCOM_MV "1380" CACHE STRING "T5: the panel's VCOM, in millivolts below 0")
if(BN_T5_FIRST_LIGHT AND NOT BN_BOARD STREQUAL "t5")
  message(FATAL_ERROR "BN_T5_FIRST_LIGHT is for the T5 (BN_BOARD=t5) alone")
endif()
if(BN_T5_PANEL AND NOT BN_BOARD STREQUAL "t5")
  message(FATAL_ERROR "BN_T5_PANEL is for the T5 (BN_BOARD=t5) alone")
endif()
# The PaperS3's display driver (docs/papers3.md). Without it, the panel's
# controller behaves as if it were absent, and the board holds the panel's power
# off. The driver switches on the panel's high voltages at every refresh: flash
# it only while the device's owner is watching.
#
#   tools/idf --board papers3 -DBN_PAPERS3_PANEL=ON build
option(BN_PAPERS3_PANEL "PaperS3: drive the panel, as the display" OFF)
if(BN_PAPERS3_PANEL AND NOT BN_BOARD STREQUAL "papers3")
  message(FATAL_ERROR "BN_PAPERS3_PANEL is for the PaperS3 (BN_BOARD=papers3) alone")
endif()
# The Metalio E-Ink 4 Plus's display driver (docs/metalio4plus.md). Without it,
# the panel's controller behaves as if it were absent, and the board keeps the
# TPS65185 asleep. The driver wakes the TPS65185 and switches on the panel's high
# voltages at every refresh: flash it only while the device's owner is watching.
#
#   tools/idf --board metalio4plus -DBN_METALIO4PLUS_PANEL=ON build
option(BN_METALIO4PLUS_PANEL "Metalio E-Ink 4 Plus: drive the panel, as the display" OFF)
if(BN_METALIO4PLUS_PANEL AND NOT BN_BOARD STREQUAL "metalio4plus")
  message(FATAL_ERROR "BN_METALIO4PLUS_PANEL is for the Metalio E-Ink 4 Plus (BN_BOARD=metalio4plus) alone")
endif()
# Whether the device has a front light. Metalio sells the E-Ink 4 Plus with and
# without one, and the firmware cannot detect it (docs/metalio4plus.md, The front
# light). For a device without one:
#
#   tools/idf --board metalio4plus -DBN_METALIO4PLUS_LIGHT=OFF build
option(BN_METALIO4PLUS_LIGHT "Metalio E-Ink 4 Plus: the device has a front light" ON)
if(NOT BN_METALIO4PLUS_LIGHT AND NOT BN_BOARD STREQUAL "metalio4plus")
  message(FATAL_ERROR "BN_METALIO4PLUS_LIGHT is for the Metalio E-Ink 4 Plus (BN_BOARD=metalio4plus) alone")
endif()
# The measurement of that panel's VCOM (docs/metalio4plus.md, Measuring VCOM).
# Before the application starts, the firmware waits for a press of a volume key,
# and then measures. It switches on the panel's high voltages: flash it only
# while the device's owner is watching.
#
#   tools/idf --board metalio4plus -DBN_METALIO4PLUS_MEASURE_VCOM=ON build
#
# BN_METALIO4PLUS_VCOM_MV is the VCOM that the display driver sets, in
# millivolts below 0. Its default is the maker's value. A build directory keeps
# the value it was first configured with.
option(BN_METALIO4PLUS_MEASURE_VCOM "Metalio E-Ink 4 Plus: measure the panel's VCOM at start" OFF)
if(BN_METALIO4PLUS_MEASURE_VCOM AND NOT BN_BOARD STREQUAL "metalio4plus")
  message(FATAL_ERROR "BN_METALIO4PLUS_MEASURE_VCOM is for the Metalio E-Ink 4 Plus (BN_BOARD=metalio4plus) alone")
endif()
set(BN_METALIO4PLUS_VCOM_MV "1200" CACHE STRING "Metalio E-Ink 4 Plus: the panel's VCOM, in millivolts below 0")
# The value becomes a C++ integer literal. A leading zero would make it octal.
if(NOT BN_METALIO4PLUS_VCOM_MV MATCHES "^(0|[1-9][0-9]*)$" OR BN_METALIO4PLUS_VCOM_MV GREATER 5110)
  message(FATAL_ERROR
          "BN_METALIO4PLUS_VCOM_MV must be 0 to 5110 mV below 0 without leading zeros. "
          "Got '${BN_METALIO4PLUS_VCOM_MV}'.")
endif()
if(NOT BN_T5_VCOM_MV MATCHES "^[0-9]+$" OR BN_T5_VCOM_MV GREATER 5110)
  message(FATAL_ERROR "BN_T5_VCOM_MV is millivolts below 0, from 0 to 5110, not '${BN_T5_VCOM_MV}'")
endif()

option(BN_PICTURE_JOBS "Dither book pictures on a second core" OFF)
option(BN_PICTURE_JOB_CHECK "Compare serial and parallel picture making without starting the reader" OFF)
option(BN_IMPORT_JOBS "Parse chapter XML on the shared worker" OFF)
option(BN_IMPORT_JOB_CHECK "Compare chapter imports without starting the reader" OFF)
if(BN_IMPORT_JOBS AND NOT (BN_BOOK_VIEWER OR BN_IMPORT_CHECK))
  message(FATAL_ERROR "BN_IMPORT_JOBS requires BN_BOOK_VIEWER or BN_IMPORT_CHECK.")
endif()
if(BN_IMPORT_JOB_CHECK AND (BN_BOOK_VIEWER OR BN_IMPORT_CHECK OR BN_PICTURE_JOB_CHECK OR BN_PARAGRAPH_CHECK))
  message(FATAL_ERROR "BN_IMPORT_JOB_CHECK needs a separate standalone build directory.")
endif()
if((BN_PICTURE_JOBS OR BN_PICTURE_JOB_CHECK OR BN_IMPORT_JOBS OR BN_IMPORT_JOB_CHECK) AND BN_BOARD STREQUAL "xteink")
  message(FATAL_ERROR "The job worker needs a dual-core board.")
endif()
if(BN_PICTURE_JOBS AND NOT BN_BOOK_VIEWER)
  message(FATAL_ERROR "BN_PICTURE_JOBS requires BN_BOOK_VIEWER.")
endif()
if(BN_PICTURE_JOB_CHECK AND (BN_BOOK_VIEWER OR BN_IMPORT_CHECK OR BN_PARAGRAPH_CHECK))
  message(FATAL_ERROR "BN_PICTURE_JOB_CHECK is a standalone check. Use a separate build directory.")
endif()

# ESP-IDF's settings for every chip, and then those of its power management.
# Every firmware has the power management, although only the book viewer and the
# power check use it, so that all of a board's firmwares can share one build
# directory. After each of these files, ESP-IDF also reads the file with the same
# name and the chip's name appended, such as sdkconfig.defaults.esp32s3, if it
# exists.
set(SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults" "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.power")

if(BN_PICTURE_JOB_CHECK OR BN_IMPORT_JOB_CHECK)
  list(APPEND SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.jobs")
endif()

# Build only main and the components it requires, directly or indirectly. This
# keeps WiFi, TLS, and the rest of ESP-IDF out of the build.
set(COMPONENTS main)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
if(BN_LIVE_FONTS AND (NOT BN_BOOK_VIEWER OR BN_BOOK_TOUR OR BN_BOOK_RESPONSIVENESS))
  message(FATAL_ERROR "BN_LIVE_FONTS needs an interactive book viewer with no scripted input.")
endif()
if(BN_GLYPH_TRIAL)
  if(NOT BN_BOOK_VIEWER OR NOT BN_BOOK_TOUR OR NOT BN_RUNTIME_BOOK OR NOT EXISTS "${BN_RUNTIME_BOOK}")
    message(FATAL_ERROR "BN_GLYPH_TRIAL needs the book viewer, a tour and a sample EPUB in BN_RUNTIME_BOOK.")
  endif()
elseif(BN_RUNTIME_BOOK)
  message(FATAL_ERROR "BN_RUNTIME_BOOK is reserved for BN_GLYPH_TRIAL.")
endif()
# The book viewer shapes text and uses the fonts embedded in a book, except in
# the two builds that compare or try the built-in faces.
#
# An older build directory may still have the switch BN_BOOK_SHAPING in its
# cache. Remove it, so that tools/check-firmware-size.py finds the same switches
# there as in a new directory.
unset(BN_BOOK_SHAPING CACHE)
set(bn_book_shaping OFF)
if(BN_BOOK_VIEWER AND NOT BN_GLYPH_TRIAL AND NOT BN_LIVE_FONTS)
  set(bn_book_shaping ON)
endif()
if(BN_BOOK_VIEWER)
  if(BN_PARTITION_CHECK OR BN_RENDER_CHECK)
    message(FATAL_ERROR "The book viewer needs the built-in pack. A partition or render check overwrites it.")
  endif()
  if(BN_FREETYPE_RENDER_POOL AND NOT BN_FREETYPE_RENDER_POOL STREQUAL "4096")
    message(FATAL_ERROR "The book viewer needs a 4096-byte render pool.")
  endif()
  set(BN_FREETYPE_RENDER_POOL "4096")
endif()

project(biblionaut)
include(fatfs.cmake)

# ESP-IDF writes this build's settings (sdkconfig) from the defaults on the first
# build, and then keeps them. It ignores a later change to the defaults, or to
# its own version, until someone deletes the file. So this check stops the build
# if the settings differ from the defaults.
idf_build_get_property(bn_python PYTHON)
idf_build_get_property(bn_sdkconfig SDKCONFIG)
idf_build_get_property(bn_sdkconfig_defaults_given SDKCONFIG_DEFAULTS)
# Every file of settings, in the order in which ESP-IDF reads them: each file
# given, followed by the chip's own file beside it.
set(bn_sdkconfig_defaults "")
foreach(bn_defaults IN LISTS bn_sdkconfig_defaults_given)
  list(APPEND bn_sdkconfig_defaults "${bn_defaults}")
  if(EXISTS "${bn_defaults}.${IDF_TARGET}")
    list(APPEND bn_sdkconfig_defaults "${bn_defaults}.${IDF_TARGET}")
  endif()
endforeach()
execute_process(
  COMMAND ${bn_python} "${BN_ROOT}/tools/check-sdkconfig.py" "${bn_sdkconfig}"
          "${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}.${IDF_VERSION_PATCH}" ${bn_sdkconfig_defaults}
  RESULT_VARIABLE bn_sdkconfig_result)
if(NOT bn_sdkconfig_result EQUAL 0)
  message(FATAL_ERROR "This build's ESP-IDF settings are not what the defaults say (above): "
                      "delete ${bn_sdkconfig} and build again.")
endif()

# The portable parts get ESP-IDF's code generation flags (optimization level,
# section flags, and libc selection) but none of its include directories.
idf_build_get_property(bn_idf_compile_options COMPILE_OPTIONS GENERATOR_EXPRESSION)
idf_build_get_property(bn_idf_cxx_compile_options CXX_COMPILE_OPTIONS GENERATOR_EXPRESSION)
idf_build_get_property(bn_idf_c_compile_options C_COMPILE_OPTIONS GENERATOR_EXPRESSION)
add_compile_options("${bn_idf_compile_options}")
add_cxx_compile_options("${bn_idf_cxx_compile_options}")
# These are for expat (third_party/expat), the only C code among the parts.
add_c_compile_options("${bn_idf_c_compile_options}")

# ESP-IDF's flags already include -Werror (with a few exceptions), so the
# parts do not add their own here.
set(BN_WERROR OFF)
# Give the files of a downloaded library the time at which CMake extracts them,
# as the host build does. The archive's own times can be older than the last
# build, and ninja would then not compile a new version of the library.
if(POLICY CMP0135)
  cmake_policy(SET CMP0135 NEW)
endif()
include(BnVersion)
include(BnOptions)
include(BnParts)

# The hardware layer is an ESP-IDF component. This target gives it the name that
# it has in the host build.
add_library(bn_hw INTERFACE)
target_link_libraries(bn_hw INTERFACE idf::bn_hw)

# The build runs bn-hyphen to generate the table of hyphenation patterns for
# American English (third_party/hyph-en-us). bn-hyphen runs on the computer, not
# on the device, so a separate build in this build's directory compiles it with
# the computer's own C and C++ compilers (bn_host_tools, below). That build uses
# the host build's CMake files and the files that this build downloads, and
# downloads nothing itself.
set(bn_host_tools "${CMAKE_BINARY_DIR}/host-tools")
set(BN_HYPHEN "${bn_host_tools}/tools/hyphen/bn-hyphen")
set(BN_HYPHEN_DEPENDS bn_host_tools)
bn_add_portable_parts("${CMAKE_BINARY_DIR}/bn")

if(BN_PARAGRAPH_CHECK AND (NOT BN_BOARD STREQUAL "xteink" OR NOT EXISTS "${BN_PARAGRAPH_CHECK}" OR
                           BN_GLYPH_TRIAL OR BN_PARTITION_CHECK OR BN_RENDER_CHECK OR BN_BOOK_VIEWER))
  message(FATAL_ERROR "BN_PARAGRAPH_CHECK needs a host paragraph.bin and a standalone X4 build.")
endif()
# The paragraph check replaces app_main.cpp, which runs all of these, so they
# would have no effect.
if(BN_PARAGRAPH_CHECK)
  foreach(bn_other IN ITEMS BN_CRASH_TEST BN_PLANE_CHECK BN_WINDOW_CHECK BN_GRAY_CHECK BN_STORAGE_CHECK BN_BOOK_CHECK
                            BN_LAYOUT_CHECK BN_PAGES_CHECK BN_IMPORT_CHECK BN_DRAWING_VIEWER
                            BN_CONTROLS_VIEWER BN_POWER_CHECK)
    if(${bn_other})
      message(FATAL_ERROR "BN_PARAGRAPH_CHECK runs nothing else: configure without ${bn_other}.")
    endif()
  endforeach()
endif()
if(BN_SHAPING_STRESS AND (NOT BN_SHAPING_CHECK OR BN_SHAPING_PANEL OR BN_T5_PANEL))
  message(FATAL_ERROR "BN_SHAPING_STRESS requires the standalone shaping check with the panel disabled.")
endif()
if(BN_SHAPING_PANEL AND (NOT BN_SHAPING_CHECK OR
    NOT (BN_BOARD STREQUAL "xteink" OR (BN_BOARD STREQUAL "t5" AND BN_T5_PANEL))))
  message(FATAL_ERROR "BN_SHAPING_PANEL needs BN_SHAPING_CHECK and an X4 or supervised T5 with its panel enabled.")
endif()
if(BN_SHAPING_CHECK)
  if(BN_BOOK_VIEWER OR (BN_T5_PANEL AND NOT BN_SHAPING_PANEL) OR BN_RENDER_CHECK OR BN_PICTURE_JOB_CHECK OR BN_PARAGRAPH_CHECK)
    message(FATAL_ERROR "BN_SHAPING_CHECK requires a standalone build. Only BN_SHAPING_PANEL uses a panel.")
  endif()
endif()
if(BN_SHAPING_CHECK OR bn_book_shaping)
  include("${BN_ROOT}/third_party/shaping.cmake")
endif()
if(BN_RENDER_CHECK OR BN_BOOK_VIEWER OR BN_PARAGRAPH_CHECK OR BN_SHAPING_CHECK)
  include("${BN_ROOT}/third_party/freetype/device.cmake")
  target_sources(bn_freetype_device PRIVATE main/font_stream.cpp)
  # On Xtensa, ESP-IDF wraps FreeType's longjmp calls. Link esp_rom
  # after FreeType so the linker can resolve __wrap_longjmp.
  target_link_libraries(bn_freetype_device INTERFACE "$<LINK_ONLY:idf::esp_rom>")
endif()
# The render check does not use the library bn_fonts. It compiles the sources that
# it needs in the main component, where a linker fragment can place their code in
# RAM.
if(BN_BOOK_VIEWER OR BN_PARAGRAPH_CHECK OR BN_SHAPING_CHECK)
  set(BN_FONT_FREETYPE bn_freetype_device)
  if(CONFIG_SPIRAM)
    set(BN_COMPACT_BOOK_FONTS OFF)
  else()
    set(BN_COMPACT_BOOK_FONTS ON)
  endif()
  add_subdirectory("${BN_ROOT}/fonts" "${CMAKE_BINARY_DIR}/bn/fonts")
endif()

include(ExternalProject)
include(FetchContent)
# That build installs nothing. Setting the policy only prevents CMake's warning
# about the place for installed files.
if(POLICY CMP0225)
  cmake_policy(SET CMP0225 NEW)
endif()
FetchContent_GetProperties(expat SOURCE_DIR bn_expat_source)
ExternalProject_Add(bn_host_tools
  SOURCE_DIR "${BN_ROOT}"
  BINARY_DIR "${bn_host_tools}"
  # Without bn-font, which would need FreeType downloaded for it.
  CMAKE_ARGS -DCMAKE_BUILD_TYPE=Release -DBN_BUILD_TESTS=OFF -DBN_WERROR=OFF -DBN_FONT_TOOL=OFF
             "-DFETCHCONTENT_SOURCE_DIR_EXPAT=${bn_expat_source}" "-DBN_HYPH_EN_US_DIR=${BN_HYPH_EN_US_DIR}"
             "-DBN_DOWNLOADS=${BN_DOWNLOADS}"
  BUILD_COMMAND ${CMAKE_COMMAND} --build "${bn_host_tools}" --target bn-hyphen
  # Run this build every time, so that a change to bn-hyphen's sources takes
  # effect. It takes a moment if nothing has changed.
  BUILD_ALWAYS ON
  BUILD_BYPRODUCTS "${BN_HYPHEN}"
  INSTALL_COMMAND "")

# The partition check's pattern, as large as the partition table makes the fonts
# partition. `flash` writes the pattern to the partition along with the firmware.
if(BN_PARTITION_CHECK)
  idf_build_get_property(bn_python PYTHON)
  partition_table_get_partition_info(bn_fonts_size "--partition-name fonts" "size")
  set(bn_fonts_pattern "${CMAKE_BINARY_DIR}/fonts_pattern.bin")
  add_custom_command(
    OUTPUT "${bn_fonts_pattern}"
    COMMAND ${bn_python} "${CMAKE_CURRENT_LIST_DIR}/partition_pattern.py" "${bn_fonts_size}" "${bn_fonts_pattern}"
    DEPENDS "${CMAKE_CURRENT_LIST_DIR}/partition_pattern.py" "${CMAKE_CURRENT_LIST_DIR}/partitions.csv"
    COMMENT "Making the pattern for the fonts partition"
    VERBATIM)
  add_custom_target(bn_fonts_pattern ALL DEPENDS "${bn_fonts_pattern}")
  esptool_py_flash_to_partition(flash fonts "${bn_fonts_pattern}")
  add_dependencies(flash bn_fonts_pattern)
endif()

# The render check's fonts, packed in the form in which the check reads them from
# the start of the fonts partition. `flash` writes them to the partition along
# with the firmware.
if(BN_RENDER_CHECK)
  if(NOT BN_BOARD STREQUAL "xteink")
    message(FATAL_ERROR "BN_RENDER_CHECK reads the cache counters and the interrupted address of the X4's and the "
                        "X3's processor: it builds only for them.")
  endif()
  if(BN_PARTITION_CHECK)
    message(FATAL_ERROR "BN_RENDER_CHECK and BN_PARTITION_CHECK both fill the fonts partition: configure with one OFF.")
  endif()
  if(NOT BN_RENDER_CHECK_FONTS)
    message(FATAL_ERROR "BN_RENDER_CHECK needs the font files to draw from: "
                        "-DBN_RENDER_CHECK_FONTS=/a/Serif.ttf;/a/Sans.otf")
  endif()
  foreach(bn_render_font IN LISTS BN_RENDER_CHECK_FONTS)
    if(NOT EXISTS "${bn_render_font}")
      message(FATAL_ERROR "BN_RENDER_CHECK_FONTS: there is no file ${bn_render_font}")
    endif()
  endforeach()
  idf_build_get_property(bn_python PYTHON)
  partition_table_get_partition_info(bn_fonts_size "--partition-name fonts" "size")
  set(bn_render_fonts "${CMAKE_BINARY_DIR}/render_check_fonts.bin")
  add_custom_command(
    OUTPUT "${bn_render_fonts}"
    COMMAND ${bn_python} "${CMAKE_CURRENT_LIST_DIR}/render_check_fonts.py" "${bn_fonts_size}" "${bn_render_fonts}"
            ${BN_RENDER_CHECK_FONTS}
    DEPENDS "${CMAKE_CURRENT_LIST_DIR}/render_check_fonts.py" "${CMAKE_CURRENT_LIST_DIR}/partitions.csv"
            ${BN_RENDER_CHECK_FONTS}
    COMMENT "Packing the render check's fonts for the fonts partition"
    VERBATIM)
  add_custom_target(bn_render_fonts ALL DEPENDS "${bn_render_fonts}")
  esptool_py_flash_to_partition(flash fonts "${bn_render_fonts}")
  add_dependencies(flash bn_render_fonts)
endif()

# `fonts-flash` writes only the fonts image, to the fonts partition. It flashes a
# copy that fonts_image.cmake makes during the build, so that the build rejects
# an image that does not fit the partition or the firmware.
if(BN_FONTS_IMAGE)
  if(NOT EXISTS "${BN_FONTS_IMAGE}")
    message(FATAL_ERROR "BN_FONTS_IMAGE: there is no file ${BN_FONTS_IMAGE}")
  endif()
  partition_table_get_partition_info(bn_fonts_partition_size "--partition-name fonts" "size")
  set(bn_fonts_image "${CMAKE_BINARY_DIR}/fonts.bnfn")
  if(NOT BN_FONT_CHECKSUMS)
    set(BN_FONT_CHECKSUMS "${BN_ROOT}/tools/font/presets/builtin.crc")
  endif()
  add_custom_command(
    OUTPUT "${bn_fonts_image}"
    COMMAND ${CMAKE_COMMAND} "-DIMAGE=${BN_FONTS_IMAGE}" "-DOUT=${bn_fonts_image}"
            "-DPARTITION_BYTES=${bn_fonts_partition_size}" "-DREQUIRE_BUILTINS=${BN_BOOK_VIEWER}"
            "-DPYTHON=${bn_python}" "-DCHECKSUMS=${BN_FONT_CHECKSUMS}"
            -P "${CMAKE_CURRENT_LIST_DIR}/fonts_image.cmake"
    DEPENDS "${BN_FONTS_IMAGE}" "${CMAKE_CURRENT_LIST_DIR}/fonts_image.cmake"
            "${BN_FONT_CHECKSUMS}" "${CMAKE_CURRENT_LIST_DIR}/check_fonts.py"
            "${CMAKE_CURRENT_LIST_DIR}/partitions.csv"
    COMMENT "Taking the fonts image for the fonts partition"
    VERBATIM)
  add_custom_target(bn_fonts_image DEPENDS "${bn_fonts_image}")
  idf_component_get_property(bn_flash_args esptool_py FLASH_ARGS)
  idf_component_get_property(bn_flash_sub_args esptool_py FLASH_SUB_ARGS)
  esptool_py_flash_target(fonts-flash "${bn_flash_args}" "${bn_flash_sub_args}" ALWAYS_PLAINTEXT)
  esptool_py_flash_to_partition(fonts-flash fonts "${bn_fonts_image}")
  add_dependencies(fonts-flash bn_fonts_image)
  if(BN_BOOK_VIEWER)
    # Check that the firmware and the fonts image match before either target
    # resets the board.
    add_dependencies(flash bn_fonts_image)
    add_dependencies(app-flash bn_fonts_image)

    # `reader-flash` writes the firmware and the fonts image with one reset, on a
    # device that already has the bootloader and the partition table.
    idf_build_get_property(bn_app_bin PROJECT_BIN)
    esptool_py_custom_target(reader-flash reader "app;bn_fonts_image")
    esptool_py_flash_to_partition(reader-flash factory "${CMAKE_BINARY_DIR}/${bn_app_bin}")
    esptool_py_flash_to_partition(reader-flash fonts "${bn_fonts_image}")
  endif()
endif()

# Keep a copy of every firmware's ELF file, named by its SHA-256. A crash report
# has the start of that hash, so tools/bn-symbolize can find the build that the
# report came from, even after later builds.
idf_build_get_property(bn_elf EXECUTABLE)
idf_build_get_property(bn_python PYTHON)
add_custom_command(TARGET ${bn_elf} POST_BUILD
  COMMAND ${bn_python} "${BN_ROOT}/tools/bn-symbolize" --archive "$<TARGET_FILE:${bn_elf}>" --label
          "${BN_VERSION_STRING}"
  VERBATIM)

# The script writes biblionaut-notices.txt beside the firmware: the copyright
# notices and license texts of everything in the firmware and its bootloader.
# Anyone who distributes the firmware must include the file. The script reads
# both programs' linker maps, and fails the build if a linked file has no notice.
idf_build_get_property(bn_build_dir BUILD_DIR)
set(bn_notices "${bn_build_dir}/biblionaut-notices.txt")
file(GLOB bn_licenses CONFIGURE_DEPENDS "${BN_ROOT}/third_party/licenses/*.txt")
add_custom_command(
  OUTPUT "${bn_notices}"
  COMMAND ${bn_python} "${BN_ROOT}/tools/firmware-notices.py" "${bn_build_dir}" --out "${bn_notices}"
  DEPENDS ${bn_elf} bootloader "${bn_build_dir}/bootloader/bootloader.map" "${BN_ROOT}/tools/firmware-notices.py"
          "${BN_ROOT}/LICENSE" ${bn_licenses}
  COMMENT "Writing the notices that go with the firmware"
  VERBATIM)
add_custom_target(bn_notices ALL DEPENDS "${bn_notices}")

# The portable parts use the C and C++ runtime libraries. This declaration, for
# linking only, puts the parts ahead of those libraries on the link line.
# Without it the parts come last, and the linker does not find a library function
# that only they call.
target_link_libraries(bn_core INTERFACE "$<LINK_ONLY:idf::cxx>" "$<LINK_ONLY:idf::esp_libc>")
