# The application: App, which runs a screen or the device checks; ScreenSwitcher,
# which shows the library or the book; and the functions that set up each viewer
# (app/viewers.h). docs/architecture.md explains what this part may use.
#
# Do not link the hardware layer or the checks here. Only the entry points
# (desktop/ and firmware/) and the tests may include app/default_services.h,
# because it includes the hardware layer's headers.
add_library(bn_app STATIC
  src/app.cpp
  src/screen_switcher.cpp
  src/viewers.cpp)
target_include_directories(bn_app PUBLIC include)
target_link_libraries(bn_app
  PUBLIC bn_library bn_reader bn_trials bn_settings bn_books bn_core bn_draw bn_layout bn_epub bn_ui
  PRIVATE bn_options)

# At trace level 3, one turn of the desktop application can record more than the
# usual trace ring holds, such as when it reads the titles of a whole shelf.
if(NOT ESP_PLATFORM AND BN_TRACE_LEVEL STREQUAL "3")
  target_compile_definitions(bn_app PUBLIC BN_DESKTOP_PROFILE=1)
endif()
