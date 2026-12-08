# bn-gif: reads GIF pictures, by themselves or inside an EPUB, with the GIF
# reader the firmware uses, and reports what it decoded.
add_executable(bn-gif main.cpp)
# Sources include the tools' shared headers as "support/<file>.h".
target_include_directories(bn-gif PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(bn-gif PRIVATE bn_host_files bn_draw bn_epub bn_core bn_options)
