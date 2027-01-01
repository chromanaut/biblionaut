# Device build: the ESP-IDF project for the firmware image, built for one
# board at a time (BN_BOARD, below); device-specific code lives under hw/.
#
#   idf.py -C app/firmware build
#   tools/idf --board t5 build          (in app/firmware/build-t5)
#
# ESP-IDF components live under this directory (main, components/bn_hw). The
# portable parts are the same plain CMake libraries the host build uses,
# added below, outside any component, so they see no ESP-IDF include paths.
cmake_minimum_required(VERSION 3.22)

get_filename_component(BN_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
list(APPEND CMAKE_MODULE_PATH "${BN_ROOT}/cmake")

# For checking crash reports on a device: a firmware that crashes on purpose.
#
#   tools/idf -DBN_CRASH_TEST=fault build flash     (back to normal: -DBN_CRASH_TEST=)
#
# It crashes in the named way ten seconds after starting, and does not crash
# again on the start that follows a crash, so it cannot crash in a loop.
# `hang` keeps the application's loop from starting another turn, and the
# watchdog ends the firmware.
set(BN_CRASH_TEST "" CACHE STRING
    "Crash on purpose after ten seconds: fault, abort, oom, stack or hang. Empty: never.")
set_property(CACHE BN_CRASH_TEST PROPERTY STRINGS "" fault abort oom stack hang)

# For checking, on a device, that the panel's two planes hold what the code
# driving them believes (trials/pattern_viewer.h describes the check):
#
#   tools/idf -DBN_PLANE_CHECK=ON build flash    (back to normal: -DBN_PLANE_CHECK=OFF)
#
# Such a firmware reads both planes back whenever the panel is idle after
# something has changed them, which takes about a second each time.
option(BN_PLANE_CHECK "Read the panel's planes back and check them whenever it comes to rest" OFF)

# For checking, on a device, that the panel's controller accepts windows
# narrower than whole rows, and for timing them (main/window_check.h
# describes the check):
#
#   tools/idf -DBN_WINDOW_CHECK=ON build flash    (back to normal: -DBN_WINDOW_CHECK=OFF)
#
# Such a firmware writes and reads back both planes at start, for a few
# seconds, and then starts as usual.
option(BN_WINDOW_CHECK "Check at start that the panel takes windows narrower than whole rows" OFF)

# For viewing, on a device, a picture shown in the panel's grays, and for
# timing the gray pass (main/gray_check.h describes the check):
#
#   tools/idf -DBN_GRAY_CHECK=ON build flash    (back to normal: -DBN_GRAY_CHECK=OFF)
#
# Such a firmware shows the picture in stages at start, for about two
# minutes, and then starts as usual.
option(BN_GRAY_CHECK "Show a picture in the panel's grays at start, in stages, and time the gray pass" OFF)

# For reading and setting, from a computer, the clock that keeps the date
# and the time of day (docs/wall-clock.md): a firmware that answers
# tools/clock-check.py over USB at start, before the application. It goes
# with any other switch.
#
#   tools/idf -DBN_CLOCK_CHECK=ON build flash
option(BN_CLOCK_CHECK "Let a computer read and set the device's clock over USB at start" OFF)

# For checking, on a device, that the SD card is reliable, and how fast it
# is (checks/storage_check.h describes the check):
#
#   tools/idf -DBN_STORAGE_CHECK=ON build flash    (back to normal: -DBN_STORAGE_CHECK=OFF)
#
# Such a firmware writes to the card at start, and again at each press of
# the Power button. It can be combined with BN_PLANE_CHECK.
option(BN_STORAGE_CHECK "Put the SD card through its paces at start and at each press of Power" OFF)

# For checking, on a device, that books can be read from the card, and how
# fast (checks/book_check.h describes the check):
#
#   tools/idf -DBN_BOOK_CHECK=ON build flash    (back to normal: -DBN_BOOK_CHECK=OFF)
#
# Such a firmware reads every EPUB in /books from end to end at start, and
# again at each press of the Power button. It writes nothing to the card.
# It cannot be combined with BN_STORAGE_CHECK.
option(BN_BOOK_CHECK "Read every book on the SD card at start and at each press of Power" OFF)

# With BN_BOOK_CHECK, a check that takes seconds instead of minutes: it
# opens each book, reads its package and its table of contents, and goes to
# sixteen places in it, and it reads no book through.
#
#   tools/idf -DBN_BOOK_CHECK=ON -DBN_BOOK_CHECK_BRIEF=ON build flash
option(BN_BOOK_CHECK_BRIEF "With BN_BOOK_CHECK: open every book and read none through" OFF)

# For timing, on a device, the line breaker, the hyphenator and the
# paragraph setter, and laying out the text on the card in lines
# (checks/layout_check.h describes the check):
#
#   tools/idf -DBN_LAYOUT_CHECK=ON build flash    (back to normal: -DBN_LAYOUT_CHECK=OFF)
#
# Such a firmware runs the check at start, and again at each press of the
# Power button. It reads /layout/paragraphs.txt, and /layout/hyphenation.bnhy
# if that file exists (otherwise it uses the built-in table for American
# English), and writes nothing to the card. It cannot be combined with
# BN_STORAGE_CHECK, BN_BOOK_CHECK, BN_PAGES_CHECK or BN_IMPORT_CHECK.
option(BN_LAYOUT_CHECK "Time the layout code, and set the text on the SD card, at start and at each press of Power" OFF)

# For timing, on a device, the pages of books: the chapter pager lays out
# every chapter of the bundles in /.biblionaut/bundles on the SD card in pages, in each
# way that a person reading can arrive at a page (checks/pages_check.h
# describes the check):
#
#   tools/idf -DBN_PAGES_CHECK=ON build flash    (back to normal: -DBN_PAGES_CHECK=OFF)
#
# Such a firmware runs the check at start, and again at each press of the
# Power button. A computer makes the bundles (bn-bundle), and the firmware
# writes nothing to the card. It cannot be combined with BN_STORAGE_CHECK,
# BN_BOOK_CHECK, BN_LAYOUT_CHECK or BN_IMPORT_CHECK.
option(BN_PAGES_CHECK "Set the chapters of the bundles on the SD card in pages, and time them, at start and at each press of Power" OFF)

# For importing, on a device, the books on its card: the check makes a
# bundle of every EPUB under /books on the SD card, and imports, times and
# reads back every chapter of it (checks/import_check.h describes the check):
#
#   tools/idf -DBN_IMPORT_CHECK=ON build flash    (back to normal: -DBN_IMPORT_CHECK=OFF)
#
# Such a firmware runs the check at start, and again at each press of the
# Power button. It writes a bundle for each book to the card, in /imported
# or in the folder that BN_IMPORT_CHECK_FOLDER names:
# -DBN_IMPORT_CHECK_FOLDER=/.biblionaut/bundles puts them where the book
# viewer and the pages check look for bundles. It cannot be combined with
# BN_STORAGE_CHECK, BN_BOOK_CHECK, BN_LAYOUT_CHECK or BN_PAGES_CHECK.
option(BN_IMPORT_CHECK "Make a bundle of every book on the SD card and import its chapters, at start and at each press of Power" OFF)
set(BN_IMPORT_CHECK_FOLDER "" CACHE STRING "With BN_IMPORT_CHECK: the folder of the SD card the bundles are made in, if not /imported")

# A firmware that shows the SVG, PNG, JPEG and GIF files in /drawings on the
# SD card in place of the test pattern. It draws a drawing with the SVG
# renderer, and reads, scales and dithers a picture (trials/drawing_viewer.h
# describes how):
#
#   tools/idf -DBN_DRAWING_VIEWER=ON build flash    (back to normal: -DBN_DRAWING_VIEWER=OFF)
#
# Down and Up move from one file to the next. It writes one file to the
# card, in Biblionaut's hidden folder (/.biblionaut/drawing-spool), which holds
# what the current drawing draws. It cannot be combined with
# BN_STORAGE_CHECK, BN_BOOK_CHECK, BN_LAYOUT_CHECK, BN_PAGES_CHECK or
# BN_IMPORT_CHECK. With BN_DRAWING_TOUR as well, it shows every file twice
# by itself, the second time from the cache of what it has shown, to time
# them with nobody at the buttons:
#
#   tools/idf -DBN_DRAWING_VIEWER=ON -DBN_DRAWING_TOUR=ON build flash
option(BN_DRAWING_VIEWER "Show the SVG, PNG, JPEG and GIF files in /drawings on the SD card in place of the test pattern"
       OFF)
option(BN_DRAWING_TOUR "With BN_DRAWING_VIEWER: go round the drawings twice by itself" OFF)

# A firmware that shows a page of two sliders that set nothing, drawn in the
# faces of the fonts image in the fonts partition, in place of the test
# pattern, for trying the controls on a panel (trials/controls_viewer.h
# describes how):
#
#   tools/idf -DBN_CONTROLS_VIEWER=ON build flash    (back to normal: -DBN_CONTROLS_VIEWER=OFF)
#
# Up and Right raise the marked slider, Down and Left lower it, and Confirm
# marks the other; on a touch screen, a finger sets a slider where it
# lands and slides. It does not use the card. It cannot be combined with
# BN_STORAGE_CHECK, BN_BOOK_CHECK, BN_LAYOUT_CHECK, BN_PAGES_CHECK,
# BN_IMPORT_CHECK or BN_DRAWING_VIEWER.
option(BN_CONTROLS_VIEWER "Show a page of sliders drawn in the fonts partition's faces, in place of the test pattern" OFF)

# The firmware for reading books: it shows the books in /books on the SD
# card. It draws reading glyphs from the built-in TrueType files and
# uses the installed UI glyphs for menus and page chrome:
#
#   tools/idf -DBN_BOOK_VIEWER=ON build flash    (back to normal: -DBN_BOOK_VIEWER=OFF)
#
# In a book, Down and Up turn the page, Right and Left go to the next and
# the previous chapter, and Confirm opens the menu, where Back returns to
# the list above or closes the menu. In the library, Down and Up move the
# mark, and Confirm opens the marked book. It needs a card that it can write
# to: it keeps what it makes of each book there, with the reader's places
# and settings, in /.biblionaut (docs/book-viewer.md). It cannot be combined
# with BN_STORAGE_CHECK, BN_BOOK_CHECK, BN_LAYOUT_CHECK, BN_PAGES_CHECK,
# BN_IMPORT_CHECK, BN_DRAWING_VIEWER or BN_CONTROLS_VIEWER. With
# BN_BOOK_TOUR as well, it shows some pages of each book on its own, to
# time them with nobody at the buttons:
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

# The fonts image that `fonts-flash` writes to the fonts partition: a file
# made by `fonts` for a book viewer or `raster-fonts` for a raster viewer
# (docs/fonts.md).
#
#   tools/idf -DBN_FONTS_IMAGE=/a/path/builtin/fonts.bin fonts-flash
#
# Flashing a firmware does not write the image: an image occupies megabytes,
# and stays in the partition from one firmware to the next.
set(BN_FONT_CHECKSUMS "" CACHE FILEPATH "Reading font checksums from the host packer, empty for Noto")
set(BN_FONTS_IMAGE "" CACHE FILEPATH "The fonts image that the target fonts-flash writes to the fonts partition")

# For checking, on a device, the partition for fonts, and what reading it
# costs (main/partition_check.h describes the check):
#
#   tools/idf -DBN_PARTITION_CHECK=ON build flash    (back to normal: -DBN_PARTITION_CHECK=OFF)
#
# Flashing such a build fills the fonts partition with what the check
# expects to find there (14 MB, about a minute over USB), in place of any
# fonts image, which must be flashed again afterwards (fonts-flash).
option(BN_PARTITION_CHECK "Fill the fonts partition with a pattern when flashing, and check it at start" OFF)

# For finding out, on a device, what drawing glyphs from font files costs,
# and what writing to flash costs while the firmware runs
# (main/render_check.h describes the check):
#
#   tools/idf -DBN_RENDER_CHECK=ON "-DBN_RENDER_CHECK_FONTS=/a/Serif.ttf;/a/Sans.otf" build flash
#
# Flashing such a build writes the named font files to the start of the fonts
# partition, in place of any fonts image, which must be flashed again
# afterwards (fonts-flash). The check also writes to the last megabyte of
# that partition.
option(BN_RENDER_CHECK "Draw glyphs from font files in the fonts partition, and write to it, at start" OFF)
set(BN_RENDER_CHECK_FONTS "" CACHE STRING "The font files that the render check draws from, separated by semicolons")
# What the check does, any of these (docs/render-check.md describes each):
# check, the check of each font that `bn-font render-check` makes; sets, all,
# list, spread and profile, the glyph trials; region, a face kept open with
# FreeType's memory in one block of BN_RENDER_CHECK_REGION bytes; writes,
# erasing and writing the last megabyte of the fonts partition. And the sizes
# it draws at, in pixels.
#
#   tools/idf -DBN_RENDER_CHECK=ON "-DBN_RENDER_CHECK_RUNS=sets;profile" "-DBN_RENDER_CHECK_SIZES=30" ... build
set(BN_RENDER_CHECK_RUNS "check;writes" CACHE STRING "What the render check does, separated by semicolons")
set(BN_RENDER_CHECK_SIZES "22;30;38" CACHE STRING "The sizes that the render check draws at, in pixels")
set(BN_RENDER_CHECK_REGION "112640" CACHE STRING "The bytes of the block that the render check's region run gives FreeType")
# The bytes of stack that FreeType's rasterizer works in, in a render check:
# empty for FreeType's own 16384 (third_party/freetype/device.cmake).
set(BN_FREETYPE_RENDER_POOL "" CACHE STRING "The bytes of stack that FreeType's rasterizer works in; empty for FreeType's own")
# A render check can run some of its code from RAM, which shows how much of a
# step's time is the processor fetching that code from flash. The first
# option places the stem alignment there. The second names source files
# of FreeType, each by its name without ".c": "autofit" is the hinter,
# "ftbase" the arithmetic and the outline functions, "smooth" the rasterizer.
# The RAM comes out of the heap.
#
#   tools/idf -DBN_RENDER_CHECK_STEMS_IN_RAM=ON "-DBN_RENDER_CHECK_FREETYPE_IN_RAM=autofit;ftbase" build
option(BN_RENDER_CHECK_STEMS_IN_RAM "Run the render check's stem alignment from RAM" OFF)
set(BN_RENDER_CHECK_FREETYPE_IN_RAM "" CACHE STRING "FreeType source files that the render check runs from RAM")
# The same for single functions of FreeType, each as its source file's name
# and its own, "autofit:af_latin_hints_apply".
set(BN_RENDER_CHECK_FUNCTIONS_IN_RAM "" CACHE STRING "Functions of FreeType that the render check runs from RAM")

# For finding out, on a device, what its battery is used for
# (checks/power_check.h describes the record): a firmware that keeps a
# record on the SD card, in /biblionaut-power, and spends its idle time in
# the named way. `awake` is the firmware as it normally is; `light` sleeps
# between turns of its loop; `clock` lowers its clock instead.
#
#   tools/idf -B "$PWD/build/fw-power-light" -DSDKCONFIG="$PWD/build/fw-power-light/sdkconfig" \
#     -DBN_POWER_CHECK=light build flash
#
# A build directory keeps the switches it was configured with, so build each
# kind in its own directory, as above, and leave the ordinary firmware's
# directory alone. A board's power port may refuse `light` or `clock`
# (docs/power.md).
#
# The check switches the device off when the battery has read under
# BN_POWER_CHECK_STOP_MV millivolts for three minutes in a row. With
# BN_POWER_CHECK_TURN_S, it alternates 15 minutes with no page turns and 15
# minutes with the test pattern's page turned every that many seconds.
# With BN_POWER_CHECK_BUSY, which needs `awake`, a run that measures the
# battery takes less time (docs/battery-calibration.md): on the battery, it
# keeps the processor busy for 25 of every 30 minutes.
set(BN_POWER_CHECK "" CACHE STRING
    "Keep a record of the battery on the SD card, spending idle time as named: awake, light or clock. Empty: no.")
set_property(CACHE BN_POWER_CHECK PROPERTY STRINGS "" awake light clock)
set(BN_POWER_CHECK_STOP_MV "3400" CACHE STRING
    "With BN_POWER_CHECK: the battery voltage, in millivolts, under which the device is switched off.")
set(BN_POWER_CHECK_TURN_S "0" CACHE STRING
    "With BN_POWER_CHECK: seconds between page turns in every other 15 minutes. 0: no page turns.")
option(BN_POWER_CHECK_BUSY "With BN_POWER_CHECK=awake: keep the processor busy for 25 of every 30 minutes on the battery" OFF)

# The board the firmware is built for, which chooses the chip and the
# hardware layer's code (app/firmware/components/bn_hw):
#
#   xteink  the Xteink X4 and X3: one image for both, which detects at start
#           which device it is in (an ESP32-C3). The default.
#   t5      LilyGo's T5 S3 Pro Lite (an ESP32-S3).
#   papers3 M5Stack's PaperS3 (an ESP32-S3).
#   metalio4plus  Metalio's E-Ink 4 Plus (an ESP32-S31).
#   eegoreada4  Eegoread's A4 and A4 Lite: one image for both (an ESP32-S3).
#   metalio4  Metalio's E-Ink 4 (an ESP32-S3).
#
# A board other than xteink is built in its own directory and keeps its
# ESP-IDF settings there (tools/idf --board NAME does both), because ESP-IDF
# keeps one chip's settings in a build and rejects another chip's.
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

# The T5's first light: at start, before the application, it brings up the
# panel's voltages, then frames, then test pictures, one step at a time,
# each on a press of the user key (docs/t5.md, First light). It switches on
# the panel's high voltages: flash it only with its owner watching.
#
# BN_T5_VCOM_MV is the panel's VCOM, in millivolts below 0. Its default is
# the value that the power chip measured on the panel of the T5 this code
# was written on (first light's step 2). A panel's own value is printed on
# its flex, which is inside the case, and LilyGo's code for the board uses
# 1600. A build keeps the value it was first configured with, so a change to
# the default reaches a build directory only if -DBN_T5_VCOM_MV is given or
# the directory is made afresh.
#
#   tools/idf --board t5 -DBN_T5_FIRST_LIGHT=ON build
option(BN_T5_FIRST_LIGHT "T5: first light on the panel, a step at a time, at start" OFF)
# The T5's display driver (docs/t5.md, The panel): without it, the T5's
# panel acts as a controller that is not there, and nothing drives it. It
# switches on the panel's high voltages at every refresh: flash it only with
# its owner watching, until the owner decides otherwise.
#
#   tools/idf --board t5 -DBN_T5_PANEL=ON build
option(BN_T5_PANEL "T5: drive the panel, as the display" OFF)
# The T5's front light at start, a percentage of its full current: 0, the
# default, is off. Holding the key below the panel toggles the light at
# its last nonzero level (docs/t5.md, The light).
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
# The PaperS3's display driver (docs/papers3.md): without it, the PaperS3's
# panel acts as a controller that is not there, and the board holds the
# panel's power off. It switches on the panel's high voltages at every
# refresh: flash it only with its owner watching, until the owner decides
# otherwise.
#
#   tools/idf --board papers3 -DBN_PAPERS3_PANEL=ON build
option(BN_PAPERS3_PANEL "PaperS3: drive the panel, as the display" OFF)
if(BN_PAPERS3_PANEL AND NOT BN_BOARD STREQUAL "papers3")
  message(FATAL_ERROR "BN_PAPERS3_PANEL is for the PaperS3 (BN_BOARD=papers3) alone")
endif()
# The Metalio E-Ink 4 Plus's display driver (docs/metalio4plus.md): without
# it, the panel acts as a controller that is not there, and the board keeps
# the TPS65185 asleep. It wakes the TPS65185 and brings the panel's high
# voltages up at every refresh: flash it only with its owner watching, until
# the owner decides otherwise.
#
#   tools/idf --board metalio4plus -DBN_METALIO4PLUS_PANEL=ON build
option(BN_METALIO4PLUS_PANEL "Metalio E-Ink 4 Plus: drive the panel, as the display" OFF)
if(BN_METALIO4PLUS_PANEL AND NOT BN_BOARD STREQUAL "metalio4plus")
  message(FATAL_ERROR "BN_METALIO4PLUS_PANEL is for the Metalio E-Ink 4 Plus (BN_BOARD=metalio4plus) alone")
endif()
# Whether the device has a front light. Metalio sells the E-Ink 4 Plus with one
# and without, and the firmware cannot tell which it runs on
# (docs/metalio4plus.md, The front light). For a device without one:
#
#   tools/idf --board metalio4plus -DBN_METALIO4PLUS_LIGHT=OFF build
option(BN_METALIO4PLUS_LIGHT "Metalio E-Ink 4 Plus: the device has a front light" ON)
if(NOT BN_METALIO4PLUS_LIGHT AND NOT BN_BOARD STREQUAL "metalio4plus")
  message(FATAL_ERROR "BN_METALIO4PLUS_LIGHT is for the Metalio E-Ink 4 Plus (BN_BOARD=metalio4plus) alone")
endif()
# The measurement of that panel's VCOM (docs/metalio4plus.md, Measuring
# VCOM): at start, before the application, once a volume key is pressed. It
# switches on the panel's high voltages: flash it only with its owner
# watching.
#
#   tools/idf --board metalio4plus -DBN_METALIO4PLUS_MEASURE_VCOM=ON build
#
# BN_METALIO4PLUS_VCOM_MV is the VCOM that the display driver sets, in
# millivolts below 0. Its default is the maker's value. As with
# BN_T5_VCOM_MV, a build directory keeps the value it was first configured
# with.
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

# The settings: those for every chip, then power management's. The book viewer
# lets every device but the X3 sleep lightly while it waits for a press or a
# touch, and every firmware has the settings, not only the book viewer's, so
# that one build directory serves all of a board's firmwares. After each file
# it is given, ESP-IDF reads the chip's own settings from the file of the same
# name with the chip's name appended, such as sdkconfig.defaults.esp32s3, where
# one exists.
set(SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults" "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.power")

if(BN_PICTURE_JOB_CHECK OR BN_IMPORT_JOB_CHECK)
  list(APPEND SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.jobs")
endif()

# Build only what main needs (directly or indirectly), not every ESP-IDF
# component. Keeps WiFi, TLS and the rest out of the build entirely.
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
# Ordinary readers shape text and select book fonts. Keep the isolated
# font comparisons on their original built-in faces.
# Drop the old opt-in from existing builds so the size check sees the same
# switches as a fresh viewer build.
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

# ESP-IDF made this build's settings (sdkconfig) from the defaults the first
# time it built here, and keeps them: it ignores a change to the defaults, or
# a different version of ESP-IDF, until the file is deleted. So the build
# stops when the settings differ from what the defaults specify.
idf_build_get_property(bn_python PYTHON)
idf_build_get_property(bn_sdkconfig SDKCONFIG)
idf_build_get_property(bn_sdkconfig_defaults_given SDKCONFIG_DEFAULTS)
# Every file of settings, in the order ESP-IDF reads them: each one given,
# then the chip's own beside it.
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
# section flags, libc selection) but none of its include directories.
idf_build_get_property(bn_idf_compile_options COMPILE_OPTIONS GENERATOR_EXPRESSION)
idf_build_get_property(bn_idf_cxx_compile_options CXX_COMPILE_OPTIONS GENERATOR_EXPRESSION)
idf_build_get_property(bn_idf_c_compile_options C_COMPILE_OPTIONS GENERATOR_EXPRESSION)
add_compile_options("${bn_idf_compile_options}")
add_cxx_compile_options("${bn_idf_cxx_compile_options}")
# For the one thing among them that is C: expat (third_party/expat).
add_c_compile_options("${bn_idf_c_compile_options}")

# ESP-IDF's flags already include -Werror (with a few exceptions), so the
# parts do not add their own here.
set(BN_WERROR OFF)
include(BnVersion)
include(BnOptions)
include(BnParts)

# The device hardware layer is an ESP-IDF component; this gives it the name
# that the parts link against.
add_library(bn_hw INTERFACE)
target_link_libraries(bn_hw INTERFACE idf::bn_hw)

# bn-hyphen generates the table of American English's hyphenation patterns
# during the build (third_party/hyph-en-us). bn-hyphen is a program for the
# computer doing the build, not for the device, so this file compiles it a
# second time with that computer's own C and C++ compilers. The host build's
# CMake files do this, in a separate build that makes bn-hyphen and nothing
# else, under this build's directory. That build uses the files this build
# downloads, and downloads nothing itself.
set(bn_host_tools "${CMAKE_BINARY_DIR}/host-tools")
set(BN_HYPHEN "${bn_host_tools}/tools/hyphen/bn-hyphen")
set(BN_HYPHEN_DEPENDS bn_host_tools)
bn_add_portable_parts("${CMAKE_BINARY_DIR}/bn")

if(BN_PARAGRAPH_CHECK AND (NOT BN_BOARD STREQUAL "xteink" OR NOT EXISTS "${BN_PARAGRAPH_CHECK}" OR
                           BN_GLYPH_TRIAL OR BN_PARTITION_CHECK OR BN_RENDER_CHECK OR BN_BOOK_VIEWER))
  message(FATAL_ERROR "BN_PARAGRAPH_CHECK needs a host paragraph.bin and a standalone X4 build.")
endif()
# The check replaces app_main.cpp, which runs these, so they would do nothing.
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
# The render benchmark needs its outline code in the main IDF component
# so linker fragments can place it in RAM. It builds those files there.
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
# Nothing is installed from that build; this only stops CMake from asking
# where the installed files would go.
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
  # Built every time, so that a change to bn-hyphen's sources takes effect.
  # When nothing has changed, the build takes a moment.
  BUILD_ALWAYS ON
  BUILD_BYPRODUCTS "${BN_HYPHEN}"
  INSTALL_COMMAND "")

# The partition check's pattern for the fonts partition, generated at the
# size that the partition table assigns it. `flash` writes it to the
# partition along with everything else.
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

# The render check's fonts, packed as the check reads them from the start of
# the fonts partition. `flash` writes them to the partition along with
# everything else.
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

# `fonts-flash`: writes the fonts image to the fonts partition, and nothing
# else. It flashes a copy made when the target is built, so that the build
# rejects an image too large for the partition, instead of the problem
# showing up on the device.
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
    # Check the selected pair before either flash action can reset the board.
    add_dependencies(flash bn_fonts_image)
    add_dependencies(app-flash bn_fonts_image)

    # Install a changed pair in one reset on an existing reader.
    idf_build_get_property(bn_app_bin PROJECT_BIN)
    esptool_py_custom_target(reader-flash reader "app;bn_fonts_image")
    esptool_py_flash_to_partition(reader-flash factory "${CMAKE_BINARY_DIR}/${bn_app_bin}")
    esptool_py_flash_to_partition(reader-flash fonts "${bn_fonts_image}")
  endif()
endif()

# Keep a copy of every firmware's ELF file, named by its SHA-256. A crash
# report carries the start of that hash, so tools/bn-symbolize can find the
# exact build a report came from, however many builds ago it was flashed.
idf_build_get_property(bn_elf EXECUTABLE)
idf_build_get_property(bn_python PYTHON)
add_custom_command(TARGET ${bn_elf} POST_BUILD
  COMMAND ${bn_python} "${BN_ROOT}/tools/bn-symbolize" --archive "$<TARGET_FILE:${bn_elf}>" --label
          "${BN_VERSION_STRING}"
  VERBATIM)

# biblionaut-notices.txt, beside the firmware: the copyright notices and the
# license texts of what the firmware and its bootloader hold, which have to go
# with a firmware that is given to anyone. The script reads both programs'
# linker maps, and fails the build if a linked file has no notice.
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

# The portable parts use the C and C++ runtime libraries. Declaring that, for
# linking only, puts the parts ahead of those libraries on the link line.
# Left undeclared they come last, and a library function that only they call
# is not found.
target_link_libraries(bn_core INTERFACE "$<LINK_ONLY:idf::cxx>" "$<LINK_ONLY:idf::esp_libc>")
