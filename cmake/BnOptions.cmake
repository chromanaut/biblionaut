# bn_options: the language rules and warnings of every Biblionaut target.
# Link it PRIVATE so that third-party code does not receive its flags.
#
# The code is C++23 without exceptions or RTTI. C++23 is the newest standard
# that CMake can request from every compiler that builds this code. CMake has
# no C++26 mode for MSVC or for GCC before version 14, and such a GCC builds
# the firmware's host tools on Ubuntu 24.04. ESP-IDF compiles the firmware
# itself as GNU C++26, whatever standard the build requests.
add_library(bn_options INTERFACE)
target_compile_features(bn_options INTERFACE cxx_std_23)
if(MSVC)
  # These flags set the same rules for MSVC. /permissive- and /Zc:__cplusplus
  # make MSVC follow the standard, and /utf-8 makes it read the sources as
  # UTF-8.
  #
  # _HAS_EXCEPTIONS=0 tells the standard library that exceptions are
  # disabled. /wd4324 turns off a warning about the padding that alignas()
  # adds, which the code intends. _CRT_SECURE_NO_WARNINGS turns off warnings
  # that recommend Microsoft's replacements for getenv and fopen, which other
  # systems do not have.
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

# Selects the trace spans to compile in: 0 none, 1 top-level spans only,
# 2 detailed spans, 3 additional profiling of the book viewer. If the value is
# empty, core/trace.h uses its default.
set(BN_TRACE_LEVEL "" CACHE STRING "Trace level compiled in: 0, 1, 2 or 3 (empty: the default, 2)")
if(NOT BN_TRACE_LEVEL STREQUAL "")
  target_compile_definitions(bn_options INTERFACE BN_TRACE_LEVEL=${BN_TRACE_LEVEL})
endif()
