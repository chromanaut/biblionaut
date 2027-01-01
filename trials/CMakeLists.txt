# trials: the screens that show the work of the hardware and the drawing code:
# the test pattern, the drawing viewer, and the controls viewer.
#
# bn_trials, bn_library, and bn_reader do not link each other.
add_library(bn_trials STATIC
  src/controls_viewer.cpp
  src/drawing_viewer.cpp
  src/pattern_viewer.cpp
  src/viewer_menu.cpp)
target_include_directories(bn_trials PUBLIC include)
target_link_libraries(bn_trials
  PUBLIC bn_settings bn_books bn_core bn_draw bn_layout bn_epub bn_ui
  PRIVATE bn_options)

# The font comparisons are a separate library because they need FreeType, which
# the viewers and the ordinary reader builds must not link through bn_trials.
if((BN_FONT_TOOL AND NOT BN_FUZZ) OR BN_GLYPH_TRIAL)
  add_library(bn_font_trials STATIC src/font_sizes.cpp)
  target_include_directories(bn_font_trials PUBLIC include)
  target_link_libraries(bn_font_trials PUBLIC bn_fonts PRIVATE bn_options)
endif()
