# Sets the version values that CMake needs when it configures a build:
#
#   BN_VERSION_BASE    the release, for example "0.1.0-dev"
#   BN_COMMIT_TIME     the commit's time in seconds since the start of 1970 in
#                      UTC, or 0 if unknown
#   BN_VERSION_STRING  the release and the commit, for example
#                      "0.1.0-dev+5e068ca", for the name of a file
#
# After a commit, BN_COMMIT_TIME and BN_VERSION_STRING are out of date until
# CMake configures the build again. The version that the program reports stays
# current, because cmake/write_version.cmake reads the commit at every build.
set(BN_VERSION_BASE "0.1.0-dev")

find_package(Git QUIET)
set(_bn_commit "unknown")
set(BN_COMMIT_TIME 0)
if(GIT_FOUND)
  execute_process(
    COMMAND "${GIT_EXECUTABLE}" rev-parse --short HEAD
    WORKING_DIRECTORY "${BN_ROOT}"
    OUTPUT_VARIABLE _bn_commit_out
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
    RESULT_VARIABLE _bn_commit_result)
  if(_bn_commit_result EQUAL 0 AND _bn_commit_out)
    set(_bn_commit "${_bn_commit_out}")
  endif()
  execute_process(
    COMMAND "${GIT_EXECUTABLE}" show --no-patch --format=%ct HEAD
    WORKING_DIRECTORY "${BN_ROOT}"
    OUTPUT_VARIABLE _bn_commit_time_out
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
    RESULT_VARIABLE _bn_commit_time_result)
  if(_bn_commit_time_result EQUAL 0 AND _bn_commit_time_out MATCHES "^[0-9]+$")
    set(BN_COMMIT_TIME "${_bn_commit_time_out}")
  endif()
endif()
set(BN_VERSION_STRING "${BN_VERSION_BASE}+${_bn_commit}")
message(STATUS "Biblionaut version: ${BN_VERSION_STRING}")
