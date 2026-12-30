# Extracts the data for canonical composition from the Unicode Character
# Database, and writes each kind as the lines of a C++ array, which
# composition.cpp packs into its tables:
#
#   cmake -DDATA=UnicodeData.txt -DEXCLUSIONS=CompositionExclusions.txt
#         -DCLASSES=classes.inc -DPAIRS=pairs.inc -DMARKS=marks.inc
#         -P composition.cmake
#
# CLASSES receives each character whose canonical combining class is not 0,
# and the class, in code point order: `{0x0300, 230},`.
#
# PAIRS receives each pair of characters that canonical composition combines
# into one, a primary composite (UAX #15). Each line has the composite and the
# two characters of its canonical decomposition, `{0x00C0, 0x0041, 0x0300},`.
# The lines are in order of the second character, and then of the first.
#
# MARKS receives each combining mark, a character whose general category is Mn,
# Mc, or Me, in order: `0x0300,`.
#
# Of the characters whose canonical decomposition has two characters, the
# script leaves out those that CompositionExclusions.txt names, those whose own
# class is not 0, and those whose decomposition begins with a character whose
# class is not 0. It also skips each decomposition that UnicodeData.txt marks
# with a tag in angle brackets, because those are not canonical. UnicodeData.txt
# lists only the first and last character of some ranges. The script needs
# nothing from those ranges, because their characters have no class other than
# 0 and no decomposition, and are not combining marks.
#
# A script does this work, and not constexpr code in composition.cpp, because
# some compilers allow fewer constant-evaluation steps than the work needs.
#
# A script that `cmake -P` runs must state a CMake version. Otherwise CMake sets
# no policies, and reads `if(... IN_LIST ...)` as versions before 3.3 did. This
# script states the oldest version that its builds require (the firmware's).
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

# Sets `var` to the hexadecimal number `hex` with six digits, so that the order
# of the text is the order of the numbers.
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

file(STRINGS "${DATA}" marks REGEX "^[0-9A-F]+;[^;]*;M[nce];")
list(TRANSFORM marks REPLACE "^([0-9A-F]+);.*$" "0x\\1,")

foreach(kind classes pairs marks)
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
bn_write("${MARKS}" "Each combining mark" "${marks}")
