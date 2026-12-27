# bn_picture_tool: what bn-png, bn-gif and bn-jpeg share. The other shared
# headers here need no library.
add_library(bn_picture_tool STATIC picture_tool.cpp)
# Sources include the tools' shared headers as "support/<file>.h".
target_include_directories(bn_picture_tool PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(bn_picture_tool
  PUBLIC bn_draw
  PRIVATE bn_host_files bn_epub bn_options)
