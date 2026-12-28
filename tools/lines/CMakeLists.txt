# bn-lines: lays out paragraphs of text in lines with the firmware's own
# code, and measures the text in a made-up face.
add_executable(bn-lines main.cpp)
# Sources include the tools' shared headers as "support/<file>.h".
target_include_directories(bn-lines PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(bn-lines PRIVATE bn_host_files bn_layout bn_options)
