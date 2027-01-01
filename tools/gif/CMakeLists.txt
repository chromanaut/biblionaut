# Reads GIF files, or every GIF in an EPUB, with the firmware's reader, and
# reports what the reader decoded.
add_executable(bn-gif main.cpp)
target_link_libraries(bn-gif PRIVATE bn_picture_tool bn_options)
