# Writes the Unicode Character Database's data on composition as C++, each
# kind as the lines of an array, for composition.cpp to pack into its
# tables:
#
#   cmake -DDATA=UnicodeData.txt -DEXCLUSIONS=CompositionExclusions.txt
#         -DCLASSES=classes.inc -DPAIRS=pairs.inc -P composition.cmake
#
# CLASSES receives each character whose canonical combining class is not 0,
# with the class, in the order of their numbers: `{0x0300, 230},`.
#
# PAIRS receives each pair of characters that canonical composition combines
# into one (a primary composite, UAX #15): the composite, and the two
# characters of its canonical decomposition, `{0x00C0, 0x0041, 0x0300},`,
# sorted by the second character and then by the first. Of the characters
# whose canonical decomposition is two characters, the script leaves out
# those that CompositionExclusions.txt names, those that have a class, and
# those whose decomposition begins with a character that has a class.
# UnicodeData.txt marks a decomposition that is not canonical with a tag in
# angle brackets, and gives a range of characters by its first and last
# character, and no character in such a range has a class or a
# decomposition. The script extracts neither kind of line.
#
# This script does the work during the build, rather than composition.cpp
# doing it as it compiles, because a compiler limits the number of steps it
# spends on what it computes while compiling, and some compilers allow fewer
# steps than this work takes.
#
# A script that runs by itself has the policies of no version of CMake
# unless it names one, and so reads `if(... IN_LIST ...)` as CMake before
# 3.3 did. This one names the oldest version that the builds that run it
# require (the firmware's).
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
