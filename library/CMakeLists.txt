# The library: the list of books with its covers, and the Settings and Stats tabs
# beside it.
#
# The library and the reader do not link each other. The application shows one of
# them at a time (app/screen_switcher.h).
add_library(bn_library STATIC
  src/library_cover.cpp
  src/library_covers.cpp
  src/library_screen.cpp
  src/library_stats.cpp
  src/settings_menu.cpp
  src/settings_screen.cpp)
target_include_directories(bn_library PUBLIC include)
target_link_libraries(bn_library
  PUBLIC bn_settings bn_books bn_core bn_draw bn_layout bn_epub bn_ui
  PRIVATE bn_options)
