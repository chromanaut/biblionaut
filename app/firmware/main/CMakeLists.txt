# The component with the firmware's entry point, app_main(). The project file
# (app/firmware/CMakeLists.txt) explains the switches.
#
# PRIV_REQUIRES lists every component that the code of any switch needs, such as
# esp_driver_gptimer for the render check, because ESP-IDF resolves the list
# before it knows the project's options. The render check also uses ESP-IDF's
# riscv component. Do not list riscv: only a board with a RISC-V processor has
# that component, and ESP-IDF gives it to every component of such a build.
#
# For the switches that run the render check's code from RAM
# (BN_RENDER_CHECK_STEMS_IN_RAM and the two after it), this file writes a linker
# fragment. The fragment names the object files and functions of this component
# whose code and constants the linker places in RAM.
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
if(BN_SHAPING_CHECK)
  set(bn_entry shaping_check.cpp)
endif()
idf_component_register(
  SRCS "${bn_entry}"
  PRIV_REQUIRES bn_hw esp_driver_gptimer esp_driver_usb_serial_jtag esp_partition esp_rom esp_system esp_timer freertos
                soc spi_flash
  ${bn_main_fragments})

# The project defines bn_checks, bn_app, bn_core, and bn_core_runtime after it
# registers the components. That works because CMake resolves the names only when
# it generates the build. app_main.cpp limits the sizes of the checks and the
# viewers, so it includes their headers, and bn_checks and bn_app pass on the
# libraries that those headers need.
target_link_libraries(${COMPONENT_LIB} PRIVATE bn_checks bn_app bn_core)
# This component does not inherit the libraries' private bn_options, so give its
# code the same trace level as theirs.
if(DEFINED BN_TRACE_LEVEL AND NOT BN_TRACE_LEVEL STREQUAL "")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_TRACE_LEVEL=${BN_TRACE_LEVEL})
endif()
# The headers that both entry points share, included as "app/<file>.h".
target_include_directories(${COMPONENT_LIB} PRIVATE "${BN_ROOT}/app/include")

# The replacements of operator new and delete join this component as object
# files, and app_main() references them, so the linker always keeps them.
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
  # Two covers from the books in corpus/, with their compressed bytes unchanged.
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

if(BN_SHAPING_CHECK)
  if(BN_SHAPING_STRESS)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_SHAPING_STRESS=1)
  endif()
  if(BN_SHAPING_PANEL)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_SHAPING_PANEL=1)
    message(WARNING "The shaping check will refresh the panel. Watch the device until it finishes.")
  endif()
  message(WARNING "Standalone shaping check. Configure with -DBN_SHAPING_CHECK=OFF to run the reader.")
  target_sources(${COMPONENT_LIB} PRIVATE "${BN_ROOT}/tools/font/shaping_trial.cpp")
  target_include_directories(${COMPONENT_LIB} PRIVATE "${BN_ROOT}/tools")
  target_link_libraries(${COMPONENT_LIB} PRIVATE bn_fonts)
  foreach(sample IN ITEMS arabic indic hebrew sheet)
    target_add_binary_data(${COMPONENT_LIB} "${CMAKE_BINARY_DIR}/${sample}.bin" BINARY)
  endforeach()
endif()

if(bn_book_shaping)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_BOOK_SHAPING=1)
endif()

if(BN_PARAGRAPH_CHECK)
  message(WARNING "This firmware times paragraph preparation and does not start the reader. "
                  "Configure with -DBN_PARAGRAPH_CHECK= for a normal build.")
  configure_file("${BN_PARAGRAPH_CHECK}" "${CMAKE_BINARY_DIR}/paragraph.bin" COPYONLY)
  target_add_binary_data(${COMPONENT_LIB} "${CMAKE_BINARY_DIR}/paragraph.bin" BINARY)
  target_sources(${COMPONENT_LIB} PRIVATE "${BN_ROOT}/tools/font/paragraph_trial.cpp")
  target_include_directories(${COMPONENT_LIB} PRIVATE "${BN_ROOT}/tools")
  target_link_libraries(${COMPONENT_LIB} PRIVATE bn_fonts)
endif()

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

if(BN_PLANE_CHECK)
  message(WARNING "This firmware reads the panel's planes back whenever it comes to rest. "
                  "Configure with -DBN_PLANE_CHECK=OFF for a normal build.")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_PLANE_CHECK=1)
endif()

if(BN_STORAGE_CHECK)
  message(WARNING "This firmware writes to the SD card at start and at each press of Power. "
                  "Configure with -DBN_STORAGE_CHECK=OFF for a normal build.")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_STORAGE_CHECK=1)
endif()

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

if(BN_LAYOUT_CHECK)
  if(BN_STORAGE_CHECK OR BN_BOOK_CHECK)
    message(FATAL_ERROR "BN_LAYOUT_CHECK would be timed while BN_STORAGE_CHECK or BN_BOOK_CHECK took the card's "
                        "time: configure with the others OFF.")
  endif()
  message(WARNING "This firmware times the layout code at start and at each press of Power. "
                  "Configure with -DBN_LAYOUT_CHECK=OFF for a normal build.")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_LAYOUT_CHECK=1)
endif()

if(BN_PAGES_CHECK)
  if(BN_STORAGE_CHECK OR BN_BOOK_CHECK OR BN_LAYOUT_CHECK)
    message(FATAL_ERROR "BN_PAGES_CHECK would be timed while another check took the card's time, or the "
                        "processor's: configure with BN_STORAGE_CHECK, BN_BOOK_CHECK and BN_LAYOUT_CHECK OFF.")
  endif()
  message(WARNING "This firmware sets the bundles in /.biblionaut/bundles on the SD card in pages at start and at each press of "
                  "Power. Configure with -DBN_PAGES_CHECK=OFF for a normal build.")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_PAGES_CHECK=1)
endif()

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

if(BN_CONTROLS_VIEWER)
  if(BN_STORAGE_CHECK OR BN_BOOK_CHECK OR BN_LAYOUT_CHECK OR BN_PAGES_CHECK OR BN_IMPORT_CHECK OR BN_DRAWING_VIEWER)
    message(FATAL_ERROR "BN_CONTROLS_VIEWER takes the panel: configure with the checks and BN_DRAWING_VIEWER OFF.")
  endif()
  message(WARNING "This firmware shows a page of sliders that set nothing in place of the test pattern. "
                  "Configure with -DBN_CONTROLS_VIEWER=OFF for a normal build.")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_CONTROLS_VIEWER=1)
endif()

if(BN_BOOK_VIEWER)
  if(BN_STORAGE_CHECK OR BN_BOOK_CHECK OR BN_LAYOUT_CHECK OR BN_PAGES_CHECK OR BN_IMPORT_CHECK OR BN_DRAWING_VIEWER OR
     BN_CONTROLS_VIEWER)
    message(FATAL_ERROR "BN_BOOK_VIEWER takes the panel, and the card's time with the checks: configure with the "
                        "checks, BN_DRAWING_VIEWER and BN_CONTROLS_VIEWER OFF.")
  endif()
  message(WARNING "This firmware shows the books in /books on the SD card in place of the test pattern. "
                  "Configure with -DBN_BOOK_VIEWER=OFF for a normal build.")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_BOOK_VIEWER=1)
  if(BN_BOOK_RESPONSIVENESS)
    target_sources(${COMPONENT_LIB} PRIVATE responsiveness.cpp)
  endif()
  target_sources(${COMPONENT_LIB} PRIVATE reader_fonts.cpp)
  target_link_libraries(${COMPONENT_LIB} PRIVATE bn_fonts)
  if(BN_GLYPH_TRIAL)
    target_link_libraries(${COMPONENT_LIB} PRIVATE bn_font_trials)
    configure_file("${BN_RUNTIME_BOOK}" "${CMAKE_BINARY_DIR}/reader.epub" COPYONLY)
    target_add_binary_data(${COMPONENT_LIB} "${CMAKE_BINARY_DIR}/reader.epub" BINARY)
    target_sources(${COMPONENT_LIB} PRIVATE glyph_trial.cpp picture_trial.cpp)
  endif()
  if(BN_BOOK_TOUR)
    target_sources(${COMPONENT_LIB} PRIVATE tour_command.cpp)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_BOOK_TOUR=1)
  endif()
elseif(BN_BOOK_TOUR)
  message(FATAL_ERROR "BN_BOOK_TOUR goes through the book viewer's books: configure with BN_BOOK_VIEWER ON.")
endif()

if(BN_WINDOW_CHECK)
  message(WARNING "This firmware writes the panel through windows at start, and checks what it holds. "
                  "Configure with -DBN_WINDOW_CHECK=OFF for a normal build.")
  target_sources(${COMPONENT_LIB} PRIVATE window_check.cpp)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_WINDOW_CHECK=1)
endif()

if(BN_CLOCK_CHECK)
  message(WARNING "This firmware waits at start for a computer to read or set its clock. "
                  "Configure with -DBN_CLOCK_CHECK=OFF for a normal build.")
  target_sources(${COMPONENT_LIB} PRIVATE clock_check.cpp)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_CLOCK_CHECK=1)
endif()

if(BN_GRAY_CHECK)
  message(WARNING "This firmware shows a picture in grays at start, in stages, for about two minutes. "
                  "Configure with -DBN_GRAY_CHECK=OFF for a normal build.")
  target_sources(${COMPONENT_LIB} PRIVATE gray_check.cpp)
  target_link_libraries(${COMPONENT_LIB} PRIVATE bn_draw)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_GRAY_CHECK=1)
endif()

if(BN_PARTITION_CHECK)
  message(WARNING "This firmware checks the fonts partition at start. Flashing it fills that partition with a "
                  "pattern, in place of any fonts image. Configure with -DBN_PARTITION_CHECK=OFF for a normal "
                  "build, and flash the fonts image again (fonts-flash).")
  target_sources(${COMPONENT_LIB} PRIVATE partition_check.cpp)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_PARTITION_CHECK=1)
endif()

# The render check compiles the code that draws glyphs, which it shares with the
# book viewer (fonts) and bn-font (tools/font), and links FreeType
# (third_party/freetype/device.cmake).
if(BN_RENDER_CHECK)
  message(WARNING "This firmware draws glyphs from font files and writes to the fonts partition at start. Flashing "
                  "it writes those font files to that partition, in place of any fonts image. Configure with "
                  "-DBN_RENDER_CHECK=OFF for a normal build, and flash the fonts image again (fonts-flash).")
  target_sources(${COMPONENT_LIB} PRIVATE
    render_check.cpp
    "${BN_ROOT}/fonts/src/glyph.cpp"
    "${BN_ROOT}/tools/font/glyph_trials.cpp"
    "${BN_ROOT}/tools/font/render_check.cpp"
    "${BN_ROOT}/tools/font/resident_face.cpp"
    "${BN_ROOT}/fonts/src/stems.cpp")
  target_include_directories(${COMPONENT_LIB} PRIVATE "${BN_ROOT}/tools" "${BN_ROOT}/fonts/include")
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
  if(BN_DRAWING_VIEWER OR BN_CONTROLS_VIEWER OR BN_BOOK_VIEWER)
    message(FATAL_ERROR "BN_POWER_CHECK records the test pattern's refreshes, and a viewer takes the test pattern's "
                        "place: configure with BN_DRAWING_VIEWER, BN_CONTROLS_VIEWER and BN_BOOK_VIEWER OFF.")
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
