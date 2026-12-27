# bn-png: reads PNG pictures, by themselves or inside an EPUB, with the PNG
# reader the firmware uses, and reports what it decoded.
add_executable(bn-png main.cpp)
target_link_libraries(bn-png PRIVATE bn_picture_tool bn_options)
