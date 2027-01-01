# Reads PNG files, or every PNG in an EPUB, with the firmware's reader, and
# reports what the reader decoded.
add_executable(bn-png main.cpp)
target_link_libraries(bn-png PRIVATE bn_picture_tool bn_options)
