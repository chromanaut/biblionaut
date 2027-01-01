# Extracts the case mappings from the Unicode Character Database, and writes
# each kind as the lines of a C++ array, which case.cpp packs into its tables:
#
#   cmake -DDATA=UnicodeData.txt -DSPECIAL=SpecialCasing.txt -DUPPER=upper.inc
#         -DLOWER=lower.inc -DTITLE=title.inc -DLONG=long.inc -P case.cmake
#
# UPPER and LOWER receive each character that has a simple uppercase or
# lowercase mapping in UnicodeData.txt, and the character that it maps to, in
# code point order: `{0x0061, 0x0041},`.
#
# TITLE receives each character whose simple titlecase mapping differs from
# its uppercase mapping, and the titlecase mapping, in the same order:
# `{0x01C4, 0x01C5},`. For every other character, the uppercase mapping is the
# titlecase mapping too. A character without an uppercase mapping maps to
# itself.
#
# LONG receives each mapping of SpecialCasing.txt to two or three characters
# that applies in every language and context: the kind (0 uppercase,
# 1 lowercase, 2 titlecase), the character, and the characters that it maps
# to, with a 0 in place of a missing third:
# `{0, 0x00DF, 0x0053, 0x0053, 0x0000},`. The lines are in order of kind, and
# then of character. The script leaves out the mappings that have a condition:
# the final sigma, and those of Lithuanian, Turkish, and Azeri. It also leaves
# out a mapping to one character, because UnicodeData.txt has the same mapping
# (the tests check this).
#
# A script does this work, and not constexpr code in case.cpp, because some
# compilers allow fewer constant-evaluation steps than the work needs.
#
# A script that `cmake -P` runs must state a CMake version. Otherwise CMake sets
# no policies. This script states the oldest version that its builds require
# (the firmware's).
cmake_minimum_required(VERSION 3.22)

# Matches the fields of UnicodeData.txt before the three case mappings: the
# character, and eleven more. CMake's regular expressions have no counted
# repetition.
set(field "[^;]*;")
set(before "^([0-9A-F]+);${field}${field}${field}${field}${field}${field}${field}${field}${field}${field}${field}")

file(STRINGS "${DATA}" upper REGEX "${before}[0-9A-F]+;")
list(TRANSFORM upper REPLACE "${before}([0-9A-F]+);.*$" "{0x\\1, 0x\\2},")

file(STRINGS "${DATA}" lower REGEX "${before}[0-9A-F]*;[0-9A-F]+;")
list(TRANSFORM lower REPLACE "${before}[0-9A-F]*;([0-9A-F]+);.*$" "{0x\\1, 0x\\2},")

file(STRINGS "${DATA}" titled REGEX "${before}[0-9A-F]*;[0-9A-F]*;[0-9A-F]+$")
list(TRANSFORM titled REPLACE "${before}([0-9A-F]*);[0-9A-F]*;([0-9A-F]+)$" "\\1 x\\2 \\3")
set(title "")
foreach(line IN LISTS titled)
  # The character, its uppercase mapping, and its titlecase mapping. An x
  # before the uppercase mapping keeps an empty mapping as an element of the
  # list.
  string(REPLACE " " ";" parts "${line}")
  list(GET parts 0 character)
  list(GET parts 1 uppercase)
  list(GET parts 2 titlecase)
  string(SUBSTRING "${uppercase}" 1 -1 uppercase)
  if(uppercase STREQUAL "")
    set(uppercase "${character}")
  endif()
  if(NOT titlecase STREQUAL uppercase)
    list(APPEND title "{0x${character}, 0x${titlecase}},")
  endif()
endforeach()

# Sets `var` to the hexadecimal number `hex` with six digits, so that the order
# of the text is the order of the numbers.
function(bn_six hex var)
  string(LENGTH "${hex}" length)
  math(EXPR missing "6 - ${length}")
  string(REPEAT "0" ${missing} zeros)
  set(${var} "${zeros}${hex}" PARENT_SCOPE)
endfunction()

# The lines of SpecialCasing.txt without a condition: the character, its
# lowercase, titlecase, and uppercase mappings, and the comment.
file(STRINGS "${SPECIAL}" special REGEX "^[0-9A-F]+; [0-9A-F ]*; [0-9A-F ]*; [0-9A-F ]*; #")
list(TRANSFORM special REPLACE "^([0-9A-F]+); ([0-9A-F ]*); ([0-9A-F ]*); ([0-9A-F ]*); #.*$" "\\1,\\4,\\2,\\3")
set(long "")
foreach(line IN LISTS special)
  string(REPLACE "," ";" parts "${line}")
  list(GET parts 0 character)
  bn_six(${character} sortable)
  # The mappings in the order of their kinds: uppercase, lowercase, titlecase.
  foreach(kind 0 1 2)
    math(EXPR at "${kind} + 1")
    list(GET parts ${at} mapped)
    string(REPLACE " " ";" mapped "${mapped}")
    list(LENGTH mapped count)
    if(count GREATER 3)
      message(FATAL_ERROR "case.cmake: ${character} maps to more than three characters")
    elseif(count GREATER 1)
      if(count EQUAL 2)
        list(APPEND mapped 0000)
      endif()
      list(TRANSFORM mapped PREPEND "0x")
      list(JOIN mapped ", " mapped)
      list(APPEND long "${kind} ${sortable} {${kind}, 0x${character}, ${mapped}},")
    endif()
  endforeach()
endforeach()
list(SORT long)
list(TRANSFORM long REPLACE "^[0-9] [0-9A-F]+ " "")

foreach(kind upper lower title long)
  list(LENGTH ${kind} count)
  if(count EQUAL 0)
    message(FATAL_ERROR "case.cmake: no ${kind} mappings found in Unicode's data")
  endif()
endforeach()

function(bn_write path what lines)
  list(JOIN lines "\n" text)
  file(WRITE "${path}" "// ${what}, written by case.cmake from Unicode's data. Not to be edited.\n${text}\n")
endfunction()
bn_write("${UPPER}" "Each character with a simple uppercase mapping, and the mapping" "${upper}")
bn_write("${LOWER}" "Each character with a simple lowercase mapping, and the mapping" "${lower}")
bn_write("${TITLE}" "Each character whose titlecase mapping is not its uppercase mapping, and the mapping" "${title}")
bn_write("${LONG}" "Each mapping to more than one character that holds everywhere: kind, character, mapping" "${long}")
