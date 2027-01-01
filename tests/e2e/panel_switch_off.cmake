# Tests that the desktop application keeps the panel's two image planes correct
# after it switches the drive voltages off. CTest runs it.
#
# The application runs with the simulated panel, which saves a picture after
# each refresh. The test presses Down, presses Down again after the voltages
# have gone off, and then presses Confirm, which shows the same page again with
# a half refresh. A half refresh ignores the old-image plane, so its picture is
# always correct. The second Down uses that plane, so its picture is the same
# only if the planes were correct.
#
# The simulated panel keeps its planes as the device's controller does
# (hw/plane_controller.h). An X4's controller swaps them at a fast refresh. When
# the voltages go off, it puts them back as they were when the voltages came on.
# An X3's controller instead copies the new image into the old-image plane at
# every refresh. So the test covers both devices.
#
# Needs -DAPP=<biblionaut-desktop> -DTOOL=<bn-trace> -DWORK_DIR=<scratch
# directory>, and accepts -DDEVICE=<a name that BN_DEVICE accepts>; without it,
# the test simulates the X4.
#
# The test depends on the clock, not on the number of turns: a busy machine
# gives the application a turn far less often than every 10 ms. The run does not
# read the planes back, because a read takes a dozen turns and delays the
# switch-off.
if(NOT DEFINED DEVICE OR DEVICE STREQUAL "")
  set(DEVICE "x4")
endif()
set(capture "${WORK_DIR}/panel_switch_off_${DEVICE}.bin")
set(panel "${WORK_DIR}/panel_switch_off_${DEVICE}_panel")
file(REMOVE "${capture}" "${panel}-001.png" "${panel}-002.png" "${panel}-003.png" "${panel}-004.png")

# The panel works twenty times faster than a real panel, but the application
# still waits two seconds before it switches the voltages off. The wait starts
# when the first step's refresh ends, at about 0.5 s, so the voltages go off at
# about 2.5 s. The second step comes more than a second later, so that the
# application has time to rewrite the planes.
execute_process(
  COMMAND "${CMAKE_COMMAND}" -E env "BN_DEVICE=${DEVICE}" "BN_SERIAL_OUT=${capture}" "BN_DISPLAY_OUT=${panel}"
          "BN_DISPLAY_SPEED=20" "BN_INPUT=400:down,3600:down,4000:confirm" "${APP}" --run-ms 4400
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

# The voltages must go off between the two steps, or the run tests nothing.
foreach(expected
    "hw/panel_power_off"
    "hw/refresh_half power_off_after=0")
  string(FIND "${tool_output}" "${expected}" found)
  if(found EQUAL -1)
    message(FATAL_ERROR "bn-trace did not print '${expected}'. It printed:\n${tool_output}")
  endif()
endforeach()
string(FIND "${tool_output}" "hw/panel_power_off" switched_off)
string(FIND "${tool_output}" "reader/press_to_refresh button=5" first_step)
string(FIND "${tool_output}" "reader/press_to_refresh button=5" second_step REVERSE)
if(NOT (first_step LESS switched_off AND switched_off LESS second_step))
  message(FATAL_ERROR "the voltages were not switched off between the two steps. bn-trace printed:\n${tool_output}")
endif()

# Four pictures: the first page, the two steps, and the half refresh.
foreach(number 001 002 003 004)
  if(NOT EXISTS "${panel}-${number}.png")
    message(FATAL_ERROR "the simulated panel did not save its picture as ${panel}-${number}.png")
  endif()
endforeach()
file(SHA256 "${panel}-002.png" first_step_picture)
file(SHA256 "${panel}-003.png" second_step_picture)
file(SHA256 "${panel}-004.png" redrawn_picture)
if(first_step_picture STREQUAL second_step_picture)
  message(FATAL_ERROR "the step after the switch-off did not change what the panel shows")
endif()
if(NOT second_step_picture STREQUAL redrawn_picture)
  message(FATAL_ERROR "after the voltages were switched off, a step left the panel showing something other than "
                      "the picture: ${panel}-003.png differs from ${panel}-004.png, the same picture by a half refresh")
endif()
