# ui: what every screen of the reader is made with. It holds the panel that a
# page is drawn on and the text of a screen; the parts of a page, their look
# and the drawer that stacks them into lists, pages of controls and notes; the
# menu, the controls and the steps from a press or a finger to them; the queue
# of presses that wait for the panel; and what a screen is to the application
# (screen.h).
#
# It knows no screen, no book and no setting of the reader: those are the
# reader's, which uses this part. Depends on core, on draw (the fonts image),
# on layout (the setting and the measure of text, and the line placer) and on
# epub (the styles that layout's text has).
add_library(bn_ui STATIC
  src/actions.cpp
  src/control_menu.cpp
  src/control_session.cpp
  src/controls.cpp
  src/desk.cpp
  src/glyph_panel.cpp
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
