# expat, the XML parser (https://libexpat.github.io), as Biblionaut builds it.
#
# None of expat is in this repository. The release named below is
# downloaded when the build is configured (cmake/BnDownload.cmake) and
# checked against the hash, and the four files of the library are compiled
# with the settings in expat_config.h, which is ours. The host build and the
# firmware build both come through here, so both have the same parser.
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
  # expat's own build is not used. Naming a directory that is not there
  # keeps FetchContent from running it.
  SOURCE_SUBDIR not-built-by-its-own-cmake)
FetchContent_MakeAvailable(expat)

add_library(bn_expat STATIC
  "${expat_SOURCE_DIR}/lib/xcs.c"
  "${expat_SOURCE_DIR}/lib/xmlparse.c"
  "${expat_SOURCE_DIR}/lib/xmlrole.c"
  "${expat_SOURCE_DIR}/lib/xmltok.c")
# expat_config.h comes from this directory. Those who use the library see
# its headers as a system's, so that their own warnings stop at the door.
target_include_directories(bn_expat PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(bn_expat SYSTEM PUBLIC "${expat_SOURCE_DIR}/lib")
if(WIN32)
  # On Windows expat's header takes the library for a DLL unless told
  # otherwise. And there expat salts its hash tables from the system's
  # random numbers whatever it is told (the salt is set all the same:
  # epub/xml.h), with a function that has a file of its own.
  target_compile_definitions(bn_expat PUBLIC XML_STATIC)
  target_sources(bn_expat PRIVATE "${expat_SOURCE_DIR}/lib/random_rand_s.c")
endif()
# It is not our code to tidy: its warnings are its maintainers' business.
target_compile_options(bn_expat PRIVATE -w)
# expat asks whoever builds it to turn off the compiler's assumptions about
# aliasing, which a few places in it break, so that GCC and clang do not
# miscompile it at -O2 (its Changes, 2.11.0). MSVC makes none.
if(NOT MSVC)
  target_compile_options(bn_expat PRIVATE -fno-strict-aliasing)
endif()
set_target_properties(bn_expat PROPERTIES C_CLANG_TIDY "" C_STANDARD 99 C_EXTENSIONS ON)
