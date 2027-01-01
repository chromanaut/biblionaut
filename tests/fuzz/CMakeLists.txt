# Builds the fuzz targets, which docs/fuzzing.md describes.
#
# In an ordinary build, each target is a program that runs once through the
# inputs in inputs/<name>, and CTest runs it as fuzz.<Name>. In a build for
# fuzzing (BN_FUZZ), which tools/fuzz.py makes, the target is linked with the
# fuzzing engine instead, and has no test.
add_custom_target(fuzz_targets)

# targets.txt lists the targets, and describes its columns.
set(bn_fuzz_targets ${CMAKE_CURRENT_SOURCE_DIR}/targets.txt)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${bn_fuzz_targets})

function(bn_add_fuzz_target name libraries)
  add_executable(fuzz_${name} ${name}_fuzz.cpp)
  target_include_directories(fuzz_${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../support)
  target_link_libraries(fuzz_${name} PRIVATE ${libraries} bn_core_runtime bn_options ZLIB::ZLIB)
  add_dependencies(fuzz_targets fuzz_${name})
  if(BN_FUZZ)
    target_link_options(fuzz_${name} PRIVATE -fsanitize=fuzzer)
    return()
  endif()
  target_sources(fuzz_${name} PRIVATE replay_main.cpp)
  # The test's name has each word of the target's name capitalized, with no _
  # between the words: fuzz.BookBundle for book_bundle.
  string(REPLACE "_" ";" words ${name})
  set(test fuzz.)
  foreach(word IN LISTS words)
    string(SUBSTRING ${word} 0 1 first)
    string(SUBSTRING ${word} 1 -1 rest)
    string(TOUPPER ${first} first)
    string(APPEND test ${first}${rest})
  endforeach()
  add_test(NAME ${test} COMMAND fuzz_${name} ${CMAKE_CURRENT_SOURCE_DIR}/inputs/${name})
  set_tests_properties(${test} PROPERTIES ENVIRONMENT "ASAN_OPTIONS=${bn_test_asan_options}")
endfunction()

file(STRINGS ${bn_fuzz_targets} lines REGEX "^[^#]")
foreach(line IN LISTS lines)
  separate_arguments(fields UNIX_COMMAND "${line}")
  list(LENGTH fields count)
  if(count EQUAL 0)
    continue()  # A line of spaces. The scripts that read the list skip it too.
  endif()
  if(count LESS 4)
    message(FATAL_ERROR "${bn_fuzz_targets}: a line needs a name, a length, a dictionary and a library: ${line}")
  endif()
  list(POP_FRONT fields name longest dictionary)
  bn_add_fuzz_target(${name} "${fields}")
endforeach()
