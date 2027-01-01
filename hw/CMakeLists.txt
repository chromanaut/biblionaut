# hw: the hardware abstraction layer. It depends on core only.
#
# hw/include is the interface that every port implements. This file builds the
# desktop port, and hw/panel, which the desktop and the devices share. The
# component app/firmware/components/bn_hw builds the code for the devices,
# because that code needs ESP-IDF.

# Access to the host computer's files through one interface
# (desktop/host_files.h), with each system's calls in its own file. The desktop
# port uses it to simulate the card. Host tools use it to read a file as the
# firmware reads it from the card (tools/support/one_file.h), or to read a whole
# file (hw/read_file.h).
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
# Other parts can include only include/. This library's own sources also include
# headers relative to this directory, such as "desktop/sim_display.h".
target_include_directories(bn_hw
  PUBLIC include
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(bn_hw
  PUBLIC bn_core
  PRIVATE bn_host_files bn_options)

# The desktop application's window (hw/desktop.h). It is a separate library, so
# that only the application links SDL. Without BN_DESKTOP_WINDOW, an attempt to
# open a window prints an error.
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
