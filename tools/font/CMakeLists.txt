# bn-font builds a fonts image (draw/font.h) from the font files of a preset,
# and prints what an image holds (docs/fonts.md). Most of its code is a library,
# for the tests and bn-builtin-pack.
#
# bn-font uses zlib to compute the size that an image's bitmaps would have if
# they were compressed. Windows has no zlib, so the build uses the tests' copy
# there (third_party/zlib).
if(NOT TARGET ZLIB::ZLIB)
  find_package(ZLIB REQUIRED)
endif()

add_library(bn_font_tool STATIC
  build.cpp
  glyph_trials.cpp
  kerning.cpp
  ligatures.cpp
  opentype.cpp
  preset.cpp
  reader_measure.cpp
  render_check.cpp
  resident_face.cpp
  size_metrics.cpp
  sizes.cpp
  small_capitals.cpp)
# Sources include each other as "font/<file>.h".
target_include_directories(bn_font_tool PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(bn_font_tool
  PUBLIC bn_fonts
  PRIVATE ZLIB::ZLIB bn_options)

add_executable(bn-font main.cpp)
target_link_libraries(bn-font PRIVATE bn_host_files bn_font_tool bn_options)

# `cmake --build BUILD --target raster-fonts` builds the fonts image
# BUILD/fonts/fonts.bnfn, and beside it fonts-notices.txt, the licenses that you
# must include if you give the image to someone. Two options choose the
# typefaces:
#
#   BN_FONTS        noto (the default), plex, or source: a preset in presets/,
#                   whose font files the build downloads (third_party/fonts).
#                   Or the path of your own preset, which the build uses alone.
#                   The build writes no notices for it, because it does not know
#                   the terms of its fonts.
#   BN_FONTS_MONO   courier-prime (the default), or family for the monospace
#                   face of the same family as the preset. Your own preset
#                   ignores this.
#
# The build combines six files for each of its presets: the sizes
# (ladder.preset), the family's faces, a monospace face, old-style figures,
# small capitals, and symbols. The largest image is Noto with Noto Sans Mono. It
# must fit in the fonts partition (app/firmware/partitions.csv).
set(BN_FONTS "noto" CACHE STRING "The fonts image's typefaces: noto, plex, source, or the path of a preset file")
set(BN_FONTS_MONO "courier-prime" CACHE STRING "Its monospace face: courier-prime, or family for the preset's own")
add_subdirectory("${BN_ROOT}/third_party/fonts" "${CMAKE_BINARY_DIR}/third_party/fonts")

set(bn_fonts_image "${CMAKE_BINARY_DIR}/fonts/fonts.bnfn")
set(bn_presets "${CMAKE_CURRENT_SOURCE_DIR}/presets")
if(BN_FONTS MATCHES "^(noto|plex|source)$")
  if(BN_FONTS_MONO STREQUAL "courier-prime")
    set(bn_fonts_mono courier-prime)
  elseif(BN_FONTS_MONO STREQUAL "family")
    set(bn_fonts_mono ${BN_FONTS})
  else()
    message(FATAL_ERROR "BN_FONTS_MONO is courier-prime or family, not '${BN_FONTS_MONO}'.")
  endif()
  set(bn_fonts_presets "${bn_presets}/ladder.preset" "${bn_presets}/${BN_FONTS}.preset"
      "${bn_presets}/mono-${bn_fonts_mono}.preset" "${bn_presets}/oldstyle-figures.preset"
      "${bn_presets}/small-capitals.preset" "${bn_presets}/symbols.preset")
  # Noto supplies the fallback's faces in every preset.
  set(bn_fonts_files ${BN_FONT_FILES_${BN_FONTS}} ${BN_FONT_FILES_${bn_fonts_mono}} ${BN_FONT_FILES_noto})
  list(REMOVE_DUPLICATES bn_fonts_files)
  set(bn_fonts_licenses ${BN_FONT_LICENSES_${BN_FONTS}} ${BN_FONT_LICENSES_${bn_fonts_mono}} ${BN_FONT_LICENSES_noto})
  list(REMOVE_DUPLICATES bn_fonts_licenses)
  set(bn_fonts_from --fonts "${BN_FONTS_DIR}")
elseif(EXISTS "${BN_FONTS}")
  get_filename_component(bn_fonts_presets "${BN_FONTS}" ABSOLUTE)
  set(bn_fonts_files "")
  set(bn_fonts_licenses "")
  set(bn_fonts_from "")
else()
  message(FATAL_ERROR "BN_FONTS is noto, plex, source or the path of a preset file, not '${BN_FONTS}'.")
endif()
add_custom_command(
  OUTPUT "${bn_fonts_image}"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/fonts"
  COMMAND bn-font build ${bn_fonts_presets} ${bn_fonts_from} --out "${bn_fonts_image}"
  DEPENDS bn-font ${bn_fonts_presets} ${bn_fonts_files}
  COMMENT "Making the fonts image (${BN_FONTS})"
  VERBATIM)
set(bn_fonts_notices "${CMAKE_BINARY_DIR}/fonts/fonts-notices.txt")
if(bn_fonts_licenses)
  add_custom_command(
    OUTPUT "${bn_fonts_notices}"
    COMMAND ${CMAKE_COMMAND} "-DLICENSES=${bn_fonts_licenses}" "-DOUT=${bn_fonts_notices}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/notices.cmake"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/notices.cmake" ${bn_fonts_licenses}
    COMMENT "Writing the notices that go with the fonts image"
    VERBATIM)
  add_custom_target(raster-fonts DEPENDS "${bn_fonts_image}" "${bn_fonts_notices}")
else()
  # Remove the notices of an earlier preset, which do not apply to this image.
  file(REMOVE "${bn_fonts_notices}")
  add_custom_target(raster-fonts DEPENDS "${bn_fonts_image}")
endif()

# The input of the X4 paragraph check: a font, two plans, a fallback face, and
# the expected checksums (docs/render-check.md).
add_executable(bn-paragraph-sample EXCLUDE_FROM_ALL paragraph_sample.cpp paragraph_trial.cpp)
target_link_libraries(bn-paragraph-sample PRIVATE bn_font_trials bn_host_files bn_font_tool bn_layout freetype bn_options)
add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/paragraph.bin"
  COMMAND bn-paragraph-sample "${BN_FONTS_DIR}/noto/NotoSans-Regular.ttf" "${CMAKE_BINARY_DIR}/paragraph.bin"
  DEPENDS bn-paragraph-sample "${BN_FONTS_DIR}/noto/NotoSans-Regular.ttf"
  VERBATIM)
add_custom_target(paragraph-sample DEPENDS "${CMAKE_BINARY_DIR}/paragraph.bin")

# A face plan of Noto Serif (draw/face_plan.h) and two measured faces, which
# font_reader_tests use.
add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/serif.plan" "${CMAKE_BINARY_DIR}/serif.seed" "${CMAKE_BINARY_DIR}/body.seed"
  COMMAND bn-paragraph-sample "${BN_FONTS_DIR}/noto/NotoSerif-Regular.ttf" "${CMAKE_BINARY_DIR}/serif.plan"
          --reader "${CMAKE_BINARY_DIR}/serif.seed" "${CMAKE_BINARY_DIR}/body.seed"
  DEPENDS bn-paragraph-sample "${BN_FONTS_DIR}/noto/NotoSerif-Regular.ttf"
  VERBATIM)
add_custom_target(reader-plan DEPENDS "${CMAKE_BINARY_DIR}/serif.plan" "${CMAKE_BINARY_DIR}/serif.seed" "${CMAKE_BINARY_DIR}/body.seed")

# bn-builtin-pack makes the complete fonts partition of the book viewer, and an
# update that leaves out the last MiB, so that the device keeps the glyphs that
# it has stored.
add_executable(bn-builtin-pack EXCLUDE_FROM_ALL builtin_pack.cpp)
target_link_libraries(bn-builtin-pack PRIVATE bn_host_files bn_font_tool bn_options)
set(bn_builtin_dir "${CMAKE_BINARY_DIR}/builtin")
set(bn_builtin_presets "${bn_presets}/builtin.preset" "${bn_presets}/noto.preset" "${bn_presets}/mono-noto.preset"
    "${bn_presets}/oldstyle-figures.preset" "${bn_presets}/small-capitals.preset")
set(bn_builtin_licenses ${BN_FONT_LICENSES_noto} ${BN_FONT_LICENSES_barlow})
add_custom_command(OUTPUT "${bn_builtin_dir}/fonts.bin" "${bn_builtin_dir}/fonts-update.bin" "${bn_builtin_dir}/fonts-notices.txt"
  BYPRODUCTS "${bn_builtin_dir}/installed.bnfn"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${bn_builtin_dir}"
  COMMAND bn-font build ${bn_builtin_presets} --fonts "${BN_FONTS_DIR}" --out "${bn_builtin_dir}/installed.bnfn"
  COMMAND bn-builtin-pack "${bn_builtin_dir}/installed.bnfn" "${BN_FONTS_DIR}/noto" "${bn_builtin_dir}/fonts.bin"
          "${bn_builtin_dir}/fonts-update.bin"
  COMMAND ${CMAKE_COMMAND} -DSCRIPT_FONTS=ON "-DLICENSES=${bn_builtin_licenses}" "-DOUT=${bn_builtin_dir}/fonts-notices.txt"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/notices.cmake"
  DEPENDS bn-font bn-builtin-pack ${bn_builtin_presets} ${BN_FONT_FILES_noto} ${BN_FONT_FILES_barlow}
          ${bn_builtin_licenses} "${CMAKE_CURRENT_SOURCE_DIR}/notices.cmake"
  VERBATIM)
add_custom_target(builtin-fonts DEPENDS "${bn_builtin_dir}/fonts.bin" "${bn_builtin_dir}/fonts-update.bin" "${bn_builtin_dir}/fonts-notices.txt")

# This target runs each time that you build it, because your font files can
# change while the preset stays the same. The tests always use the Noto
# partition.
set(BN_READING_FONTS "" CACHE FILEPATH "Preset for the reader's serif and/or sans family")
if(BN_READING_FONTS)
  set(bn_reading_dir "${CMAKE_BINARY_DIR}/reading")
  add_custom_target(fonts
    BYPRODUCTS "${bn_reading_dir}/fonts.bin" "${bn_reading_dir}/fonts-update.bin"
               "${bn_reading_dir}/fonts.crc" "${bn_reading_dir}/fonts-notices.txt"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${bn_reading_dir}"
    COMMAND bn-builtin-pack --reading "${BN_READING_FONTS}" "${bn_presets}" "${BN_FONTS_DIR}" "${bn_reading_dir}"
    COMMAND ${CMAKE_COMMAND} -DSCRIPT_FONTS=ON -DCUSTOM_READING=ON "-DLICENSES=${bn_builtin_licenses}"
            "-DOUT=${bn_reading_dir}/fonts-notices.txt" -P "${CMAKE_CURRENT_SOURCE_DIR}/notices.cmake"
    DEPENDS bn-builtin-pack "${BN_READING_FONTS}" ${BN_FONT_FILES_noto} ${BN_FONT_FILES_barlow} ${bn_builtin_licenses}
    VERBATIM)
else()
  add_custom_target(fonts)
  add_dependencies(fonts builtin-fonts)
endif()

if(BN_SHAPING_CHECK)
  add_executable(bn-shape shape_main.cpp shaping_trial.cpp)
  target_include_directories(bn-shape PRIVATE "${BN_ROOT}/tools")
  target_link_libraries(bn-shape PRIVATE bn_fonts bn_host_files bn_options)
endif()
