# expat (https://libexpat.github.io), the XML parser.
#
# expat is not in this repository. At configure time, the build downloads
# the release named below and checks it against its SHA-256
# (cmake/BnDownload.cmake). It then compiles expat's sources with
# Biblionaut's own settings, expat_config.h. The host and firmware builds
# both use this file, so both have the same parser.
#
# To use another release, change the version and the hash together. The hash
# is the SHA-256 of the .tar.xz on expat's releases page.
include(BnDownload)
include(FetchContent)
set(bn_expat_version 2.11.0)
set(bn_expat_hash 61e7614b602201c28a189dafee78f5bceaee192bbde46a930752ff09cf5542fa)
string(REPLACE "." "_" bn_expat_tag "R_${bn_expat_version}")
bn_download("https://github.com/libexpat/libexpat/releases/download/${bn_expat_tag}/expat-${bn_expat_version}.tar.xz"
            ${bn_expat_hash} bn_expat_archive)
FetchContent_Declare(
  expat
  URL "${bn_expat_archive}"
  URL_HASH SHA256=${bn_expat_hash}
  # A directory that does not exist stops FetchContent from running expat's
  # own build.
  SOURCE_SUBDIR not-built-by-its-own-cmake)
FetchContent_MakeAvailable(expat)

add_library(bn_expat STATIC
  "${expat_SOURCE_DIR}/lib/xcs.c"
  "${expat_SOURCE_DIR}/lib/xmlparse.c"
  "${expat_SOURCE_DIR}/lib/xmlrole.c"
  "${expat_SOURCE_DIR}/lib/xmltok.c")
# expat_config.h is in this directory. SYSTEM suppresses the compiler's
# warnings about expat's headers in the targets that include them.
target_include_directories(bn_expat PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(bn_expat SYSTEM PUBLIC "${expat_SOURCE_DIR}/lib")
if(WIN32)
  # On Windows, expat's header assumes a DLL unless XML_STATIC is defined.
  # expat also always compiles in the code that gets a salt for its hash tables
  # from the system's random numbers, which needs random_rand_s.c. The code is
  # unused, because the parser sets the salt itself (epub/src/xml.cpp).
  target_compile_definitions(bn_expat PUBLIC XML_STATIC)
  target_sources(bn_expat PRIVATE "${expat_SOURCE_DIR}/lib/random_rand_s.c")
endif()
# Third-party code: this build reports no warnings and runs no clang-tidy.
target_compile_options(bn_expat PRIVATE -w)
# expat violates the strict aliasing rules in a few places, and GCC and clang
# may miscompile that code at -O2. expat's maintainers therefore recommend this
# flag to everyone who embeds expat (its Changes file, 2.11.0). MSVC does not
# optimize by those rules.
if(NOT MSVC)
  target_compile_options(bn_expat PRIVATE -fno-strict-aliasing)
endif()
set_target_properties(bn_expat PROPERTIES C_CLANG_TIDY "" C_STANDARD 99 C_EXTENSIONS ON)
