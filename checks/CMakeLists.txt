# checks: the device checks, each a reader::DeviceCheck that a build switch
# makes the firmware run on its device (the storage, book, layout, pages,
# import and power checks), and the functions that set each one up in the
# application (setup.h). The application runs a check only through
# reader::DeviceCheck, so nothing in the reader names a check. Each check's
# source file defines its own setup function, so a firmware contains only
# the checks that its entry point sets up.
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
# The checks' headers include headers of every part listed as PUBLIC: the
# reader's, epub's and layout's, and pages_check.h includes the built-in
# hyphenation tables' header.
target_link_libraries(bn_checks
  PUBLIC bn_reader bn_core bn_draw bn_layout bn_epub bn_hyph_en_us
  PRIVATE bn_options)
