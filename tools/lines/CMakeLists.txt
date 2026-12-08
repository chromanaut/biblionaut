# bn-lines: lays out paragraphs of text in lines with the firmware's own
# code, and measures the text in a made-up face.
add_executable(bn-lines main.cpp)
target_link_libraries(bn-lines PRIVATE bn_layout bn_options)
