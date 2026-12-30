# hw: hardware abstraction layer. Depends on core only.
#
# hw/include is the interface every port implements. This file builds the
# desktop port for the host build, with hw/panel, which the desktop and the
# devices share. Device support (hw/esp32, hw/parts, hw/xteink, hw/x4, hw/x3,
# hw/t5, hw/papers3, hw/metalio4plus, hw/eegoreada4, hw/metalio4 and
# hw/s3panel) needs ESP-IDF, so it is built as an ESP-IDF component by
# app/firmware/components/bn_hw.

# Access to the host computer's files through one interface on every system
# the desktop builds for (desktop/host_files.h), with each system's calls in
# a separate file. The desktop port builds its card on them, and so do the
# tools that read a file the way the firmware reads one from its card
# (tools/support/one_file.h); those tools include the header as
# "desktop/host_files.h". The public "hw/read_file.h" lets the desktop and
# the tools read a whole file through this host-only library.
if(WIN32)
  add_library(bn_host_files STATIC desktop/host_files_windows.cpp)
else()
  add_library(bn_host_files STATIC desktop/host_files_posix.cpp)
endif()
target_sources(bn_host_files PRIVATE desktop/read_file.cpp)
target_include_directories(bn_host_files PUBLIC include ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(bn_host_files PRIVATE bn_options)

add_library(bn_hw STATIC
  device.cpp
  desktop/crash.cpp
  desktop/device_layout.cpp
  desktop/device_profile.cpp
  desktop/display.cpp
  desktop/folder_storage.cpp
  desktop/fonts.cpp
  desktop/input.cpp
  desktop/job_worker.cpp
  desktop/light.cpp
  desktop/memory_probe.cpp
  desktop/panel_ghosts.cpp
  desktop/panel_view.cpp
  desktop/platform.cpp
  desktop/power.cpp
  desktop/scripted_input.cpp
  desktop/serial.cpp
  desktop/sim_display.cpp
  desktop/storage.cpp
  desktop/trace_sync.cpp
  desktop/wall_clock.cpp
  desktop/window_input.cpp
  panel/drive_codes.cpp
  panel/frame_clock.cpp
  panel/level_frames.cpp
  panel/level_panel.cpp
  panel/plane_panel.cpp
  panel/touch_turns.cpp)
# Other parts see only include/. The library's sources include a port's own
# headers relative to this directory, as "desktop/sim_display.h".
target_include_directories(bn_hw
  PUBLIC include
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(bn_hw
  PUBLIC bn_core
  PRIVATE bn_host_files bn_options)

# The desktop application's window, in a separate library so that only the
# application links SDL. Without BN_DESKTOP_WINDOW there is no window, and an
# attempt to open one prints an error. The desktop application, which uses
# the window, includes its header as "hw/desktop.h".
if(BN_DESKTOP_WINDOW)
  add_library(bn_hw_window STATIC desktop/panel_window_sdl.cpp)
  target_link_libraries(bn_hw_window PRIVATE SDL3::SDL3-static)
else()
  add_library(bn_hw_window STATIC desktop/panel_window_none.cpp)
endif()
target_include_directories(bn_hw_window PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(bn_hw_window
  PUBLIC bn_hw
  PRIVATE bn_options)
