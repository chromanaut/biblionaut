# Adds the portable parts, in dependency order. The host build and the
# firmware build (app/firmware) both use this definition.
#
# Every part has its own include directory, so a part can include headers only
# from the parts that it links (docs/architecture.md):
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
# A part also passes on the parts that it links: library, for example, uses
# books, ui, and core.
#
# The caller adds hw: the host build adds the desktop port (hw/), and the
# firmware build adds an ESP-IDF component (app/firmware/components/bn_hw).
#
# bn_add_portable_parts first adds the third-party code that the parts use:
# expat for epub, Unicode's composition and case tables for epub and layout,
# and the American English hyphenation table for books, reader, and checks.
# bn-hyphen generates that table during the build. Before the call, set
# BN_HYPHEN to the bn-hyphen program to run
# (third_party/hyph-en-us/CMakeLists.txt).
function(bn_add_portable_parts binary_root)
  add_subdirectory("${BN_ROOT}/third_party/expat" "${binary_root}/third_party/expat")
  add_subdirectory("${BN_ROOT}/third_party/unicode" "${binary_root}/third_party/unicode")
  add_subdirectory("${BN_ROOT}/third_party/hyph-en-us" "${binary_root}/third_party/hyph-en-us")
  foreach(part core epub draw layout ui books settings library reader trials app checks)
    add_subdirectory("${BN_ROOT}/${part}" "${binary_root}/${part}")
  endforeach()
endfunction()
