# The host build: the portable parts, the desktop hardware port, the desktop
# application, the tools, and the tests. app/firmware is a separate ESP-IDF
# project that uses the same definitions of the parts (docs/building.md).
cmake_minimum_required(VERSION 3.25)
# Only third-party code, such as expat, needs C.
project(biblionaut VERSION 0.1.0 LANGUAGES C CXX)

option(BN_CCACHE "Reuse compiled files with ccache when installed" ON)
option(BN_BUILD_TESTS "Build the host test suite" ON)
option(BN_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer (with MSVC, AddressSanitizer alone)" OFF)
option(BN_THREAD_SANITIZER "Build with ThreadSanitizer, which no other sanitizer can share a build with (the threads preset)" OFF)
option(BN_WERROR "Treat warnings as errors" ON)
option(BN_CLANG_TIDY "Run clang-tidy on Biblionaut's own sources as they compile" OFF)
option(BN_FUZZ "Build the fuzz targets with a fuzzing engine, to look for new inputs (tools/fuzz.py)" OFF)
option(BN_DESKTOP_WINDOW "Give the desktop application a window (--window), made with SDL, which is fetched and built" OFF)
option(BN_FONT_TOOL "Build bn-font, which makes the fonts image; FreeType is fetched and built for it" ON)

set(CMAKE_CXX_EXTENSIONS OFF)  # -std=c++23, not gnu++23

if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 4)
  # The Developer PowerShell and the Developer Command Prompt for Visual Studio
  # select the 32-bit compiler by default. This code does not support it.
  message(FATAL_ERROR
    "This is Visual Studio's compiler for 32-bit Windows. Configure again from the \"x64 Native Tools Command "
    "Prompt for VS\", or on a computer with an ARM processor the \"ARM64 Native Tools Command Prompt for VS\", "
    "after deleting this build's folder (docs/building.md, On Windows).")
endif()

set(BN_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
list(APPEND CMAKE_MODULE_PATH "${BN_ROOT}/cmake")

# This block does not replace a compiler launcher that a developer or a
# toolchain file has set.
if(BN_CCACHE AND NOT BN_CLANG_TIDY AND NOT BN_FUZZ)
  find_program(bn_ccache ccache NO_CACHE)
  if(bn_ccache AND CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND CMAKE_GENERATOR MATCHES "^Ninja")
    # /Zi writes the debug information of many objects to one PDB. With /Z7,
    # each object contains its own debug information, so ccache can restore one
    # object without the others.
    if(NOT DEFINED CMAKE_MSVC_DEBUG_INFORMATION_FORMAT AND
       NOT DEFINED CMAKE_C_COMPILER_LAUNCHER AND NOT DEFINED CMAKE_CXX_COMPILER_LAUNCHER)
      set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
      set(CMAKE_C_COMPILER_LAUNCHER "${bn_ccache}")
      set(CMAKE_CXX_COMPILER_LAUNCHER "${bn_ccache}")
    endif()
  elseif(bn_ccache AND UNIX)
    # CCACHE_BASEDIR makes paths relative, so that two worktrees with the same
    # preset share their objects. The prefix map does the same for the build
    # directory in debug information, which would otherwise name the worktree
    # that compiled the object.
    foreach(language C CXX)
      if(NOT DEFINED CMAKE_${language}_COMPILER_LAUNCHER AND CMAKE_${language}_COMPILER_ID MATCHES "GNU|Clang")
        set(CMAKE_${language}_COMPILER_LAUNCHER env "CCACHE_BASEDIR=${BN_ROOT}" "${bn_ccache}")
        add_compile_options("$<$<COMPILE_LANGUAGE:${language}>:-fdebug-prefix-map=${CMAKE_BINARY_DIR}=.>")
      endif()
    endforeach()
  endif()
endif()

if(BN_SANITIZE AND MSVC)
  # MSVC has AddressSanitizer but no undefined-behavior sanitizer, so only the
  # macOS and Linux builds catch undefined behavior. AddressSanitizer does not
  # work with the run-time checks of CMake's debug flags (/RTC1) or with
  # incremental linking, so this build turns both off.
  add_compile_options(/fsanitize=address)
  add_link_options(/INCREMENTAL:NO)
  foreach(language C CXX)
    string(REPLACE "/RTC1" "" CMAKE_${language}_FLAGS_DEBUG "${CMAKE_${language}_FLAGS_DEBUG}")
  endforeach()
elseif(BN_SANITIZE)
  # -fno-sanitize=vptr turns off a check that reads an object's RTTI, which
  # this code is compiled without. GoogleTest is compiled with RTTI, so the
  # check would report each object of a test class as having an invalid vptr.
  #
  # -fno-sanitize-recover makes a finding end the program, and so fail the
  # test. By default, the sanitizer prints the finding and the program
  # continues.
  set(bn_sanitize_flags -fsanitize=address,undefined -fno-sanitize=vptr -fno-sanitize-recover=undefined)
  add_compile_options(${bn_sanitize_flags} -fno-omit-frame-pointer)
  add_link_options(${bn_sanitize_flags})
endif()

if(BN_THREAD_SANITIZER)
  # ThreadSanitizer reports a data race even if the test's result is correct.
  # A program with a race fails at its exit (on macOS, it aborts), and so
  # fails its test (docs/checks.md, Two tasks at once).
  if(BN_SANITIZE OR BN_FUZZ OR MSVC)
    message(FATAL_ERROR "BN_THREAD_SANITIZER is a build of its own: not with BN_SANITIZE or BN_FUZZ, nor with MSVC")
  endif()
  add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
  add_link_options(-fsanitize=thread)
endif()

if(BN_FUZZ)
  # This build links the fuzz targets (tests/fuzz) with libFuzzer, LLVM's
  # fuzzing engine, which generates new inputs. It instruments all code, so
  # that the engine sees which code an input reaches. In every other build,
  # the targets only run the inputs in the repository. Apple's compiler lacks
  # the engine, so tools/fuzz.py finds the LLVM that the format check uses.
  if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR
      "BN_FUZZ needs LLVM's clang, which has the fuzzing engine; this is ${CMAKE_CXX_COMPILER_ID}. "
      "tools/fuzz.py configures the build with the right one.")
  endif()
  add_compile_options(-fsanitize=fuzzer-no-link)
  if(NOT BN_SANITIZE)
    # Without AddressSanitizer, the heap inside a block has the firmware's
    # layout (core/region_heap.h). The undefined-behavior sanitizer does not
    # change that layout, so this build keeps it, with the same flags as above.
    set(bn_fuzz_ubsan_flags -fsanitize=undefined -fno-sanitize=vptr -fno-sanitize-recover=undefined)
    add_compile_options(${bn_fuzz_ubsan_flags} -fno-omit-frame-pointer)
    add_link_options(${bn_fuzz_ubsan_flags})
  endif()
endif()

if((BN_SANITIZE OR BN_THREAD_SANITIZER OR BN_FUZZ) AND NOT MSVC)
  # Turn on the standard library's own checks, which catch some mistakes that
  # no sanitizer reports (docs/checks.md, The standard library's checks). LLVM's
  # library reads the first definition, and GCC's reads the second. LLVM's
  # lighter modes stop the program without a message, so this build uses the
  # debug mode, which prints the condition that failed. BN_LIBRARY_CHECKS
  # tells the tests that the checks are on
  # (tests/unit/core/library_checks_test.cpp).
  add_compile_definitions(
    _LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_DEBUG _GLIBCXX_ASSERTIONS BN_LIBRARY_CHECKS)
endif()

if(BN_CLANG_TIDY)
  # tools/llvm-version pins the major version, because each release adds and
  # changes checks. .clang-tidy lists the checks.
  file(STRINGS "${BN_ROOT}/tools/llvm-version" BN_LLVM_VERSION LIMIT_COUNT 1)
  find_program(BN_CLANG_TIDY_EXE
    NAMES "clang-tidy-${BN_LLVM_VERSION}" clang-tidy
    HINTS "/opt/homebrew/opt/llvm@${BN_LLVM_VERSION}/bin" /opt/homebrew/opt/llvm/bin
          "/usr/local/opt/llvm@${BN_LLVM_VERSION}/bin"
    REQUIRED)
  execute_process(COMMAND "${BN_CLANG_TIDY_EXE}" --version OUTPUT_VARIABLE _bn_tidy_version)
  if(NOT _bn_tidy_version MATCHES "version ${BN_LLVM_VERSION}\\.")
    message(FATAL_ERROR "clang-tidy ${BN_LLVM_VERSION} is required (tools/llvm-version); found:\n${_bn_tidy_version}")
  endif()
  set(CMAKE_CXX_CLANG_TIDY "${BN_CLANG_TIDY_EXE}")
endif()

include(BnVersion)
include(BnOptions)
include(BnParts)

# The program that generates the parts' hyphenation table. This build compiles
# it (tools/hyphen).
set(BN_HYPHEN bn-hyphen)
bn_add_portable_parts("${CMAKE_BINARY_DIR}/parts")
if(BN_DESKTOP_WINDOW)
  add_subdirectory(third_party/sdl)
endif()
if(WIN32 AND (BN_BUILD_TESTS OR BN_FONT_TOOL))
  # The tests and bn-font need zlib, which Windows does not provide.
  add_subdirectory(third_party/zlib)
endif()
if(BN_FONT_TOOL AND NOT BN_FUZZ)
  add_subdirectory(third_party/freetype)
  set(BN_FONT_FREETYPE freetype)
  option(BN_SHAPING_CHECK "Build the multilingual shaping check" OFF)
  if(BN_SHAPING_CHECK)
    option(BN_COMPACT_BOOK_FONTS "Check shaping with the no-PSRAM word and line limits" OFF)
    include(third_party/shaping.cmake)
  endif()
  add_subdirectory(fonts parts/fonts)
endif()
add_subdirectory(hw)
add_subdirectory(app/desktop)
add_subdirectory(tools)

if(BN_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

if(WIN32)
  # Give every program UTF-8 strings and binary output streams, as on other
  # systems (cmake/BnWindows.cmake).
  include(BnWindows)
  bn_windows_programs("${CMAKE_CURRENT_SOURCE_DIR}")
endif()
