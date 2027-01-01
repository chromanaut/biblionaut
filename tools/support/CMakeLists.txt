# bn_picture_tool holds the code that bn-png, bn-gif, and bn-jpeg share. The
# other shared headers in this folder have no source file.
add_library(bn_picture_tool STATIC picture_tool.cpp)
# Sources include the shared headers as "support/<file>.h".
target_include_directories(bn_picture_tool PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(bn_picture_tool
  PUBLIC bn_draw
  PRIVATE bn_host_files bn_epub bn_options)
