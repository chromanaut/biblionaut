# checks: the device checks, each a reader::DeviceCheck that runs on a device to
# test one thing, and the functions that give them to the application
# (checks/setup.h). The application names no check. Each check's source file
# defines its setup function, so a firmware contains only the checks that its
# entry point sets up.
add_library(bn_checks STATIC
  src/book_check.cpp
  src/book_walk.cpp
  src/import_check.cpp
  src/layout_check.cpp
  src/pages_check.cpp
  src/power_check.cpp
  src/storage_check.cpp
  src/timed_input.cpp)
target_include_directories(bn_checks PUBLIC include)
# The checks' headers include headers of every PUBLIC library, such as the one
# with the built-in hyphenation tables (bn_hyph_en_us).
target_link_libraries(bn_checks
  PUBLIC bn_app bn_core bn_draw bn_layout bn_epub bn_hyph_en_us
  PRIVATE bn_options)
