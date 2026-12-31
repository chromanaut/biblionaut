# Firmware entry point: app_main().
#
# esp_partition, esp_timer and spi_flash are for the partition check
# (BN_PARTITION_CHECK below). They are listed whether or not the check is
# built, because ESP-IDF resolves what a component requires before the
# project's options are known, and every firmware has those three anyway.
# esp_driver_gptimer and soc are listed for the render check (BN_RENDER_CHECK
# below) on the same grounds. The check also reads a register of the RISC-V
# processor through ESP-IDF's riscv component, which is not listed: only a
# board with such a processor has that component, and ESP-IDF gives it to
# every component of that board's build.
#
# A render check can run some of its code from RAM, to measure how much of a
# step's time is the processor fetching code from flash (see
# BN_RENDER_CHECK_STEMS_IN_RAM, BN_RENDER_CHECK_FREETYPE_IN_RAM and
# BN_RENDER_CHECK_FUNCTIONS_IN_RAM in the project file). A linker fragment written here names the object files of
# this component whose code and constants the linker places in RAM.
set(bn_main_fragments "")
if(NOT CMAKE_BUILD_EARLY_EXPANSION AND (BN_RENDER_CHECK_STEMS_IN_RAM OR BN_RENDER_CHECK_FREETYPE_IN_RAM
                                         OR BN_RENDER_CHECK_FUNCTIONS_IN_RAM))
  set(bn_ram_entries "")
  if(BN_RENDER_CHECK_STEMS_IN_RAM)
    string(APPEND bn_ram_entries "    stems (noflash)\n")
  endif()
  foreach(bn_ram_part IN LISTS BN_RENDER_CHECK_FREETYPE_IN_RAM)
    string(APPEND bn_ram_entries "    ${bn_ram_part} (noflash)\n")
  endforeach()
  foreach(bn_ram_function IN LISTS BN_RENDER_CHECK_FUNCTIONS_IN_RAM)
    string(APPEND bn_ram_entries "    ${bn_ram_function} (noflash)\n")
  endforeach()
  file(WRITE "${CMAKE_BINARY_DIR}/render_check_ram.lf"
       "[mapping:bn_render_check_ram]\narchive: libmain.a\nentries:\n${bn_ram_entries}")
  set(bn_main_fragments LDFRAGMENTS "${CMAKE_BINARY_DIR}/render_check_ram.lf")
endif()
set(bn_entry app_main.cpp)
if(BN_IMPORT_JOB_CHECK)
  set(bn_entry import_job_check.cpp)
endif()
if(BN_PICTURE_JOB_CHECK)
  set(bn_entry picture_job_check.cpp)
endif()
if(BN_PARAGRAPH_CHECK)
  set(bn_entry paragraph_check.cpp)
endif()
idf_component_register(
  SRCS "${bn_entry}"
  PRIV_REQUIRES bn_hw esp_driver_gptimer esp_driver_usb_serial_jtag esp_partition esp_rom esp_system esp_timer freertos
                soc spi_flash
  ${bn_main_fragments})

# The project defines bn_checks, bn_reader, bn_core and bn_core_runtime after
# it registers the components. CMake resolves the names when it generates
# the build. bn_checks and bn_reader pass on the libraries whose headers the
# checks and the viewers include, which app_main.cpp needs for its limit on
# the objects that the application allocates whole.
target_link_libraries(${COMPONENT_LIB} PRIVATE bn_checks bn_reader bn_core)
# The IDF component does not inherit the libraries' private bn_options.
# Give its trace producers the same level as the reader.
if(DEFINED BN_TRACE_LEVEL AND NOT BN_TRACE_LEVEL STREQUAL "")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_TRACE_LEVEL=${BN_TRACE_LEVEL})
endif()
# What both entry points share (app/include), included as "app/<file>.h".
target_include_directories(${COMPONENT_LIB} PRIVATE "${BN_ROOT}/app/include")

# The operator new / delete replacements go into this component as objects,
# and app_main() references them, so they are always part of the image.
target_sources(${COMPONENT_LIB} PRIVATE $<TARGET_OBJECTS:bn_core_runtime>)

if(BN_IMPORT_JOB_CHECK)
  foreach(sample IN ITEMS "pg11;alice" "pg22367;kafka" "pg2229;faust")
    list(GET sample 0 book)
    list(GET sample 1 name)
    configure_file("${BN_ROOT}/corpus/gutenberg/${book}-images-3.epub" "${CMAKE_BINARY_DIR}/${name}.epub" COPYONLY)
    target_add_binary_data(${COMPONENT_LIB} "${CMAKE_BINARY_DIR}/${name}.epub" BINARY)
  endforeach()
endif()

if(BN_PICTURE_JOB_CHECK)
  # Two real covers, including the exact compressed bytes the reader sees.
  foreach(sample IN ITEMS "pg11-images-3.epub;7981341119032183217_cover.jpg;sample.jpg"
                          "pg1012-images-3.epub;963563647449578519_1012-cover.png;sample.png")
    list(GET sample 0 book)
    list(GET sample 1 entry)
    list(GET sample 2 image)
    set(archive "${BN_ROOT}/corpus/gutenberg/${book}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${archive}")
    file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${CMAKE_BINARY_DIR}/covers" PATTERNS "OEBPS/${entry}")
    configure_file("${CMAKE_BINARY_DIR}/covers/OEBPS/${entry}" "${CMAKE_BINARY_DIR}/${image}" COPYONLY)
    target_add_binary_data(${COMPONENT_LIB} "${CMAKE_BINARY_DIR}/${image}" BINARY)
  endforeach()
endif()

# A firmware that times paragraph preparation and does nothing else (see
# BN_PARAGRAPH_CHECK in the project file).
if(BN_PARAGRAPH_CHECK)
  message(WARNING "This firmware times paragraph preparation and does not start the reader. "
                  "Configure with -DBN_PARAGRAPH_CHECK= for a normal build.")
  configure_file("${BN_PARAGRAPH_CHECK}" "${CMAKE_BINARY_DIR}/paragraph.bin" COPYONLY)
  target_add_binary_data(${COMPONENT_LIB} "${CMAKE_BINARY_DIR}/paragraph.bin" BINARY)
  target_sources(${COMPONENT_LIB} PRIVATE
    "${BN_ROOT}/tools/font/paragraph_trial.cpp"
    "${BN_ROOT}/tools/font/build.cpp"
    "${BN_ROOT}/tools/font/metric_cache.cpp"
    "${BN_ROOT}/tools/font/glyph.cpp"
    "${BN_ROOT}/tools/font/stems.cpp")
  target_include_directories(${COMPONENT_LIB} PRIVATE "${BN_ROOT}/tools")
  target_link_libraries(${COMPONENT_LIB} PRIVATE bn_freetype_device bn_draw bn_layout)
endif()

# A firmware that crashes on purpose (see BN_CRASH_TEST in the project file).
# Only such a build compiles its code, crash_test.cpp.
if(BN_CRASH_TEST)
  set(bn_crash_kinds fault abort oom stack hang)
  list(FIND bn_crash_kinds "${BN_CRASH_TEST}" bn_crash_kind)
  if(bn_crash_kind EQUAL -1)
    message(FATAL_ERROR "BN_CRASH_TEST must be one of: ${bn_crash_kinds} (or empty), not '${BN_CRASH_TEST}'")
  endif()
  message(WARNING "This firmware will crash on purpose (${BN_CRASH_TEST}) ten seconds after it starts. "
                  "Configure with -DBN_CRASH_TEST= for a normal build.")
  target_sources(${COMPONENT_LIB} PRIVATE crash_test.cpp)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE
    BN_CRASH_TEST=${bn_crash_kind} "BN_CRASH_TEST_NAME=\"${BN_CRASH_TEST}\"")
endif()

# A firmware that checks the panel's planes (see BN_PLANE_CHECK in the
# project file).
if(BN_PLANE_CHECK)
  message(WARNING "This firmware reads the panel's planes back whenever it comes to rest. "
                  "Configure with -DBN_PLANE_CHECK=OFF for a normal build.")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_PLANE_CHECK=1)
endif()

# A firmware that checks the SD card (see BN_STORAGE_CHECK in the project
# file).
if(BN_STORAGE_CHECK)
  message(WARNING "This firmware writes to the SD card at start and at each press of Power. "
                  "Configure with -DBN_STORAGE_CHECK=OFF for a normal build.")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_STORAGE_CHECK=1)
endif()

# A firmware that reads the books on the SD card (see BN_BOOK_CHECK in the
# project file).
if(BN_BOOK_CHECK)
  if(BN_STORAGE_CHECK)
    message(FATAL_ERROR "BN_BOOK_CHECK and BN_STORAGE_CHECK would get in each other's way on the card: "
                        "configure with one of them OFF.")
  endif()
  message(WARNING "This firmware reads every book on the SD card at start and at each press of Power. "
                  "Configure with -DBN_BOOK_CHECK=OFF for a normal build.")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_BOOK_CHECK=1)
  if(BN_BOOK_CHECK_BRIEF)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_BOOK_CHECK_BRIEF=1)
  endif()
elseif(BN_BOOK_CHECK_BRIEF)
  message(FATAL_ERROR "BN_BOOK_CHECK_BRIEF is a kind of book check: configure with -DBN_BOOK_CHECK=ON as well, "
                      "or with -DBN_BOOK_CHECK_BRIEF=OFF.")
endif()

# A firmware that times the layout code (see BN_LAYOUT_CHECK in the project
# file).
if(BN_LAYOUT_CHECK)
  if(BN_STORAGE_CHECK OR BN_BOOK_CHECK)
    message(FATAL_ERROR "BN_LAYOUT_CHECK would be timed while BN_STORAGE_CHECK or BN_BOOK_CHECK took the card's "
                        "time: configure with the others OFF.")
  endif()
  message(WARNING "This firmware times the layout code at start and at each press of Power. "
                  "Configure with -DBN_LAYOUT_CHECK=OFF for a normal build.")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_LAYOUT_CHECK=1)
endif()

# A firmware that times the pages of the bundles on the SD card (see
# BN_PAGES_CHECK in the project file).
if(BN_PAGES_CHECK)
  if(BN_STORAGE_CHECK OR BN_BOOK_CHECK OR BN_LAYOUT_CHECK)
    message(FATAL_ERROR "BN_PAGES_CHECK would be timed while another check took the card's time, or the "
                        "processor's: configure with BN_STORAGE_CHECK, BN_BOOK_CHECK and BN_LAYOUT_CHECK OFF.")
  endif()
  message(WARNING "This firmware sets the bundles in /.biblionaut/bundles on the SD card in pages at start and at each press of "
                  "Power. Configure with -DBN_PAGES_CHECK=OFF for a normal build.")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_PAGES_CHECK=1)
endif()

# A firmware that imports the books on the SD card (see BN_IMPORT_CHECK in
# the project file).
if(BN_IMPORT_CHECK)
  if(BN_STORAGE_CHECK OR BN_BOOK_CHECK OR BN_LAYOUT_CHECK OR BN_PAGES_CHECK)
    message(FATAL_ERROR "BN_IMPORT_CHECK would be timed while another check took the card's time, or the "
                        "processor's: configure with BN_STORAGE_CHECK, BN_BOOK_CHECK, BN_LAYOUT_CHECK and "
                        "BN_PAGES_CHECK OFF.")
  endif()
  message(WARNING "This firmware makes a bundle of every book under /books on the SD card, and writes it to the "
                  "card, at start and at each press of Power. Configure with -DBN_IMPORT_CHECK=OFF for a normal "
                  "build.")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_IMPORT_CHECK=1
                                                      BN_IMPORT_CHECK_FOLDER="${BN_IMPORT_CHECK_FOLDER}")
elseif(BN_IMPORT_CHECK_FOLDER)
  message(FATAL_ERROR "BN_IMPORT_CHECK_FOLDER says where the import check makes its bundles: configure with "
                      "-DBN_IMPORT_CHECK=ON as well, or with -DBN_IMPORT_CHECK_FOLDER= for none.")
endif()

# A firmware that shows the drawings on the SD card (see BN_DRAWING_VIEWER
# in the project file).
if(BN_DRAWING_VIEWER)
  if(BN_STORAGE_CHECK OR BN_BOOK_CHECK OR BN_LAYOUT_CHECK OR BN_PAGES_CHECK OR BN_IMPORT_CHECK)
    message(FATAL_ERROR "BN_DRAWING_VIEWER would take the card's time with the checks: configure with them OFF.")
  endif()
  message(WARNING "This firmware shows the SVG, PNG and JPEG files in /drawings on the SD card in place of the test pattern. "
                  "Configure with -DBN_DRAWING_VIEWER=OFF for a normal build.")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_DRAWING_VIEWER=1)
  if(BN_DRAWING_TOUR)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_DRAWING_TOUR=1)
  endif()
elseif(BN_DRAWING_TOUR)
  message(FATAL_ERROR "BN_DRAWING_TOUR goes round the drawing viewer's drawings: configure with BN_DRAWING_VIEWER ON.")
endif()

# A firmware that shows the text on the SD card in the fonts partition's
# faces (see BN_TEXT_VIEWER in the project file).
if(BN_TEXT_VIEWER)
  if(BN_STORAGE_CHECK OR BN_BOOK_CHECK OR BN_LAYOUT_CHECK OR BN_PAGES_CHECK OR BN_IMPORT_CHECK OR BN_DRAWING_VIEWER)
    message(FATAL_ERROR "BN_TEXT_VIEWER takes the panel, and the card's time with the checks: configure with the "
                        "checks and BN_DRAWING_VIEWER OFF.")
  endif()
  message(WARNING "This firmware shows the text of /layout/paragraphs.txt on the SD card in place of the test pattern. "
                  "Configure with -DBN_TEXT_VIEWER=OFF for a normal build.")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_TEXT_VIEWER=1)
  if(BN_TEXT_TOUR)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_TEXT_TOUR=1)
  endif()
elseif(BN_TEXT_TOUR)
  message(FATAL_ERROR "BN_TEXT_TOUR goes through the text viewer's text: configure with BN_TEXT_VIEWER ON.")
endif()

# A firmware that shows a page of sliders in the fonts partition's faces
# (see BN_CONTROLS_VIEWER in the project file).
if(BN_CONTROLS_VIEWER)
  if(BN_STORAGE_CHECK OR BN_BOOK_CHECK OR BN_LAYOUT_CHECK OR BN_PAGES_CHECK OR BN_IMPORT_CHECK OR BN_DRAWING_VIEWER OR
     BN_TEXT_VIEWER)
    message(FATAL_ERROR "BN_CONTROLS_VIEWER takes the panel: configure with the checks, BN_DRAWING_VIEWER and "
                        "BN_TEXT_VIEWER OFF.")
  endif()
  message(WARNING "This firmware shows a page of sliders that set nothing in place of the test pattern. "
                  "Configure with -DBN_CONTROLS_VIEWER=OFF for a normal build.")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_CONTROLS_VIEWER=1)
endif()

# A firmware that shows the books in the bundles on the SD card in the
# fonts partition's faces (see BN_BOOK_VIEWER in the project file).
if(BN_BOOK_VIEWER)
  if(BN_STORAGE_CHECK OR BN_BOOK_CHECK OR BN_LAYOUT_CHECK OR BN_PAGES_CHECK OR BN_IMPORT_CHECK OR BN_DRAWING_VIEWER OR
     BN_TEXT_VIEWER OR BN_CONTROLS_VIEWER)
    message(FATAL_ERROR "BN_BOOK_VIEWER takes the panel, and the card's time with the checks: configure with the "
                        "checks, BN_DRAWING_VIEWER, BN_TEXT_VIEWER and BN_CONTROLS_VIEWER OFF.")
  endif()
  message(WARNING "This firmware shows the books in /books on the SD card in place of the test pattern. "
                  "Configure with -DBN_BOOK_VIEWER=OFF for a normal build.")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_BOOK_VIEWER=1)
  if(BN_BOOK_RESPONSIVENESS)
    target_sources(${COMPONENT_LIB} PRIVATE responsiveness.cpp)
  endif()
  if(BN_GLYPH_TRIAL OR BN_LIVE_FONTS)
    target_sources(${COMPONENT_LIB} PRIVATE glyph_trial.cpp "${BN_ROOT}/tools/font/glyph.cpp"
                   "${BN_ROOT}/tools/font/stems.cpp")
    target_include_directories(${COMPONENT_LIB} PRIVATE "${BN_ROOT}/tools")
    target_link_libraries(${COMPONENT_LIB} PRIVATE bn_freetype_device bn_draw)
    if(BN_READER_PLAN OR BN_BUILTIN_FONTS OR BN_LIVE_FONTS)
      if(BN_BUILTIN_FONTS OR BN_LIVE_FONTS)
        target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_BUILTIN_FONTS=1)
      else()
        configure_file("${BN_READER_PLAN}" "${CMAKE_BINARY_DIR}/serif.plan" COPYONLY)
        target_add_binary_data(${COMPONENT_LIB} "${CMAKE_BINARY_DIR}/serif.plan" BINARY)
      endif()
      target_sources(${COMPONENT_LIB} PRIVATE "${BN_ROOT}/tools/font/build.cpp"
        "${BN_ROOT}/tools/font/metric_cache.cpp" "${BN_ROOT}/tools/font/reader_measure.cpp")
      if(BN_LIVE_FONTS)
        # Share the renderer without embedding a fixture or running a tour.
        target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_RUNTIME_BOOK=1 BN_RUNTIME_MIXED=1 BN_RUNTIME_SIZES=1)
      endif()
      if(BN_RUNTIME_BOOK OR BN_LIVE_FONTS)
        target_sources(${COMPONENT_LIB} PRIVATE "${BN_ROOT}/tools/font/runtime_face.cpp"
          "${BN_ROOT}/tools/font/card_glyphs.cpp"
          "${BN_ROOT}/tools/font/glyph_cache.cpp")
      endif()
      if(BN_RUNTIME_BOOK OR BN_READER_BOOK)
        if(BN_RUNTIME_BOOK)
          set(trial_book "${BN_RUNTIME_BOOK}")
        else()
          set(trial_book "${BN_READER_BOOK}")
        endif()
        configure_file("${trial_book}" "${CMAKE_BINARY_DIR}/reader.epub" COPYONLY)
        target_add_binary_data(${COMPONENT_LIB} "${CMAKE_BINARY_DIR}/reader.epub" BINARY)
        target_sources(${COMPONENT_LIB} PRIVATE picture_trial.cpp)
      endif()
      if(BN_READER_SEED)
        configure_file("${BN_READER_SEED}" "${CMAKE_BINARY_DIR}/serif.seed" COPYONLY)
        target_add_binary_data(${COMPONENT_LIB} "${CMAKE_BINARY_DIR}/serif.seed" BINARY)
        target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_READER_SEED=1)
      endif()
      target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_READER_PLAN=1)
    endif()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_GLYPH_TRIAL=1)
  endif()
  if(BN_BOOK_TOUR)
    target_sources(${COMPONENT_LIB} PRIVATE tour_command.cpp)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_BOOK_TOUR=1)
  endif()
elseif(BN_BOOK_TOUR)
  message(FATAL_ERROR "BN_BOOK_TOUR goes through the book viewer's books: configure with BN_BOOK_VIEWER ON.")
endif()

# A firmware that checks, at start, that the panel accepts windows narrower
# than whole rows (see BN_WINDOW_CHECK in the project file). Only such a
# build compiles its code, window_check.cpp.
if(BN_WINDOW_CHECK)
  message(WARNING "This firmware writes the panel through windows at start, and checks what it holds. "
                  "Configure with -DBN_WINDOW_CHECK=OFF for a normal build.")
  target_sources(${COMPONENT_LIB} PRIVATE window_check.cpp)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_WINDOW_CHECK=1)
endif()

# A firmware whose clock a computer can read and set at start (see
# BN_CLOCK_CHECK in the project file). Only such a build compiles its code,
# clock_check.cpp.
if(BN_CLOCK_CHECK)
  message(WARNING "This firmware waits at start for a computer to read or set its clock. "
                  "Configure with -DBN_CLOCK_CHECK=OFF for a normal build.")
  target_sources(${COMPONENT_LIB} PRIVATE clock_check.cpp)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_CLOCK_CHECK=1)
endif()

# A firmware that shows a picture in the panel's grays at start (see
# BN_GRAY_CHECK in the project file). Only such a build compiles its code,
# gray_check.cpp.
if(BN_GRAY_CHECK)
  message(WARNING "This firmware shows a picture in grays at start, in stages, for about two minutes. "
                  "Configure with -DBN_GRAY_CHECK=OFF for a normal build.")
  target_sources(${COMPONENT_LIB} PRIVATE gray_check.cpp)
  target_link_libraries(${COMPONENT_LIB} PRIVATE bn_draw)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_GRAY_CHECK=1)
endif()

# A firmware that checks the fonts partition at start (see
# BN_PARTITION_CHECK in the project file). Only such a build compiles its
# code, partition_check.cpp.
if(BN_PARTITION_CHECK)
  message(WARNING "This firmware checks the fonts partition at start. Flashing it fills that partition with a "
                  "pattern, in place of any fonts image. Configure with -DBN_PARTITION_CHECK=OFF for a normal "
                  "build, and flash the fonts image again (fonts-flash).")
  target_sources(${COMPONENT_LIB} PRIVATE partition_check.cpp)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_PARTITION_CHECK=1)
endif()

# A firmware that draws glyphs from font files and writes to flash at start
# (see BN_RENDER_CHECK in the project file). Only such a build compiles its
# code: render_check.cpp, the check itself and the glyph drawing it shares
# with bn-font (tools/font), and FreeType (third_party/freetype/device.cmake).
if(BN_RENDER_CHECK)
  message(WARNING "This firmware draws glyphs from font files and writes to the fonts partition at start. Flashing "
                  "it writes those font files to that partition, in place of any fonts image. Configure with "
                  "-DBN_RENDER_CHECK=OFF for a normal build, and flash the fonts image again (fonts-flash).")
  target_sources(${COMPONENT_LIB} PRIVATE
    render_check.cpp
    "${BN_ROOT}/tools/font/glyph.cpp"
    "${BN_ROOT}/tools/font/glyph_trials.cpp"
    "${BN_ROOT}/tools/font/render_check.cpp"
    "${BN_ROOT}/tools/font/resident_face.cpp"
    "${BN_ROOT}/tools/font/stems.cpp")
  target_include_directories(${COMPONENT_LIB} PRIVATE "${BN_ROOT}/tools")
  target_link_libraries(${COMPONENT_LIB} PRIVATE bn_freetype_device bn_draw)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_RENDER_CHECK=1)
  set(bn_render_kinds check sets all list spread profile region writes)
  foreach(bn_render_run IN LISTS BN_RENDER_CHECK_RUNS)
    if(NOT bn_render_run IN_LIST bn_render_kinds)
      message(FATAL_ERROR "BN_RENDER_CHECK_RUNS names '${bn_render_run}', which is none of: ${bn_render_kinds}")
    endif()
  endforeach()
  foreach(bn_render_kind IN LISTS bn_render_kinds)
    string(TOUPPER "${bn_render_kind}" bn_render_name)
    if(bn_render_kind IN_LIST BN_RENDER_CHECK_RUNS)
      target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_RENDER_CHECK_RUN_${bn_render_name}=1)
    else()
      target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_RENDER_CHECK_RUN_${bn_render_name}=0)
    endif()
  endforeach()
  if(NOT BN_RENDER_CHECK_SIZES)
    message(FATAL_ERROR "BN_RENDER_CHECK_SIZES names no size: give the sizes in pixels, such as 22;30;38")
  endif()
  foreach(bn_render_size IN LISTS BN_RENDER_CHECK_SIZES)
    if(NOT bn_render_size MATCHES "^[1-9][0-9]?[0-9]?$" OR bn_render_size GREATER 255)
      message(FATAL_ERROR "BN_RENDER_CHECK_SIZES names '${bn_render_size}', which is not a size from 1 to 255")
    endif()
  endforeach()
  if(NOT BN_RENDER_CHECK_REGION MATCHES "^[1-9][0-9]*$")
    message(FATAL_ERROR "BN_RENDER_CHECK_REGION is '${BN_RENDER_CHECK_REGION}': give a number of bytes")
  endif()
  target_compile_definitions(${COMPONENT_LIB} PRIVATE "BN_RENDER_CHECK_REGION=${BN_RENDER_CHECK_REGION}")
  list(JOIN BN_RENDER_CHECK_SIZES "," bn_render_sizes)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE "BN_RENDER_CHECK_SIZES=${bn_render_sizes}")
endif()

# A firmware that keeps a record of the battery (see BN_POWER_CHECK in the
# project file).
if(BN_POWER_CHECK)
  set(bn_power_kinds awake light clock)
  list(FIND bn_power_kinds "${BN_POWER_CHECK}" bn_power_kind)
  if(bn_power_kind EQUAL -1)
    message(FATAL_ERROR "BN_POWER_CHECK must be one of: ${bn_power_kinds} (or empty), not '${BN_POWER_CHECK}'")
  endif()
  if(NOT BN_POWER_CHECK_STOP_MV MATCHES "^[0-9]+$")
    message(FATAL_ERROR "BN_POWER_CHECK_STOP_MV must be a number of millivolts, not '${BN_POWER_CHECK_STOP_MV}'")
  endif()
  if(NOT BN_POWER_CHECK_TURN_S MATCHES "^[0-9]+$")
    message(FATAL_ERROR "BN_POWER_CHECK_TURN_S must be a number of seconds, not '${BN_POWER_CHECK_TURN_S}'")
  endif()
  if(BN_POWER_CHECK_BUSY AND NOT (BN_POWER_CHECK STREQUAL "awake" AND BN_POWER_CHECK_TURN_S EQUAL 0))
    message(FATAL_ERROR "BN_POWER_CHECK_BUSY drains the battery faster at a load that it alternates itself: configure "
                        "with BN_POWER_CHECK=awake and BN_POWER_CHECK_TURN_S=0.")
  endif()
  if(BN_DRAWING_VIEWER OR BN_TEXT_VIEWER OR BN_CONTROLS_VIEWER OR BN_BOOK_VIEWER)
    message(FATAL_ERROR "BN_POWER_CHECK records the test pattern's refreshes, and a viewer takes the test pattern's "
                        "place: configure with BN_DRAWING_VIEWER, BN_TEXT_VIEWER, BN_CONTROLS_VIEWER and "
                        "BN_BOOK_VIEWER OFF.")
  endif()
  message(WARNING "This firmware keeps a record of the battery in /biblionaut-power on the SD card, and switches "
                  "the device off under ${BN_POWER_CHECK_STOP_MV} mV. Configure with -DBN_POWER_CHECK= for a "
                  "normal build.")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE
    BN_POWER_CHECK=${bn_power_kind} "BN_POWER_CHECK_NAME=\"${BN_POWER_CHECK}\""
    BN_POWER_CHECK_STOP_MV=${BN_POWER_CHECK_STOP_MV} BN_POWER_CHECK_TURN_S=${BN_POWER_CHECK_TURN_S})
  if(BN_POWER_CHECK_BUSY)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_POWER_CHECK_BUSY)
  endif()
endif()
