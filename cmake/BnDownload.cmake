# Every file that a build downloads comes through bn_download, such as the
# releases of libraries, the presets' fonts, and the hyphenation patterns. All
# builds of a checkout share one folder of downloads, which has a subfolder
# for each file, named after the file's SHA-256. bn_download checks a file
# against that hash before each use, and downloads it only if it is missing or
# wrong.
#
# The folder is .downloads/ at the top of the checkout, which git ignores.
# Set BN_DOWNLOADS, on CMake's command line or in the environment, to share
# another folder among checkouts. CI restores the folder in each run
# (docs/checks.md, CI's downloads).
#
# bn_download retries a failed download several times, and waits longer before
# each retry. FetchContent would stop at the first error from a server or the
# first interrupted transfer.
#
# A script that runs with `cmake -P` can also include this file, as
# third_party/fonts/fetch.cmake does. Pass it the folder in BN_DOWNLOADS.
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

# Sets `var` to the path, in the downloads folder, of the file at `url` with
# the SHA-256 `hash`. Downloads the file first if the folder lacks it. Stops
# CMake with an error if every attempt fails.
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
  # Two builds can download the same file at the same time. Each build uses its
  # own temporary name, and renames the file after the check, so that neither
  # build sees the other's partial file.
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
    # The timeout, in seconds, turns a stalled transfer into a failed attempt.
    file(DOWNLOAD "${url}" "${part}" STATUS status INACTIVITY_TIMEOUT 60)
    list(GET status 0 code)
    if(code EQUAL 0)
      file(SHA256 "${part}" have)
      if(have STREQUAL hash)
        file(RENAME "${part}" "${path}" RESULT renamed)
        if(NOT renamed EQUAL 0)
          # Another build may have renamed its copy first. Windows does not
          # replace a file that a program has open.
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

# Copies the file at `url` with the SHA-256 `hash` from the downloads folder
# to `path`, unless `path` already is that file. Use it if the file needs a
# particular name or folder.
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
