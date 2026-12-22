# FreeType as a device's render check builds it (BN_RENDER_CHECK in
# app/firmware/CMakeLists.txt): the same release that bn-font uses, compiled
# for the device with only what the check needs.
#
# None of FreeType is in this repository. This file downloads the release
# that version.cmake names, and compiles FreeType's own files with two
# settings files in place of FreeType's:
#
#   - device/freetype/config/ftmodule.h, Biblionaut's own list of the modules
#     to build: the TrueType and CFF readers, the hinter and the rasterizer;
#   - ftoption.h, which this file writes into the build directory: FreeType's
#     own file with the options below switched off. Each is a kind of font or
#     a feature that the check does not use, and switching it off removes its
#     code from the firmware. The hinter's CJK and Indic parts stay on
#     (AF_CONFIG_OPTION_CJK, AF_CONFIG_OPTION_INDIC): the hinter hints the
#     glyphs that it assigns to no script, such as small capitals and
#     ligatures, as CJK glyphs, and without that part it leaves them
#     unhinted, so a device would not draw them as bn-font does.
#     FT_CONFIG_OPTION_POSTSCRIPT_NAMES stays on too: the
#     CFF reader does not open a font without the module it builds. So does
#     TT_CONFIG_OPTION_POSTSCRIPT_NAMES, which that module's code refers to.
#     BN_FREETYPE_RENDER_POOL, if set, replaces FT_RENDER_POOL_SIZE, the
#     bytes of stack that the rasterizer works in: 16,384 in FreeType's own
#     file, and at least 2,048. For a glyph that needs more, the rasterizer
#     allocates its working memory instead, and frees it after the glyph.
#
# The build leaves out FreeType's ftsystem.c, which reads files and allocates
# with the C library: the check gives FreeType its fonts in memory and its
# own memory functions (tools/font/render_check.cpp).
include(BnDownload)
include(FetchContent)
include("${CMAKE_CURRENT_LIST_DIR}/version.cmake")
bn_download("https://download.savannah.gnu.org/releases/freetype/freetype-${bn_freetype_version}.tar.xz"
            ${bn_freetype_hash} bn_freetype_archive)
FetchContent_Declare(
  freetype
  URL "${bn_freetype_archive}"
  URL_HASH SHA256=${bn_freetype_hash}
  # This build does not use FreeType's own build. Naming a directory that
  # does not exist keeps FetchContent from running it.
  SOURCE_SUBDIR not-built-by-its-own-cmake)
FetchContent_MakeAvailable(freetype)

set(bn_freetype_options_off
  FT_CONFIG_OPTION_ENVIRONMENT_PROPERTIES
  FT_CONFIG_OPTION_USE_LZW
  FT_CONFIG_OPTION_USE_ZLIB
  FT_CONFIG_OPTION_ADOBE_GLYPH_LIST
  FT_CONFIG_OPTION_MAC_FONTS
  FT_CONFIG_OPTION_GUESSING_EMBEDDED_RFORK
  FT_CONFIG_OPTION_INCREMENTAL
  FT_CONFIG_OPTION_SVG
  TT_CONFIG_OPTION_EMBEDDED_BITMAPS
  TT_CONFIG_OPTION_COLOR_LAYERS
  TT_CONFIG_OPTION_SFNT_NAMES
  TT_CONFIG_OPTION_BYTECODE_INTERPRETER
  TT_CONFIG_OPTION_SUBPIXEL_HINTING
  TT_CONFIG_OPTION_GX_VAR_SUPPORT
  TT_CONFIG_OPTION_BDF)
file(READ "${freetype_SOURCE_DIR}/include/freetype/config/ftoption.h" bn_freetype_options)
foreach(option IN LISTS bn_freetype_options_off)
  string(REGEX REPLACE "\n#define ${option}([ \t][^\n]*)?\n" "\n/* Biblionaut's device build: ${option} is off. */\n"
         bn_freetype_options_changed "${bn_freetype_options}")
  if(bn_freetype_options_changed STREQUAL bn_freetype_options)
    message(FATAL_ERROR "FreeType's ftoption.h does not define ${option}: correct the list in ${CMAKE_CURRENT_LIST_FILE}")
  endif()
  set(bn_freetype_options "${bn_freetype_options_changed}")
endforeach()
if(BN_FREETYPE_RENDER_POOL)
  if(NOT BN_FREETYPE_RENDER_POOL MATCHES "^[1-9][0-9]*$" OR BN_FREETYPE_RENDER_POOL LESS 2048)
    message(FATAL_ERROR "BN_FREETYPE_RENDER_POOL is '${BN_FREETYPE_RENDER_POOL}': give a number of bytes, 2048 or more")
  endif()
  string(REGEX REPLACE "\n#define FT_RENDER_POOL_SIZE[ \t]+[0-9]+L\n" "\n#define FT_RENDER_POOL_SIZE  ${BN_FREETYPE_RENDER_POOL}L\n"
         bn_freetype_options_changed "${bn_freetype_options}")
  if(bn_freetype_options_changed STREQUAL bn_freetype_options AND NOT BN_FREETYPE_RENDER_POOL EQUAL 16384)
    message(FATAL_ERROR "FreeType's ftoption.h does not define FT_RENDER_POOL_SIZE as ${CMAKE_CURRENT_LIST_FILE} expects")
  endif()
  set(bn_freetype_options "${bn_freetype_options_changed}")
endif()
set(bn_freetype_settings "${CMAKE_BINARY_DIR}/bn_freetype_device")
file(CONFIGURE OUTPUT "${bn_freetype_settings}/freetype/config/ftoption.h" CONTENT "${bn_freetype_options}" @ONLY
     NEWLINE_STYLE LF)

set(bn_freetype_sources
  "${freetype_SOURCE_DIR}/src/autofit/autofit.c"
  "${freetype_SOURCE_DIR}/src/base/ftbase.c"
  "${freetype_SOURCE_DIR}/src/base/ftbbox.c"
  "${freetype_SOURCE_DIR}/src/base/ftbitmap.c"
  "${freetype_SOURCE_DIR}/src/base/ftdebug.c"
  "${freetype_SOURCE_DIR}/src/base/ftglyph.c"
  "${freetype_SOURCE_DIR}/src/base/ftinit.c"
  "${freetype_SOURCE_DIR}/src/cff/cff.c"
  "${freetype_SOURCE_DIR}/src/psaux/psaux.c"
  "${freetype_SOURCE_DIR}/src/pshinter/pshinter.c"
  "${freetype_SOURCE_DIR}/src/psnames/psnames.c"
  "${freetype_SOURCE_DIR}/src/sfnt/sfnt.c"
  "${freetype_SOURCE_DIR}/src/smooth/smooth.c"
  "${freetype_SOURCE_DIR}/src/truetype/truetype.c")
# The files named in BN_RENDER_CHECK_FREETYPE_IN_RAM are compiled into the
# firmware's main component instead, where a linker fragment places them in
# RAM (app/firmware/main/CMakeLists.txt): ESP-IDF applies fragments only to
# its components' libraries. The two libraries then refer to each other,
# which CMake allows for static libraries.
# A file that has a function named in BN_RENDER_CHECK_FUNCTIONS_IN_RAM goes
# there too, and the fragment places only those functions in RAM.
set(bn_freetype_in_ram "")
set(bn_freetype_parts_in_main ${BN_RENDER_CHECK_FREETYPE_IN_RAM})
foreach(bn_freetype_function IN LISTS BN_RENDER_CHECK_FUNCTIONS_IN_RAM)
  string(REGEX REPLACE ":.*" "" bn_freetype_part "${bn_freetype_function}")
  list(APPEND bn_freetype_parts_in_main "${bn_freetype_part}")
endforeach()
list(REMOVE_DUPLICATES bn_freetype_parts_in_main)
foreach(bn_freetype_part IN LISTS bn_freetype_parts_in_main)
  set(bn_freetype_found "")
  foreach(bn_freetype_source IN LISTS bn_freetype_sources)
    get_filename_component(bn_freetype_name "${bn_freetype_source}" NAME_WE)
    if(bn_freetype_name STREQUAL bn_freetype_part)
      set(bn_freetype_found "${bn_freetype_source}")
    endif()
  endforeach()
  if(NOT bn_freetype_found)
    message(FATAL_ERROR "BN_RENDER_CHECK_FREETYPE_IN_RAM names '${bn_freetype_part}', which is none of FreeType's "
                        "source files in third_party/freetype/device.cmake")
  endif()
  list(REMOVE_ITEM bn_freetype_sources "${bn_freetype_found}")
  list(APPEND bn_freetype_in_ram "${bn_freetype_found}")
endforeach()
add_library(bn_freetype_device STATIC ${bn_freetype_sources})
if(bn_freetype_in_ram)
  idf_component_get_property(bn_freetype_main main COMPONENT_LIB)
  target_sources(${bn_freetype_main} PRIVATE ${bn_freetype_in_ram})
  set_source_files_properties(${bn_freetype_in_ram} TARGET_DIRECTORY ${bn_freetype_main}
                              PROPERTIES COMPILE_OPTIONS "-w" COMPILE_DEFINITIONS FT2_BUILD_LIBRARY
                                         SKIP_LINTING ON)
  target_link_libraries(bn_freetype_device PRIVATE ${bn_freetype_main})
endif()
# The two settings files come before FreeType's own. Targets that use the
# library include its headers as system headers, so that the compiler reports
# no warnings from them.
target_include_directories(bn_freetype_device SYSTEM PUBLIC
  "${bn_freetype_settings}"
  "${CMAKE_CURRENT_LIST_DIR}/device"
  "${freetype_SOURCE_DIR}/include")
target_compile_definitions(bn_freetype_device PRIVATE FT2_BUILD_LIBRARY)
# It is not our code to tidy: its warnings are its maintainers' business.
target_compile_options(bn_freetype_device PRIVATE -w)
set_target_properties(bn_freetype_device PROPERTIES C_CLANG_TIDY "")
