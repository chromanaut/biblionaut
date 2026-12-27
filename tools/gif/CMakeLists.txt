# bn-gif: reads GIF pictures, by themselves or inside an EPUB, with the GIF
# reader the firmware uses, and reports what it decoded.
add_executable(bn-gif main.cpp)
target_link_libraries(bn-gif PRIVATE bn_picture_tool bn_options)
