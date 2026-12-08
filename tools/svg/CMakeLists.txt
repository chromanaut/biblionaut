# bn-svg: reads the parts of an SVG drawing with the code the firmware uses
# to draw one, and prints how that code interpreted them.
add_executable(bn-svg main.cpp)
target_link_libraries(bn-svg PRIVATE bn_draw bn_core bn_options)
