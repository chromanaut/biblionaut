# The portable parts, in dependency order. Used by the host build and by the
# device build (app/firmware), so both compile the parts from one definition.
#
# Dependency rules. Each part can only include headers
# from the parts it links, because every part has its own include directory:
#
#   app     ->  checks, reader, ui, hw (the entry points)
#   checks  ->  reader, layout, draw, epub
#   reader  ->  ui, layout, draw, epub (never hw, never checks)
#   ui      ->  layout, draw, epub (never reader, never hw)
#   layout  ->  draw, epub
#   epub, layout, draw  ->  core   (never hw)
#   hw      ->  core
#
# reader is two libraries, and the one with the pieces that need no screen
# does not link ui (reader/CMakeLists.txt).
#
# hw is not added here: the host build adds the desktop port (hw/), the device
# build adds device support as an ESP-IDF component
# (app/firmware/components/bn_hw).
#
# Before the parts, bn_add_portable_parts adds the third-party code they
# use, which the files under third_party/ fetch and build: expat and
# Unicode's composition tables, for epub, and the table of American English
# hyphenation patterns, for reader and checks, which bn-hyphen generates during the
# build. The caller sets BN_HYPHEN to the bn-hyphen to run
# (third_party/hyph-en-us/CMakeLists.txt).
function(bn_add_portable_parts binary_root)
  add_subdirectory("${BN_ROOT}/third_party/expat" "${binary_root}/third_party/expat")
  add_subdirectory("${BN_ROOT}/third_party/unicode" "${binary_root}/third_party/unicode")
  add_subdirectory("${BN_ROOT}/third_party/hyph-en-us" "${binary_root}/third_party/hyph-en-us")
  foreach(part core epub draw layout ui reader checks)
    add_subdirectory("${BN_ROOT}/${part}" "${binary_root}/${part}")
  endforeach()
endfunction()
