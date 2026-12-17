# Fuzz targets: one for each piece of code that reads bytes chosen by
# whoever made a book.
#
# A target is one function, LLVMFuzzerTestOneInput, which receives some
# bytes, passes them through the code it tests, and ends the program if
# that code does anything it should not: accesses memory outside its own or
# reaches undefined behavior (which the sanitizers catch), breaks one of
# its own promises, or does more work in one call than it states (which
# the target checks itself).
#
# In an ordinary build, each target is a program that runs once through
# the inputs kept for it in inputs/<name>, and CTest runs it as
# fuzz.<Name>. So both compilers keep building the targets, and a fault
# that an input once found stays found. In a build for fuzzing (BN_FUZZ),
# the build links the same function with the fuzzing engine, which
# generates new inputs for as long as it runs. tools/fuzz.py builds and
# runs the targets that way.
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
  # The test has the target's name with each word capitalized and no _
  # between them: fuzz.BookBundle for book_bundle.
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
    continue()  # A line of spaces, which the scripts that read the list skip too.
  endif()
  if(count LESS 4)
    message(FATAL_ERROR "${bn_fuzz_targets}: a line needs a name, a length, a dictionary and a library: ${line}")
  endif()
  list(POP_FRONT fields name longest dictionary)
  bn_add_fuzz_target(${name} "${fields}")
endforeach()
