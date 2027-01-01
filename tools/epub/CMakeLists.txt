# bn-epub: prints what the firmware reads from an EPUB's package and its table of
# contents.
add_executable(bn-epub main.cpp)
# The sources include the tools' shared headers as "support/<file>.h".
target_include_directories(bn-epub PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(bn-epub PRIVATE bn_host_files bn_epub bn_core bn_options)
