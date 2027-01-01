# bn-jpeg decodes a JPEG file, or every JPEG in an EPUB, with the firmware's
# JPEG reader, and prints what it decoded.
add_executable(bn-jpeg main.cpp)
target_link_libraries(bn-jpeg PRIVATE bn_picture_tool bn_options)
