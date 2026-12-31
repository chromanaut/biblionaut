# Writes the license texts that a device shows (third_party/licenses/about) as
# C++, for settings/src/license_texts.cpp to compile in:
#
#   cmake -DTEXTS=third_party/licenses/about -DBYTES=bytes.inc
#         -DPARAGRAPHS=paragraphs.inc -DNUMBERS=numbers.inc -DNAMES=names.inc
#         -P texts.cmake
#
# Each line of a text is a paragraph, and an empty line stands between two
# parts of a text. Many licenses share paragraphs: several of the texts are the
# MIT License under different copyright lines. So the script writes each
# different paragraph once, which takes a third off the bytes.
#
# BYTES receives the bytes of every different paragraph, one after another,
# each byte as a character, `'\x41',`, because a number above 127 does not fit
# a `char`. PARAGRAPHS receives where each paragraph begins in them
# and how many bytes it has, `{1234, 56},`, and paragraph 0 is the empty one.
# NUMBERS receives each text's paragraphs by their numbers, `7,`, one text after
# another in the order of their names. NAMES receives each text's name, which is
# its file's without `.txt`, where its numbers begin and how many it has:
# `{"apache-2.0", 0, 66},`.
#
# The script reads each file as hexadecimal digits, two to a byte, because
# CMake's lists and strings give `;`, `[` and `\` meanings of their own, and
# license texts have all three.
#
# A script that runs by itself has the policies of no version of CMake unless it
# names one. This one names the oldest version that the builds that run it
# require (the firmware's).
cmake_minimum_required(VERSION 3.22)

file(GLOB files "${TEXTS}/*.txt")
list(SORT files)
if(NOT files)
  message(FATAL_ERROR "${TEXTS} holds no license text.")
endif()

set(bytes "")
set(paragraphs "{0, 0},\n")
set(numbers "")
set(names "")
set(paragraph_count 1)
set(byte_count 0)
set(number_count 0)
foreach(file IN LISTS files)
  get_filename_component(name "${file}" NAME)
  string(REGEX REPLACE "\\.txt$" "" name "${name}")
  file(READ "${file}" hex HEX)
  if(NOT hex MATCHES "0a$")
    message(FATAL_ERROR "${file} does not end with a line break.")
  endif()
  # Each line with its line break: any bytes but 0a, and then 0a. A match begins
  # where the one before it ended, so it never begins in the middle of a byte.
  string(REGEX MATCHALL "(0[0-9b-f]|[1-9a-f][0-9a-f])*0a" lines "${hex}")
  set(first ${number_count})
  foreach(line IN LISTS lines)
    # Without the line break, and without the carriage return that a checkout on
    # Windows may put before it.
    string(REGEX REPLACE "(0d)?0a$" "" line "${line}")
    if(line STREQUAL "")
      set(number 0)
    else()
      string(SHA1 key "${line}")
      if(NOT DEFINED bn_paragraph_${key})
        set(bn_paragraph_${key} ${paragraph_count})
        string(LENGTH "${line}" digits)
        math(EXPR size "${digits} / 2")
        string(REGEX REPLACE "(..)" "'\\\\x\\1'," line "${line}")
        string(APPEND bytes "${line}\n")
        string(APPEND paragraphs "{${byte_count}, ${size}},\n")
        math(EXPR byte_count "${byte_count} + ${size}")
        math(EXPR paragraph_count "${paragraph_count} + 1")
      endif()
      set(number ${bn_paragraph_${key}})
    endif()
    string(APPEND numbers "${number},")
    math(EXPR number_count "${number_count} + 1")
  endforeach()
  math(EXPR count "${number_count} - ${first}")
  string(APPEND numbers "\n")
  string(APPEND names "{\"${name}\", ${first}, ${count}},\n")
endforeach()

file(WRITE "${BYTES}" "${bytes}")
file(WRITE "${PARAGRAPHS}" "${paragraphs}")
file(WRITE "${NUMBERS}" "${numbers}")
file(WRITE "${NAMES}" "${names}")
