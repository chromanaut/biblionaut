# bn-svg: reads the parts of an SVG drawing with the code the firmware uses
# to draw one, and prints how that code interpreted them.
add_executable(bn-svg main.cpp)
# Sources include the tools' shared headers as "support/<file>.h".
target_include_directories(bn-svg PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(bn-svg PRIVATE bn_host_files bn_draw bn_core bn_options)
