# Tests the desktop application with a touch panel. CTest runs it.
#
# The application runs as the selected device, with the simulated panel, which
# saves a picture after each refresh. The test taps the right of the page and
# then its middle, to step twice, and then swipes down and taps Half refresh.
#
# Both taps must reach the test pattern as Down, and each picture must have the
# size of the device's panel. The second step uses a fast refresh, which drives
# only the pixels whose level changes. Its picture is correct only if the
# controller's copy of the image shown matches the panel. So the picture must be
# the same as the half refresh's.
#
# Needs -DAPP=<biblionaut-desktop> -DTOOL=<bn-trace> -DWORK_DIR=<scratch
# directory> -DDEVICE=<name> -DPNG_SIZE=<width and height in hex>.
#
# The test depends on the clock, not on the number of turns. The panel works
# twenty times faster than a real panel, and the touches are far enough apart
# for each refresh to finish before the next touch.
set(capture "${WORK_DIR}/${DEVICE}_touch.bin")
set(panel "${WORK_DIR}/${DEVICE}_touch_panel")
file(REMOVE "${capture}" "${panel}-001.png" "${panel}-002.png" "${panel}-003.png" "${panel}-004.png" "${panel}-005.png")

execute_process(
  COMMAND "${CMAKE_COMMAND}" -E env "BN_DEVICE=${DEVICE}" "BN_SERIAL_OUT=${capture}" "BN_DISPLAY_OUT=${panel}"
          "BN_DISPLAY_SPEED=20" "BN_INPUT=400:touch/800/500,3600:touch/500/500,4000:drag/500/30/500/400,4600:touch/500/160" "${APP}"
          --run-ms 5200
  RESULT_VARIABLE app_result)
if(NOT app_result EQUAL 0)
  message(FATAL_ERROR "the desktop application failed: ${app_result}")
endif()

execute_process(
  COMMAND "${TOOL}" "${capture}"
  RESULT_VARIABLE tool_result
  OUTPUT_VARIABLE tool_output
  ERROR_VARIABLE tool_errors)
if(NOT tool_result EQUAL 0)
  message(FATAL_ERROR "bn-trace failed: ${tool_result}\n${tool_errors}")
endif()

# Both taps on the page were Down (button 5).
string(FIND "${tool_output}" "reader/press_to_refresh button=5" first_step)
string(FIND "${tool_output}" "reader/press_to_refresh button=5" second_step REVERSE)
if(first_step EQUAL -1 OR first_step EQUAL second_step)
  message(FATAL_ERROR "the touches did not both turn the page. bn-trace printed:\n${tool_output}")
endif()

# Five pictures: the first page, the two steps, the menu, and the half refresh.
# Each PNG header must state the size of the raw panel.
foreach(number 001 002 003 004 005)
  if(NOT EXISTS "${panel}-${number}.png")
    message(FATAL_ERROR "the simulated panel did not save its picture as ${panel}-${number}.png")
  endif()
  file(READ "${panel}-${number}.png" size HEX OFFSET 16 LIMIT 8)
  if(NOT size STREQUAL "${PNG_SIZE}")
    message(FATAL_ERROR "${panel}-${number}.png has the wrong size for ${DEVICE}: its header states ${size}")
  endif()
endforeach()
file(SHA256 "${panel}-002.png" first_step_picture)
file(SHA256 "${panel}-003.png" second_step_picture)
file(SHA256 "${panel}-004.png" menu_picture)
file(SHA256 "${panel}-005.png" redrawn_picture)
if(menu_picture STREQUAL second_step_picture)
  message(FATAL_ERROR "the swipe did not bring up the refresh menu")
endif()
if(first_step_picture STREQUAL second_step_picture)
  message(FATAL_ERROR "the second step did not change what the panel shows")
endif()
if(NOT second_step_picture STREQUAL redrawn_picture)
  message(FATAL_ERROR "the second step's fast refresh left the panel showing something other than the picture: "
                      "${panel}-003.png differs from ${panel}-005.png, the same picture by a half refresh")
endif()
