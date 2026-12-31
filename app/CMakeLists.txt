# app: the application. It holds App, which runs the screen or the check that it
# is given; the functions that set up each viewer in it (app/viewers.h); and
# ScreenSwitcher, which shows the library or the book.
#
# It does not link the hardware layer: it reaches the hardware through the
# interfaces of core that an entry point passes it (reader::Services). It names
# no device check: checks uses this part. The entry points, in desktop and
# firmware beside this file, link all of these, and share
# app/default_services.h, which only they and the tests can include, because it
# includes the hardware layer's headers.
add_library(bn_app STATIC
  src/app.cpp
  src/screen_switcher.cpp
  src/viewers.cpp)
target_include_directories(bn_app PUBLIC include)
target_link_libraries(bn_app
  PUBLIC bn_library bn_reader bn_trials bn_settings bn_books bn_core bn_draw bn_layout bn_epub bn_ui
  PRIVATE bn_options)

# A desktop can look up an entire shelf of titles in a single turn, before
# the application pumps the trace stream. Only profiling needs more room.
if(NOT ESP_PLATFORM AND BN_TRACE_LEVEL STREQUAL "3")
  target_compile_definitions(bn_app PUBLIC BN_DESKTOP_PROFILE=1)
endif()
