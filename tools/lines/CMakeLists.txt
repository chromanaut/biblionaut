# bn-lines lays out paragraphs of text in lines with the firmware's code
# (docs/paragraph-setter.md).
add_executable(bn-lines main.cpp)
# For includes of the form "support/<file>.h".
target_include_directories(bn-lines PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(bn-lines PRIVATE bn_host_files bn_layout bn_options)
