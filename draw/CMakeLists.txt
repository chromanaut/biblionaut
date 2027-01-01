# draw: fonts and drawing.
#
# Fonts: the readers of the raster image and of the built-in TrueType files, the
# face plans and kerning tables, letters painted from outlines, and the glyph
# store.
#
# Drawing: the readers of SVG, PNG, GIF, and JPEG, scaling and dithering, the
# code that makes a picture's bitmap, the picture cache, list markers, and the
# test pattern.
#
# This part knows nothing about books, and depends only on core.
add_library(bn_draw STATIC
  src/builtin_face.cpp
  src/dither.cpp
  src/drawing_maker.cpp
  src/face_plan.cpp
  src/fill.cpp
  src/fixed.cpp
  src/flatten.cpp
  src/font.cpp
  src/gif.cpp
  src/glyph_store.cpp
  src/jpeg.cpp
  src/kerning_table.cpp
  src/letter.cpp
  src/marker.cpp
  src/outline.cpp
  src/picture_cache.cpp
  src/picture_maker.cpp
  src/picture_size.cpp
  src/png.cpp
  src/scale.cpp
  src/spool.cpp
  src/stroke.cpp
  src/svg_declarations.cpp
  src/svg_number.cpp
  src/svg_path.cpp
  src/svg_render.cpp
  src/svg_sheet.cpp
  src/svg_size.cpp
  src/svg_tags.cpp
  src/svg_transform.cpp
  src/svg_values.cpp
  src/test_pattern.cpp)
if(NOT ESP_PLATFORM OR BN_PICTURE_JOBS OR BN_PICTURE_JOB_CHECK)
  target_sources(bn_draw PRIVATE src/dither_jobs.cpp)
  target_compile_definitions(bn_draw PUBLIC BN_PICTURE_JOBS=1)
endif()
target_include_directories(bn_draw PUBLIC include)
target_link_libraries(bn_draw
  PUBLIC bn_core
  PRIVATE bn_options)
