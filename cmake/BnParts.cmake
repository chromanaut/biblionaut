# The portable parts, in dependency order. Used by the host build and by the
# device build (app/firmware), so both compile the parts from one definition.
#
# Dependency rules. Each part can only include headers
# from the parts it links, because every part has its own include directory:
#
#   app/desktop, app/firmware  ->  app, checks, hw (the entry points)
#   app/firmware (book viewer), tools/font, bn_font_trials -> fonts
#   fonts     ->  layout, draw, epub (added when FreeType is available)
#   checks    ->  app, layout, draw, epub
#   app       ->  library, reader, trials (never hw, never checks)
#   library, reader, trials  ->  settings (never each other)
#   settings  ->  books, ui
#   books     ->  layout, draw, epub (never ui)
#   ui        ->  layout, draw, epub (never books, never hw)
#   layout    ->  draw, epub
#   epub, layout, draw  ->  core (never hw)
#   hw        ->  core
#
# A part may also include what the parts it links pass on: library, for
# example, uses books, ui, and core.
#
# hw is not added here: the host build adds the desktop port (hw/), the device
# build adds device support as an ESP-IDF component
# (app/firmware/components/bn_hw).
#
# Before the parts, bn_add_portable_parts adds the third-party code they
# use, which the files under third_party/ fetch and build: expat, for epub;
# Unicode's composition tables, for epub and layout; and the table of American
# English hyphenation patterns, for books and checks, which bn-hyphen generates
# during the build. The caller sets BN_HYPHEN to the bn-hyphen to run
# (third_party/hyph-en-us/CMakeLists.txt).
function(bn_add_portable_parts binary_root)
  add_subdirectory("${BN_ROOT}/third_party/expat" "${binary_root}/third_party/expat")
  add_subdirectory("${BN_ROOT}/third_party/unicode" "${binary_root}/third_party/unicode")
  add_subdirectory("${BN_ROOT}/third_party/hyph-en-us" "${binary_root}/third_party/hyph-en-us")
  foreach(part core epub draw layout ui books settings library reader trials app checks)
    add_subdirectory("${BN_ROOT}/${part}" "${binary_root}/${part}")
  endforeach()
endfunction()
