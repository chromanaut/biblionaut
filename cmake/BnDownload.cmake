# Every file the build downloads comes through here: the releases of the
# libraries it compiles (third_party/ and GoogleTest), the font files of the
# presets, Courier Prime and the hyphenation patterns. Once downloaded, a
# file is kept in one folder that every build of the checkout shares, in a
# folder named for its SHA-256, and checked against that hash each time it
# is used. So a file is downloaded once for all of a checkout's builds, and
# a build made afresh downloads nothing that another has.
#
# The folder is .downloads/ at the top of the checkout, which git ignores,
# or the one BN_DOWNLOADS names, on CMake's command line or in the
# environment: checkouts can share one so. CI keeps it from one run to the
# next (docs/checks.md).
#
# A download that fails is tried again, five times in all, a little longer
# apart each time (30 s in all), whatever went wrong: now and then a server
# answers with an error, or a transfer is cut short, and CMake's own
# downloading of a release for FetchContent gives up at either at once.
#
# A script run with `cmake -P` can include this too, as the fonts' fetch.cmake
# does, given the folder in BN_DOWNLOADS.
include_guard(GLOBAL)

get_filename_component(bn_download_checkout "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
if(NOT "$ENV{BN_DOWNLOADS}" STREQUAL "")
  set(bn_downloads_default "$ENV{BN_DOWNLOADS}")
else()
  set(bn_downloads_default "${bn_download_checkout}/.downloads")
endif()
if(CMAKE_SCRIPT_MODE_FILE)
  if(NOT BN_DOWNLOADS)
    set(BN_DOWNLOADS "${bn_downloads_default}")
  endif()
else()
  set(BN_DOWNLOADS "${bn_downloads_default}" CACHE PATH
      "Where downloaded files are kept, for every build of the checkout (cmake/BnDownload.cmake)")
endif()

# Sets `var` to the path of the file at `url`, whose SHA-256 is `hash`, in
# the folder of downloads: downloaded now, unless it is there already.
function(bn_download url hash var)
  string(TOLOWER "${hash}" hash)
  get_filename_component(name "${url}" NAME)
  set(folder "${BN_DOWNLOADS}/${hash}")
  set(path "${folder}/${name}")
  if(EXISTS "${path}")
    file(SHA256 "${path}" have)
    if(have STREQUAL hash)
      set(${var} "${path}" PARENT_SCOPE)
      return()
    endif()
    file(REMOVE "${path}")
  endif()

  file(MAKE_DIRECTORY "${folder}")
  # Downloaded under a name of its own, and renamed once it is whole and
  # checked, so that builds that download the same file at the same moment
  # never see one another's halves.
  string(RANDOM LENGTH 12 tag)
  set(part "${path}.${tag}.part")
  set(why "")
  foreach(wait 0 2 4 8 16)
    if(wait EQUAL 0)
      message(STATUS "Downloading ${url}")
    else()
      message(STATUS "Downloading ${name} failed (${why}); trying again in ${wait} s")
      execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep ${wait})
    endif()
    # A transfer that stalls for a minute counts as a failure, rather than
    # holding the build for ever.
    file(DOWNLOAD "${url}" "${part}" STATUS status INACTIVITY_TIMEOUT 60)
    list(GET status 0 code)
    if(code EQUAL 0)
      file(SHA256 "${part}" have)
      if(have STREQUAL hash)
        file(RENAME "${part}" "${path}" RESULT renamed)
        if(NOT renamed EQUAL 0)
          # Another build put the same file there first, and may be reading
          # it (Windows will not replace a file that is open).
          file(REMOVE "${part}")
          if(NOT EXISTS "${path}")
            message(FATAL_ERROR "Could not keep ${name} in ${folder}: ${renamed}")
          endif()
        endif()
        set(${var} "${path}" PARENT_SCOPE)
        return()
      endif()
      set(why "its SHA-256 is ${have}, where ${hash} was expected")
    else()
      list(GET status 1 why)
    endif()
    file(REMOVE "${part}")
  endforeach()
  message(FATAL_ERROR "Could not download ${url}: ${why}")
endfunction()

# Makes `path` a copy of the file at `url`, whose SHA-256 is `hash`, from
# the folder of downloads, unless it is that file already: for whatever
# wants the file under its own name, in a folder of its own.
function(bn_download_to url hash path)
  string(TOLOWER "${hash}" hash)
  if(EXISTS "${path}")
    file(SHA256 "${path}" have)
    if(have STREQUAL hash)
      return()
    endif()
  endif()
  bn_download("${url}" "${hash}" kept)
  get_filename_component(folder "${path}" DIRECTORY)
  file(MAKE_DIRECTORY "${folder}")
  file(COPY_FILE "${kept}" "${path}")
endfunction()
