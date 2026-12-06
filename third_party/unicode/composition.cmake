# Writes what the Unicode Character Database says of composition as C++,
# the lines of an array each, for composition.cpp to pack into its tables:
#
#   cmake -DDATA=UnicodeData.txt -DEXCLUSIONS=CompositionExclusions.txt
#         -DCLASSES=classes.inc -DPAIRS=pairs.inc -P composition.cmake
#
# CLASSES gets each character whose canonical combining class is not 0,
# with the class, in the order of their numbers: `{0x0300, 230},`.
#
# PAIRS gets each pair of characters that canonical composition makes one
# (a primary composite, UAX #15): the character, and the two its canonical
# decomposition is, `{0x00C0, 0x0041, 0x0300},`; in the order of the second
# and then of the first. Of the characters whose canonical decomposition is
# two, those are left out that CompositionExclusions.txt names, and those
# that are, or whose decomposition begins with, a character with a class.
# UnicodeData.txt gives a decomposition that is not canonical with a tag in
# angle brackets, and a range of characters by its first and last, none of
# which has a class or a decomposition: neither is picked out.
#
# Done here, as the build goes, rather than as composition.cpp compiles: a
# compiler holds what it works out as it compiles to a number of steps,
# fewer for some than this takes.
#
# A script run by itself has the policies of no version of CMake unless it
# says which, and so reads `if(... IN_LIST ...)` as CMake before 3.3 did:
# this one says the oldest the builds that run it ask for (the firmware's).
cmake_minimum_required(VERSION 3.22)

file(STRINGS "${DATA}" class_lines REGEX "^[0-9A-F]+;[^;]*;[^;]*;[1-9][0-9]*;")
set(classes "${class_lines}")
list(TRANSFORM classes REPLACE "^([0-9A-F]+);[^;]*;[^;]*;([0-9]+);.*$" "{0x\\1, \\2},")
set(with_class "${class_lines}")
list(TRANSFORM with_class REPLACE "^([0-9A-F]+);.*$" "\\1")
foreach(code IN LISTS with_class)
  set(bn_class_${code} TRUE)
endforeach()

file(STRINGS "${EXCLUSIONS}" excluded REGEX "^[0-9A-F]+")
list(TRANSFORM excluded REPLACE "^([0-9A-F]+).*$" "\\1")

# A number in hexadecimal as six digits, so that sorting text sorts numbers.
function(bn_six hex var)
  string(LENGTH "${hex}" length)
  math(EXPR missing "6 - ${length}")
  string(REPEAT "0" ${missing} zeros)
  set(${var} "${zeros}${hex}" PARENT_SCOPE)
endfunction()

file(STRINGS "${DATA}" decompositions REGEX "^[0-9A-F]+;[^;]*;[^;]*;[0-9]+;[^;]*;[0-9A-F]+ [0-9A-F]+;")
list(TRANSFORM decompositions REPLACE "^([0-9A-F]+);[^;]*;[^;]*;[0-9]+;[^;]*;([0-9A-F]+) ([0-9A-F]+);.*$"
     "\\1 \\2 \\3")
set(pairs "")
foreach(decomposition IN LISTS decompositions)
  string(REPLACE " " ";" parts "${decomposition}")
  list(GET parts 0 composite)
  list(GET parts 1 first)
  list(GET parts 2 second)
  if(composite IN_LIST excluded OR DEFINED bn_class_${composite} OR DEFINED bn_class_${first})
    continue()
  endif()
  bn_six(${second} second)
  bn_six(${first} first)
  list(APPEND pairs "${second} ${first} ${composite}")
endforeach()
list(SORT pairs)
list(TRANSFORM pairs REPLACE "^([0-9A-F]+) ([0-9A-F]+) ([0-9A-F]+)$" "{0x\\3, 0x\\2, 0x\\1},")

foreach(kind classes pairs)
  list(LENGTH ${kind} count)
  if(count EQUAL 0)
    message(FATAL_ERROR "composition.cmake: no ${kind} found in Unicode's data")
  endif()
endforeach()

function(bn_write path what lines)
  list(JOIN lines "\n" text)
  file(WRITE "${path}" "// ${what}, written by composition.cmake from Unicode's data. Not to be edited.\n${text}\n")
endfunction()
bn_write("${CLASSES}" "Each character with a canonical combining class, and the class" "${classes}")
bn_write("${PAIRS}" "Each pair that canonical composition makes one, and what it makes" "${pairs}")
