# Writes the version header (settings/version.h). reader/CMakeLists.txt runs this
# script at every build, because a commit, a pull or an edit does not make CMake
# configure the build again. The script rewrites the file only when the version
# changes, so an unchanged build compiles nothing.
#
#   cmake -DBN_ROOT=... -DBN_GIT=... -DBN_RELEASE=... -DBN_HEADER=... -P write_version.cmake
#
# BN_GIT may be empty. Outside a Git checkout, the commit is "unknown".
cmake_minimum_required(VERSION 3.22)

set(commit "unknown")
set(version_end "")
set(commit_end "")
if(BN_GIT)
  execute_process(
    COMMAND "${BN_GIT}" rev-parse --short HEAD
    WORKING_DIRECTORY "${BN_ROOT}"
    OUTPUT_VARIABLE head
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
    RESULT_VARIABLE head_result)
  # Without the optional locks, so that a build never blocks another Git command.
  # Untracked files do not count as changes: a source file is part of the build
  # only if a tracked file names it.
  execute_process(
    COMMAND "${BN_GIT}" --no-optional-locks status --porcelain --untracked-files=no
    WORKING_DIRECTORY "${BN_ROOT}"
    OUTPUT_VARIABLE changes
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
    RESULT_VARIABLE changes_result)
  if(head_result EQUAL 0 AND head AND changes_result EQUAL 0)
    set(commit "${head}")
    if(changes)
      set(version_end ".changed")
      set(commit_end ", with changes")
    endif()
  endif()
endif()

file(CONFIGURE OUTPUT "${BN_HEADER}" @ONLY CONTENT [[
#pragma once

// cmake/write_version.cmake writes this file.

namespace bn::reader {

inline constexpr const char* kBuildVersion = "@BN_RELEASE@+@commit@@version_end@";
inline constexpr const char* kBuildRelease = "@BN_RELEASE@";
inline constexpr const char* kBuildCommit = "@commit@@commit_end@";

}  // namespace bn::reader
]])
