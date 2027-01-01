# bn-bundle makes bundles, imports chapters, and prints what a bundle holds
# (docs/bundle.md, The tool).
add_executable(bn-bundle chapter.cpp characters.cpp import.cpp main.cpp)
# The sources include the tools' shared headers as "support/<file>.h".
target_include_directories(bn-bundle PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(bn-bundle PRIVATE bn_host_files bn_books bn_layout bn_epub bn_draw bn_core bn_options)
