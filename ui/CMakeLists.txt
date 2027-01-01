# ui: what every screen is made with, such as the glyph panel, the text of a
# screen, the parts of a page, menus, controls, and the queue of presses. It also
# has the interface between a screen and the application (screen.h).
#
# This part must not depend on a screen, a book, or a setting of the reader. It
# uses core, draw for the fonts image, layout to set and measure text, and epub
# for the styles of that text.
add_library(bn_ui STATIC
  src/actions.cpp
  src/control_menu.cpp
  src/control_session.cpp
  src/controls.cpp
  src/desk.cpp
  src/glyph_panel.cpp
  src/ink_band.cpp
  src/menu.cpp
  src/menu_drawer.cpp
  src/menu_session.cpp
  src/page_look.cpp
  src/page_parts.cpp
  src/panel_cycle.cpp
  src/part_spots.cpp
  src/prose_lines.cpp
  src/screen_input.cpp
  src/screen_text.cpp
  src/shapes.cpp)
target_include_directories(bn_ui PUBLIC include)
target_link_libraries(bn_ui
  PUBLIC bn_core bn_draw bn_layout bn_epub
  PRIVATE bn_options)
