# expat, the XML parser (https://libexpat.github.io), as Biblionaut builds it.
#
# None of expat is in this repository. When the build is configured, it
# downloads the release named below (cmake/BnDownload.cmake), checks it
# against the hash, and compiles the library's four files with the settings
# in expat_config.h, which is Biblionaut's own file. The host build and the
# firmware build both use this file, so both have the same parser.
#
# To move to another release: change the version and the hash together.
# The hash is the SHA-256 of the .tar.xz on expat's releases page.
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
  # This build does not use expat's own build. Naming a directory that does
  # not exist keeps FetchContent from running it.
  SOURCE_SUBDIR not-built-by-its-own-cmake)
FetchContent_MakeAvailable(expat)

add_library(bn_expat STATIC
  "${expat_SOURCE_DIR}/lib/xcs.c"
  "${expat_SOURCE_DIR}/lib/xmlparse.c"
  "${expat_SOURCE_DIR}/lib/xmlrole.c"
  "${expat_SOURCE_DIR}/lib/xmltok.c")
# expat_config.h comes from this directory. Targets that use the library
# include its headers as system headers, so that the compiler reports no
# warnings from them.
target_include_directories(bn_expat PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(bn_expat SYSTEM PUBLIC "${expat_SOURCE_DIR}/lib")
if(WIN32)
  # On Windows, expat's header assumes that the library is a DLL unless
  # XML_STATIC says otherwise. On Windows, expat also salts its hash tables
  # from the system's random numbers whatever its settings say (epub/xml.h
  # sets the salt anyway), with a function in a separate file.
  target_compile_definitions(bn_expat PUBLIC XML_STATIC)
  target_sources(bn_expat PRIVATE "${expat_SOURCE_DIR}/lib/random_rand_s.c")
endif()
# It is not our code to tidy: its warnings are its maintainers' business.
target_compile_options(bn_expat PRIVATE -w)
# expat asks anyone who builds it to turn off the compiler's assumptions
# about aliasing, which a few places in expat break, so that GCC and clang
# do not miscompile it at -O2 (its Changes, 2.11.0). MSVC makes no such
# assumptions.
if(NOT MSVC)
  target_compile_options(bn_expat PRIVATE -fno-strict-aliasing)
endif()
set_target_properties(bn_expat PROPERTIES C_CLANG_TIDY "" C_STANDARD 99 C_EXTENSIONS ON)
