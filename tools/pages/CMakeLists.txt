# bn-pages: sets a chapter of a bundle in pages, with the reader of the
# format and the firmware's own setting of lines and choosing of pages, in
# the made-up face or in the faces of a fonts image; and draws a page as the
# book viewer does, with the viewer's own code (bn_reader) and the desktop's
# folder that stands for a card and its devices' panels (bn_hw).
add_executable(bn-pages main.cpp page_image.cpp pager.cpp)
# Sources include the tools' shared headers as "support/<file>.h".
target_include_directories(bn-pages PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(bn-pages PRIVATE bn_reader bn_hw bn_host_files bn_layout bn_epub bn_draw bn_options)
