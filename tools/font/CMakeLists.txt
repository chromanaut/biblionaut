# bn-font: builds the fonts image (draw/font.h) from a preset's font files,
# rasterizing them with FreeType, and reports what an image holds.
#
# The code that builds the image is a library, so that the tests can call it
# without the program.
# bn-font computes how many bytes an image's pictures would occupy
# compressed with zlib: the computer's own, as the tests use it, or on
# Windows the one that third_party/zlib downloads.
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

# The fonts image, built only on request:
# `cmake --build <build> --target raster-fonts` writes <build>/fonts/fonts.bnfn,
# and beside it fonts-notices.txt, the licenses that go with an image that is
# given to anyone. Options given when the build is configured choose its
# typefaces:
#
#   BN_FONTS        noto (the default), plex or source: a preset here, in
#                   presets/, whose font files the build downloads
#                   (third_party/fonts); or the path of your own preset
#                   file, which names its own font files and its own sizes,
#                   and which the build uses alone. The build does not know
#                   those fonts' terms, so it writes no notices for them.
#   BN_FONTS_MONO   courier-prime (the default) for Courier Prime as the
#                   monospace face, or family for the monospace face of the
#                   preset's family. It has no effect on your own preset.
#
# Each preset here is combined from six files: the sizes
# (presets/ladder.preset), the family's faces, a monospace face, old-style
# figures (presets/oldstyle-figures.preset), small capitals
# (presets/small-capitals.preset) and symbols, with faces that draw them
# (presets/symbols.preset). The largest image, Noto with Noto Sans Mono, fits
# in the fonts partition (app/firmware/partitions.csv) with 0.6 MB to spare.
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
  # The font files of the family, of the monospace face, and of Noto, which
  # supplies the fallback's faces.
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
  # Notices from another preset would be wrong for this image.
  file(REMOVE "${bn_fonts_notices}")
  add_custom_target(raster-fonts DEPENDS "${bn_fonts_image}")
endif()

# A font and two read-only plans for the standalone X4 paragraph check.
add_executable(bn-paragraph-sample EXCLUDE_FROM_ALL paragraph_sample.cpp paragraph_trial.cpp)
target_link_libraries(bn-paragraph-sample PRIVATE bn_font_trials bn_host_files bn_font_tool bn_layout freetype bn_options)
add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/paragraph.bin"
  COMMAND bn-paragraph-sample "${BN_FONTS_DIR}/noto/NotoSans-Regular.ttf" "${CMAKE_BINARY_DIR}/paragraph.bin"
  DEPENDS bn-paragraph-sample "${BN_FONTS_DIR}/noto/NotoSans-Regular.ttf"
  VERBATIM)
add_custom_target(paragraph-sample DEPENDS "${CMAKE_BINARY_DIR}/paragraph.bin")

# The host comparisons use separate plans and seeds.
add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/serif.plan" "${CMAKE_BINARY_DIR}/serif.seed" "${CMAKE_BINARY_DIR}/body.seed"
  COMMAND bn-paragraph-sample "${BN_FONTS_DIR}/noto/NotoSerif-Regular.ttf" "${CMAKE_BINARY_DIR}/serif.plan"
          --reader "${CMAKE_BINARY_DIR}/serif.seed" "${CMAKE_BINARY_DIR}/body.seed"
  DEPENDS bn-paragraph-sample "${BN_FONTS_DIR}/noto/NotoSerif-Regular.ttf"
  VERBATIM)
add_custom_target(reader-plan DEPENDS "${CMAKE_BINARY_DIR}/serif.plan" "${CMAKE_BINARY_DIR}/serif.seed" "${CMAKE_BINARY_DIR}/body.seed")

# The reader partition and the shorter update that preserves its glyph cache.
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

# User files live outside the download cache and can change independently
# of the preset. Repack on each explicit request. Tests keep the Noto pack.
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
