# bn_options: language rules and warnings shared by every Biblionaut target.
# Link it PRIVATE so the flags do not leak into third-party code.
#
# C++23, no exceptions, no RTTI. C++23 is the newest standard that CMake can
# request from every compiler that builds this code. CMake has no C++26 mode
# for MSVC, nor for GCC before 14, such as Ubuntu 24.04's own GCC, which
# builds the firmware's host tools. (ESP-IDF builds the firmware itself as
# GNU C++26, regardless of the standard that the build requests.)
add_library(bn_options INTERFACE)
target_compile_features(bn_options INTERFACE cxx_std_23)
if(MSVC)
  # The same rules in MSVC's flags. /permissive- and /Zc:__cplusplus make
  # MSVC follow the standard, and /utf-8 makes it read the sources as UTF-8.
  # _HAS_EXCEPTIONS=0 tells the standard library that exceptions are
  # disabled. Warning C4324 reports the padding that alignas() requests,
  # which is the padding the code wants, so the build disables it.
  # _CRT_SECURE_NO_WARNINGS stops MSVC from warning about the C library
  # calls that it would replace with its own (getenv, fopen): the code keeps
  # them, because every other system has them.
  target_compile_options(bn_options INTERFACE /W4 /permissive- /Zc:__cplusplus /utf-8 /GR- /EHs-c- /wd4324)
  target_compile_definitions(bn_options INTERFACE _HAS_EXCEPTIONS=0 _CRT_SECURE_NO_WARNINGS)
  if(BN_WERROR)
    target_compile_options(bn_options INTERFACE /WX)
  endif()
else()
  target_compile_options(bn_options INTERFACE
    -fno-exceptions
    -fno-rtti
    -Wall
    -Wextra
    -Wpedantic
    -Wshadow
    -Wconversion)
  if(BN_WERROR)
    target_compile_options(bn_options INTERFACE -Werror)
  endif()
endif()

# How much timing trace is compiled in: 0 none, 1 top-level spans only,
# 2 detailed spans, 3 additional reader profiling.
# Left empty, core/trace.h picks its default (2).
set(BN_TRACE_LEVEL "" CACHE STRING "Trace level compiled in: 0, 1, 2 or 3 (empty: the default, 2)")
if(NOT BN_TRACE_LEVEL STREQUAL "")
  target_compile_definitions(bn_options INTERFACE BN_TRACE_LEVEL=${BN_TRACE_LEVEL})
endif()
