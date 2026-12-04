# bn_options: language rules and warnings shared by every Biblionaut target.
# Link it PRIVATE so the flags do not leak into third-party code.
#
# C++23, no exceptions, no RTTI. C++23 is the newest standard CMake can ask
# of every compiler that builds this: it has no C++26 mode for MSVC, nor for
# GCC before 14, as Ubuntu 24.04's own, which builds the firmware's host
# tools. (ESP-IDF builds the firmware itself as GNU C++26, whatever it is
# told.)
add_library(bn_options INTERFACE)
target_compile_features(bn_options INTERFACE cxx_std_23)
if(MSVC)
  # The same rules in MSVC's words. /permissive- and /Zc:__cplusplus hold
  # it to the standard, and /utf-8 reads the sources as what they are.
  # Without exceptions the standard library is told there are none
  # (_HAS_EXCEPTIONS=0). C4324 is the padding alignas() asks for, which is
  # what it is asked for. The C library's calls that MSVC would have
  # replaced by its own (getenv, fopen) are the ones every other system has.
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
# 2 everything. Left empty, core/trace.h picks its default (2).
set(BN_TRACE_LEVEL "" CACHE STRING "Trace level compiled in: 0, 1 or 2 (empty: the default, 2)")
if(NOT BN_TRACE_LEVEL STREQUAL "")
  target_compile_definitions(bn_options INTERFACE BN_TRACE_LEVEL=${BN_TRACE_LEVEL})
endif()
