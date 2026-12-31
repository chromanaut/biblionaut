# trials: the screens that try the hardware and the drawing code: the test
# pattern, the viewer of drawings, and the viewer of controls, with their menu.
#
# It links neither the library nor the reader, and neither links it.
add_library(bn_trials STATIC
  src/controls_viewer.cpp
  src/drawing_viewer.cpp
  src/pattern_viewer.cpp
  src/viewer_menu.cpp)
target_include_directories(bn_trials PUBLIC include)
target_link_libraries(bn_trials
  PUBLIC bn_settings bn_books bn_core bn_draw bn_layout bn_epub bn_ui
  PRIVATE bn_options)

# Only the font comparisons require FreeType. Keep the viewer screens
# independent of it, including in ordinary reader builds.
if((BN_FONT_TOOL AND NOT BN_FUZZ) OR BN_GLYPH_TRIAL)
  add_library(bn_font_trials STATIC src/font_sizes.cpp)
  target_include_directories(bn_font_trials PUBLIC include)
  target_link_libraries(bn_font_trials PUBLIC bn_fonts PRIVATE bn_options)
endif()
