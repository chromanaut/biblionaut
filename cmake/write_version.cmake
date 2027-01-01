# Writes build_version.h, which settings/src/version.cpp includes.
# settings/CMakeLists.txt runs this script at every build, because CMake does
# not configure the build again after a commit, a pull, or an edit. The script
# rewrites the header only if the version changes, so that an unchanged build
# compiles nothing.
#
#   cmake -DBN_ROOT=... -DBN_GIT=... -DBN_RELEASE=... -DBN_HEADER=... -P write_version.cmake
#
# BN_GIT may be empty. Without Git, or outside a Git checkout, the script
# writes "unknown" as the commit.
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
  # --no-optional-locks keeps a build from blocking another Git command.
  # Untracked files do not count as changes, because a source file is part of
  # the build only if a tracked file names it.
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
