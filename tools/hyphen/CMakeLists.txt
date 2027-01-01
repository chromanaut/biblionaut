# bn-hyphen builds the firmware's table of a language's hyphenation patterns, and
# hyphenates words with the firmware's code (docs/hyphenation.md).
#
# The code that builds the table is a library, so that the tests can call it.
add_library(bn_hyphen_tool STATIC
  pack.cpp)
# For includes of the form "hyphen/<file>.h".
target_include_directories(bn_hyphen_tool PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(bn_hyphen_tool
  PUBLIC bn_layout
  PRIVATE bn_options)

add_executable(bn-hyphen main.cpp)
target_link_libraries(bn-hyphen PRIVATE bn_host_files bn_hyphen_tool bn_options)
