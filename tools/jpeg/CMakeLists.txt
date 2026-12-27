# bn-jpeg: reads JPEG pictures, by themselves or inside an EPUB, with the
# JPEG reader the firmware uses, and reports what it decoded.
add_executable(bn-jpeg main.cpp)
target_link_libraries(bn-jpeg PRIVATE bn_picture_tool bn_options)
