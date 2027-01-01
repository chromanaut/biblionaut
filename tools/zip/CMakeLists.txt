# bn-zip: lists, checks, and extracts the entries of a ZIP file, with the
# firmware's ZIP reader (docs/zip.md).
add_executable(bn-zip main.cpp)
# Sources include the tools' shared headers as "support/<file>.h".
target_include_directories(bn-zip PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(bn-zip PRIVATE bn_host_files bn_epub bn_core bn_options)
