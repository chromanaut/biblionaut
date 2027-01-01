# FreeType (https://freetype.org) for the host build, where bn-font
# (tools/font) and the tests draw the glyphs of font files with it.
# device.cmake compiles the same release for the firmware.
#
# FreeType is not in this repository. At configure time, the build downloads
# the release that version.cmake names and checks it against its SHA-256
# (cmake/BnDownload.cmake). FreeType's own CMake files then build a static
# library, without the optional libraries (zlib, bzip2, libpng, HarfBuzz, and
# Brotli), because the fonts that bn-font reads do not need them.
include(BnDownload)
include(FetchContent)
include("${CMAKE_CURRENT_LIST_DIR}/version.cmake")
bn_download("https://download.savannah.gnu.org/releases/freetype/freetype-${bn_freetype_version}.tar.xz"
            ${bn_freetype_hash} bn_freetype_archive)
FetchContent_Declare(
  freetype
  URL "${bn_freetype_archive}"
  URL_HASH SHA256=${bn_freetype_hash}
  # Suppresses warnings about its headers in the targets that include them.
  SYSTEM
  EXCLUDE_FROM_ALL)

set(FT_DISABLE_ZLIB ON)
set(FT_DISABLE_BZIP2 ON)
set(FT_DISABLE_PNG ON)
set(FT_DISABLE_HARFBUZZ ON)
set(FT_DISABLE_BROTLI ON)
set(FT_DISABLE_HVF ON)
set(SKIP_INSTALL_ALL ON)
set(BUILD_SHARED_LIBS OFF)

# Builds FreeType without Biblionaut's own options: without the sanitizers,
# which would stop the program at a finding in FreeType, and without warnings
# or clang-tidy.
set_property(DIRECTORY PROPERTY COMPILE_OPTIONS "")
set_property(DIRECTORY PROPERTY LINK_OPTIONS "")
set(CMAKE_C_CLANG_TIDY "")
set(CMAKE_CXX_CLANG_TIDY "")
FetchContent_MakeAvailable(freetype)
target_compile_options(freetype PRIVATE -w)
