# Writes the Unicode Character Database's case mappings as C++, each kind as
# the lines of an array, for case.cpp to pack into its tables:
#
#   cmake -DDATA=UnicodeData.txt -DSPECIAL=SpecialCasing.txt -DUPPER=upper.inc
#         -DLOWER=lower.inc -DTITLE=title.inc -DLONG=long.inc -P case.cmake
#
# UPPER and LOWER receive each character that UnicodeData.txt gives a simple
# uppercase or lowercase mapping, with the character it maps to, in the
# order of their numbers: `{0x0061, 0x0041},`.
#
# TITLE receives each character whose simple titlecase mapping differs from
# its uppercase mapping, with its titlecase mapping, in the same order:
# `{0x01C4, 0x01C5},`. UnicodeData.txt leaves a character's titlecase field
# empty where it is the uppercase mapping, and a character with neither maps
# to itself, so for most characters the uppercase mapping is the titlecase
# mapping too.
#
# LONG receives each mapping of SpecialCasing.txt that holds in every
# language and context and maps a character to more than one character,
# which UnicodeData.txt has no field for: the kind (0 uppercase, 1
# lowercase, 2 titlecase), the character, and the two or three characters
# it maps to, with a 0 after two, `{0, 0x00DF, 0x0053, 0x0053, 0x0000},`,
# sorted by kind and then by character. The script leaves out the mappings
# that SpecialCasing.txt gives with a condition: the final sigma, and those
# of Lithuanian, Turkish and Azeri. Each mapping of the file that holds
# everywhere and maps to one character is the same as UnicodeData.txt's, as
# the tests check.
#
# This script does the work during the build, rather than case.cpp doing it
# as it compiles, because a compiler limits the number of steps it spends on
# what it computes while compiling, and some compilers allow fewer steps
# than this work takes.
#
# A script that runs by itself has the policies of no version of CMake
# unless it names one. This one names the oldest version that the builds
# that run it require (the firmware's).
cmake_minimum_required(VERSION 3.22)

# The fields of UnicodeData.txt before the three case mappings, the twelfth
# to the fourteenth: the character, and eleven more. CMake's regular
# expressions have no counted repetition.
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
  # The character, its uppercase mapping (after an x, so that an empty one is
  # still a field), and its titlecase mapping.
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

# A number in hexadecimal as six digits, so that sorting text sorts numbers.
function(bn_six hex var)
  string(LENGTH "${hex}" length)
  math(EXPR missing "6 - ${length}")
  string(REPEAT "0" ${missing} zeros)
  set(${var} "${zeros}${hex}" PARENT_SCOPE)
endfunction()

# The lines of SpecialCasing.txt that give no condition: the character, then
# its lowercase, titlecase and uppercase mappings, and then the comment.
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
