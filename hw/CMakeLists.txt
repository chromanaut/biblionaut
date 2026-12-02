# hw: hardware abstraction layer. Depends on core only.
#
# hw/include is the interface every port implements. This file builds the
# desktop port for the host build. Device support (hw/esp32, hw/xteink,
# hw/x4, hw/x3 and hw/t5) needs ESP-IDF, so it is built as an ESP-IDF
# component by app/firmware/components/bn_hw.

# The computer's own files, reached one way on every system the desktop
# builds for (desktop/host_files.h), each system's calls in a file of its
# own. The desktop port's card is made of them, and so are the tools that
# read a file as the firmware reads one from its card
# (tools/support/one_file.h), which reach the header as
# "desktop/host_files.h".
if(WIN32)
  add_library(bn_host_files STATIC desktop/host_files_windows.cpp)
else()
  add_library(bn_host_files STATIC desktop/host_files_posix.cpp)
endif()
target_include_directories(bn_host_files PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(bn_host_files PRIVATE bn_options)

add_library(bn_hw STATIC
  desktop/crash.cpp
  desktop/device_layout.cpp
  desktop/device_profile.cpp
  desktop/display.cpp
  desktop/folder_storage.cpp
  desktop/fonts.cpp
  desktop/input.cpp
  desktop/memory_probe.cpp
  desktop/panel_view.cpp
  desktop/platform.cpp
  desktop/power.cpp
  desktop/scripted_input.cpp
  desktop/serial.cpp
  desktop/sim_display.cpp
  desktop/storage.cpp
  desktop/trace_sync.cpp
  desktop/window_input.cpp
  panel/drive_codes.cpp
  panel/frame_clock.cpp
  panel/plane_frames.cpp
  panel/plane_panel.cpp
  panel/soft_planes.cpp
  panel/system_display.cpp
  panel/touch_turns.cpp)
# include/ is what the other parts see. A port's own headers are included
# from this directory, as "desktop/sim_display.h".
target_include_directories(bn_hw
  PUBLIC include
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(bn_hw
  PUBLIC bn_core
  PRIVATE bn_host_files bn_options)

# The desktop application's window, apart from the rest so that only the
# application links SDL. Without BN_DESKTOP_WINDOW there is no window, and
# opening one says so. Its user, the desktop application, reaches its
# header as "desktop/panel_window.h".
if(BN_DESKTOP_WINDOW)
  add_library(bn_hw_window STATIC desktop/panel_window_sdl.cpp)
  target_link_libraries(bn_hw_window PRIVATE SDL3::SDL3-static)
else()
  add_library(bn_hw_window STATIC desktop/panel_window_none.cpp)
endif()
target_include_directories(bn_hw_window PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(bn_hw_window
  PUBLIC bn_hw
  PRIVATE bn_options)
