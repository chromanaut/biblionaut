# tools: host programs. The scripts beside this file set up and drive the
# device build and run the checks; each program has its own subdirectory.
add_subdirectory(bundle)
add_subdirectory(css)
add_subdirectory(epub)
# bn-font needs FreeType, so two builds that need neither leave both out:
# the fuzzing build, and the firmware's build of its host tools.
if(BN_FONT_TOOL AND NOT BN_FUZZ)
  add_subdirectory(font)
endif()
add_subdirectory(gif)
add_subdirectory(hyphen)
add_subdirectory(jpeg)
add_subdirectory(lines)
add_subdirectory(pages)
add_subdirectory(png)
add_subdirectory(support)
add_subdirectory(svg)
add_subdirectory(trace)
add_subdirectory(xml)
add_subdirectory(zip)
