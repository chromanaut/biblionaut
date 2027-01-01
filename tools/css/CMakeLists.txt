# bn-css: reads CSS with the firmware's CSS reader, and prints what it finds and
# what it skips (docs/css.md).
add_executable(bn-css main.cpp)
# Sources include the tools' shared headers as "support/<file>.h".
target_include_directories(bn-css PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(bn-css PRIVATE bn_host_files bn_epub bn_core bn_options)
