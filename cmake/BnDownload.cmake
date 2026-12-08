# Every file the build downloads comes through here: the releases of the
# libraries it compiles (third_party/ and GoogleTest), the font files of the
# presets, Courier Prime and the hyphenation patterns. The build keeps each
# downloaded file in one folder that every build of the checkout shares, in
# a subfolder named for the file's SHA-256, and checks the file against that
# hash each time it uses it. So the checkout downloads a file once for all
# of its builds, and a fresh build downloads nothing that another build
# already has.
#
# The folder is .downloads/ at the top of the checkout, which git ignores,
# or the folder that BN_DOWNLOADS names on CMake's command line or in the
# environment, so that several checkouts can share one. CI keeps the folder
# from one run to the next (docs/checks.md).
#
# bn_download makes up to five attempts at a download, and waits a little
# longer before each retry (30 s in all), whatever made the attempt fail.
# Now and then a server answers with an error or cuts a transfer short, and
# when FetchContent downloads a release itself, it gives up at once on
# either.
#
# A script that runs with `cmake -P` can include this file too, as the
# fonts' fetch.cmake does, with the folder in BN_DOWNLOADS.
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

# Sets `var` to the path, in the downloads folder, of the file at `url`
# whose SHA-256 is `hash`. Downloads the file first unless it is already
# there.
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
  # Download to a temporary name that no other build uses, and rename the
  # file once it is complete and checked, so that builds that download the
  # same file at the same moment never see each other's partial files.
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
    # holding up the build forever.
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

# Makes `path` a copy, from the downloads folder, of the file at `url` whose
# SHA-256 is `hash`, unless `path` already is that file. This is for code
# that needs the file under a name and in a folder of its own choosing.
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
