# bn-svg: parses and draws SVG drawings with the code that the firmware uses,
# and prints the result.
add_executable(bn-svg main.cpp)
# Sources include the tools' shared headers as "support/<file>.h".
target_include_directories(bn-svg PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(bn-svg PRIVATE bn_host_files bn_draw bn_core bn_options)
