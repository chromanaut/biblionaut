# bn-css: reads a style sheet with the CSS reader the firmware uses, and
# reports what it found in the sheet and what it skipped.
add_executable(bn-css main.cpp)
# Sources include the tools' shared headers as "support/<file>.h".
target_include_directories(bn-css PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(bn-css PRIVATE bn_host_files bn_epub bn_core bn_options)
