# bn-pages lays out a chapter of a bundle in pages with the firmware's layout
# code, and prints or draws them (docs/pages.md). It also draws the firmware's
# screens. It therefore links the code of the viewer and the library, and bn_hw
# for the desktop's card folder and the sizes of the devices' panels.
add_executable(bn-pages main.cpp image_panel.cpp page_image.cpp pager.cpp screen_image.cpp)
# Sources include the tools' shared headers as "support/<file>.h".
target_include_directories(bn-pages PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(bn-pages PRIVATE bn_library bn_reader bn_ui bn_hw bn_host_files bn_layout bn_epub bn_draw bn_options)
