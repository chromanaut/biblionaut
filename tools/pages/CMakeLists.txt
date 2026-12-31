# bn-pages: lays out a chapter of a bundle in pages with the segment reader
# and the firmware's paragraph setter and page chooser, in the made-up face
# or in the faces of a fonts image. It also draws a page as the book viewer
# does, and the reader's screens, with the code of the viewer and the library
# (bn_reader, bn_library) and the interface's (bn_ui), and with the desktop's
# folder that stands in for a card and its devices' panels (bn_hw).
add_executable(bn-pages main.cpp image_panel.cpp page_image.cpp pager.cpp screen_image.cpp)
# Sources include the tools' shared headers as "support/<file>.h".
target_include_directories(bn-pages PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(bn-pages PRIVATE bn_library bn_reader bn_ui bn_hw bn_host_files bn_layout bn_epub bn_draw bn_options)
