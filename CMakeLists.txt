# Host build: the portable parts, the desktop hardware port, the desktop app
# and the tests. The device build is a separate ESP-IDF project in app/firmware that
# pulls in the same part definitions.
cmake_minimum_required(VERSION 3.25)
# C is for expat, which CMake fetches and compiles (third_party/expat).
# All of Biblionaut's own code is C++.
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
  # A Developer PowerShell or Command Prompt for Visual Studio sets up this
  # compiler unless told otherwise. None of this code is written for a 32-bit
  # computer.
  message(FATAL_ERROR
    "This is Visual Studio's compiler for 32-bit Windows. Configure again from the \"x64 Native Tools Command "
    "Prompt for VS\", or on a computer with an ARM processor the \"ARM64 Native Tools Command Prompt for VS\", "
    "after deleting this build's folder (docs/building.md, On Windows).")
endif()

set(BN_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
list(APPEND CMAKE_MODULE_PATH "${BN_ROOT}/cmake")

# Keep compiler launchers supplied by a developer or a toolchain file.
if(BN_CCACHE AND NOT BN_CLANG_TIDY AND NOT BN_FUZZ)
  find_program(bn_ccache ccache NO_CACHE)
  if(bn_ccache AND CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND CMAKE_GENERATOR MATCHES "^Ninja")
    # /Zi writes debug information to a shared PDB. With /Z7 each object
    # contains its own, so it can be restored independently of its peers.
    if(NOT DEFINED CMAKE_MSVC_DEBUG_INFORMATION_FORMAT AND
       NOT DEFINED CMAKE_C_COMPILER_LAUNCHER AND NOT DEFINED CMAKE_CXX_COMPILER_LAUNCHER)
      set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
      set(CMAKE_C_COMPILER_LAUNCHER "${bn_ccache}")
      set(CMAKE_CXX_COMPILER_LAUNCHER "${bn_ccache}")
    endif()
  elseif(bn_ccache AND UNIX)
    # The same preset has the same relative paths in two worktrees.
    # Map the build directory in debug information too, so a hit never
    # points at the other worktree.
    foreach(language C CXX)
      if(NOT DEFINED CMAKE_${language}_COMPILER_LAUNCHER AND CMAKE_${language}_COMPILER_ID MATCHES "GNU|Clang")
        set(CMAKE_${language}_COMPILER_LAUNCHER env "CCACHE_BASEDIR=${BN_ROOT}" "${bn_ccache}")
        add_compile_options("$<$<COMPILE_LANGUAGE:${language}>:-fdebug-prefix-map=${CMAKE_BINARY_DIR}=.>")
      endif()
    endforeach()
  endif()
endif()

if(BN_SANITIZE AND MSVC)
  # MSVC has AddressSanitizer and no undefined-behavior sanitizer, so a
  # Windows build checks less than the others: only the macOS and Linux
  # builds catch undefined behavior. The run-time checks of CMake's debug
  # flags (/RTC1) cannot be combined with AddressSanitizer, and incremental
  # linking leaves AddressSanitizer no room, so this build turns both off.
  add_compile_options(/fsanitize=address)
  add_link_options(/INCREMENTAL:NO)
  foreach(language C CXX)
    string(REPLACE "/RTC1" "" CMAKE_${language}_FLAGS_DEBUG "${CMAKE_${language}_FLAGS_DEBUG}")
  endforeach()
elseif(BN_SANITIZE)
  # Two adjustments to the undefined-behavior sanitizer:
  #
  # -fno-sanitize=vptr: that check verifies an object's dynamic type through
  # its RTTI, and this code is built without RTTI. GoogleTest is built with
  # RTTI, so the check would examine objects of our test classes, find no
  # type information, and report every one as having an invalid vptr.
  #
  # -fno-sanitize-recover: by default the sanitizer only prints a finding and
  # the program continues, so a test with undefined behavior still passes.
  # This flag makes a finding end the program, which fails the test.
  set(bn_sanitize_flags -fsanitize=address,undefined -fno-sanitize=vptr -fno-sanitize-recover=undefined)
  add_compile_options(${bn_sanitize_flags} -fno-omit-frame-pointer)
  add_link_options(${bn_sanitize_flags})
endif()

if(BN_THREAD_SANITIZER)
  # ThreadSanitizer watches every memory access that a program's threads
  # make. It reports two accesses that nothing orders (a lock, or an
  # atomic's release and acquire) when one of them is a write. That is a
  # race, which on a chip with two cores is a fault whether or not a test
  # sees it go wrong. A program in which ThreadSanitizer finds a race fails
  # when it exits (on macOS, it aborts), and so does the program's test.
  # ThreadSanitizer cannot share a build with AddressSanitizer, and MSVC does
  # not have it.
  if(BN_SANITIZE OR BN_FUZZ OR MSVC)
    message(FATAL_ERROR "BN_THREAD_SANITIZER is a build of its own: not with BN_SANITIZE or BN_FUZZ, nor with MSVC")
  endif()
  add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
  add_link_options(-fsanitize=thread)
endif()

if(BN_FUZZ)
  # In every other build the fuzz targets (tests/fuzz) are ordinary
  # programs, each of which runs the inputs kept beside it and exits. This
  # build links them with LLVM's fuzzing engine, libFuzzer, which generates
  # new inputs, and compiles everything so that the engine can see which
  # code an input reached. Apple's compiler does not include the engine, so
  # this build needs the LLVM that the format and tidy checks use, and
  # tools/fuzz.py finds it.
  if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR
      "BN_FUZZ needs LLVM's clang, which has the fuzzing engine; this is ${CMAKE_CXX_COMPILER_ID}. "
      "tools/fuzz.py configures the build with the right one.")
  endif()
  add_compile_options(-fsanitize=fuzzer-no-link)
  if(NOT BN_SANITIZE)
    # This build leaves out AddressSanitizer, so that the heap inside a block
    # has the firmware's layout (core/region_heap.h). The undefined-behavior
    # sanitizer does not change that layout, so the build keeps it, with the
    # same flags as above.
    set(bn_fuzz_ubsan_flags -fsanitize=undefined -fno-sanitize=vptr -fno-sanitize-recover=undefined)
    add_compile_options(${bn_fuzz_ubsan_flags} -fno-omit-frame-pointer)
    add_link_options(${bn_fuzz_ubsan_flags})
  endif()
endif()

if((BN_SANITIZE OR BN_THREAD_SANITIZER OR BN_FUZZ) AND NOT MSVC)
  # The standard library's own checks, in every build that has a sanitizer or
  # the fuzzing engine. With them the library stops the program at an index
  # past the end of a std::array, a std::span or a std::string_view, at a span
  # made longer than its memory, and at a read of an empty std::optional or of
  # the value of a std::expected that holds an error. No sanitizer reports the
  # last two kinds, and AddressSanitizer reports the first only when the
  # access leaves the whole object: it does not see a write past an array
  # into the next member of the same class. LLVM's library reads the first
  # definition and GCC's the second, and each ignores the other's. LLVM's has
  # its debug mode because that mode prints the condition that failed, where
  # its lighter modes stop the program with no message. The optimized build
  # and the firmware have no such checks, as they have no sanitizer
  # (docs/checks.md, The standard library's checks).
  # BN_LIBRARY_CHECKS tells the tests that the checks are on
  # (tests/unit/core/library_checks_test.cpp).
  add_compile_definitions(
    _LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_DEBUG _GLIBCXX_ASSERTIONS BN_LIBRARY_CHECKS)
endif()

if(BN_CLANG_TIDY)
  # The major version is pinned (tools/llvm-version) because each release adds
  # and changes checks. Configuration comes from .clang-tidy.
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

# The bn-hyphen that this build compiles (tools/hyphen) generates the
# hyphenation table that the parts use.
set(BN_HYPHEN bn-hyphen)
bn_add_portable_parts("${CMAKE_BINARY_DIR}/parts")
if(BN_DESKTOP_WINDOW)
  add_subdirectory(third_party/sdl)
endif()
if(WIN32 AND (BN_BUILD_TESTS OR BN_FONT_TOOL))
  # zlib, for the tests and bn-font: Windows does not provide it.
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
  # Make every program behave as it does on the other systems: UTF-8
  # strings, and standard output that carries exactly the bytes the program
  # writes (cmake/BnWindows.cmake).
  include(BnWindows)
  bn_windows_programs("${CMAKE_CURRENT_SOURCE_DIR}")
endif()
