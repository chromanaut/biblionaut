# End-to-end check of tools/bn-symbolize, run by CTest. A real run needs the
# device toolchain and a firmware build, so the test provides stand-ins for
# both: an "ELF file" that is just some bytes, and an addr2line that knows a
# few addresses:
#
#   0x4200a1b2  where a crash happened: looked up exactly. The address before
#               it returns something that must never be shown.
#   0x4200c3d4  a return address in the middle of a function: the call is on
#               the line before.
#   0x42001122  a return address after a call that never returns, at the very
#               end of a function: looked up exactly, it is the start of the
#               next function.
#   0x4200d000  in a source file given by its full path inside this
#               repository, which is shown relative to the repository.
#   0x4200d002  in a source file elsewhere whose path happens to contain the
#               repository's path in the middle: shown unchanged.
#
# Needs -DPYTHON=<python3> -DSCRIPT=<tools/bn-symbolize> -DWORK_DIR=<scratch directory>.
set(work "${WORK_DIR}/symbolize")
file(REMOVE_RECURSE "${work}")
file(MAKE_DIRECTORY "${work}")

# The script names files relative to the repository when they are inside it.
# `shown` is this directory as the script will print it.
file(REAL_PATH "${work}" work)
get_filename_component(repository "${SCRIPT}" DIRECTORY)
file(REAL_PATH "${repository}/.." repository)
cmake_path(IS_PREFIX repository "${work}" inside_repository)
if(inside_repository)
  file(RELATIVE_PATH shown "${repository}" "${work}")
else()
  set(shown "${work}")
endif()

set(addr2line "${work}/fake-addr2line")
file(WRITE "${addr2line}" [=[#!/bin/sh
# Called as: -pfiaC -e ELF ADDRESS...
elf="$3"
shift 3
for address in "$@"; do
  case "$address" in
    0x4200a1b2) echo "$address: Crash() at crash.cpp:7 [$(cat "$elf")]" ;;
    0x4200a1b1) echo "$address: WrongIfShown() at wrong.cpp:1" ;;
    0x4200c3d3)
      echo "$address: bn::reader::App::Tick() at reader/src/app.cpp:82 [$(cat "$elf")]"
      echo " (inlined by) app_main at app/firmware/main/app_main.cpp:150"
      ;;
    0x4200c3d4)
      echo "$address: bn::reader::App::Tick() at reader/src/app.cpp:83 [$(cat "$elf")]"
      echo " (inlined by) app_main at app/firmware/main/app_main.cpp:150"
      ;;
    0x42001121) echo "$address: OnHeapFailure() at app_main.cpp:40 [$(cat "$elf")]" ;;
    0x42001122) echo "$address: AnnounceSavedCrash() at app_main.cpp:45 [$(cat "$elf")]" ;;
    0x4200d000) echo "$address: InHere() at $BN_TEST_REPOSITORY/reader/src/app.cpp:9" ;;
    0x4200d002) echo "$address: Elsewhere() at /elsewhere$BN_TEST_REPOSITORY/src/x.cpp:1" ;;
    *) echo "$address: ?? ??:0" ;;
  esac
done
]=])
file(CHMOD "${addr2line}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)

# Two builds in the archive.
set(archive "${work}/archive")
foreach(build first second)
  file(WRITE "${work}/${build}.elf" "the ${build} build")
  execute_process(
    COMMAND "${PYTHON}" "${SCRIPT}" --archive "${work}/${build}.elf" --label "0.1.0+${build}" --archive-dir "${archive}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE errors)
  if(NOT result EQUAL 0)
    message(FATAL_ERROR "archiving failed: ${result}\n${output}${errors}")
  endif()
  file(SHA256 "${work}/${build}.elf" hash_${build})
  if(NOT EXISTS "${archive}/0.1.0+${build}-${hash_${build}}.elf")
    message(FATAL_ERROR "the ${build} ELF file was not archived under its hash:\n${output}")
  endif()
endforeach()
string(SUBSTRING "${hash_first}" 0 9 id_first)
string(SUBSTRING "${hash_second}" 0 9 id_second)

# A capture like a real one. The running firmware is the second build. It
# starts with a saved crash report from the first build, then crashes itself,
# and later passes on a report from a build that was never archived.
set(report_end "=== end of crash report; tools/bn-symbolize turns its addresses into source lines ===")
file(WRITE "${work}/input.txt"
"              | I (64) app_init: ELF file SHA256:  ${id_second}...
              | Crash report saved 1 restart(s) ago: abort() was called at PC 0x4200a1b2 on core 0, in task main.
=== crash report: the run before this one ended in a crash ===
  firmware   0.1.0+first  (ELF ${id_first})
  reason     abort() was called at PC 0x4200a1b2 on core 0
  registers  mepc    0x4200a1b2  ra      0x4200c3d4  sp      0x3fc9f000  gp      0x00000000
             sp+0x00c  0x42001122
${report_end}
[     1.000000] task 0  reader/heartbeat uptime_s=1
              | MEPC    : 0x4200a1b2  RA      : 0x4200c3d4  SP      : 0x3fc8f6b0
              | ELF file SHA256: ${id_second}
=== crash report: 3 restarts ago ended in a crash ===
  firmware   0.1.0+lost  (ELF 000000000)
             sp+0x004  0x4200c3d4
${report_end}
              | Saved PC:0x4200c3d4
")
execute_process(
  COMMAND "${PYTHON}" "${SCRIPT}" --archive-dir "${archive}" --addr2line "${addr2line}"
          --assume-elf "${work}/no-such.elf"
  INPUT_FILE "${work}/input.txt"
  RESULT_VARIABLE result
  OUTPUT_VARIABLE output
  ERROR_VARIABLE errors)
if(NOT result EQUAL 0)
  message(FATAL_ERROR "bn-symbolize failed: ${result}\n${output}${errors}")
endif()

# The script looks up each address in the build it belongs to: the report's
# build inside a report, and the running firmware's everywhere else. The
# notice of a saved report names no build, so the script leaves its address
# alone. It looks up program counters exactly, and everything else as a
# return address.
set(expected
"              | I (64) app_init: ELF file SHA256:  ${id_second}...
      [bn-symbolize] using ${shown}/archive/0.1.0+second-${hash_second}.elf
              | Crash report saved 1 restart(s) ago: abort() was called at PC 0x4200a1b2 on core 0, in task main.
=== crash report: the run before this one ended in a crash ===
  firmware   0.1.0+first  (ELF ${id_first})
      [bn-symbolize] using ${shown}/archive/0.1.0+first-${hash_first}.elf
  reason     abort() was called at PC 0x4200a1b2 on core 0
      0x4200a1b2: Crash() at crash.cpp:7 [the first build]
  registers  mepc    0x4200a1b2  ra      0x4200c3d4  sp      0x3fc9f000  gp      0x00000000
      0x4200a1b2: Crash() at crash.cpp:7 [the first build]
      0x4200c3d4: bn::reader::App::Tick() at reader/src/app.cpp:82 [the first build]
       (inlined by) app_main at app/firmware/main/app_main.cpp:150
             sp+0x00c  0x42001122
      0x42001122: OnHeapFailure() at app_main.cpp:40 [the first build]
       (or, if not a return address, the start of AnnounceSavedCrash())
${report_end}
[     1.000000] task 0  reader/heartbeat uptime_s=1
              | MEPC    : 0x4200a1b2  RA      : 0x4200c3d4  SP      : 0x3fc8f6b0
      0x4200a1b2: Crash() at crash.cpp:7 [the second build]
      0x4200c3d4: bn::reader::App::Tick() at reader/src/app.cpp:82 [the second build]
       (inlined by) app_main at app/firmware/main/app_main.cpp:150
              | ELF file SHA256: ${id_second}
=== crash report: 3 restarts ago ended in a crash ===
  firmware   0.1.0+lost  (ELF 000000000)
      [bn-symbolize] no ELF file for firmware 000000000 in ${shown}/archive; its addresses stay unchanged
             sp+0x004  0x4200c3d4
${report_end}
              | Saved PC:0x4200c3d4
      0x4200c3d4: bn::reader::App::Tick() at reader/src/app.cpp:83 [the second build]
       (inlined by) app_main at app/firmware/main/app_main.cpp:150
")
if(NOT output STREQUAL expected)
  file(WRITE "${work}/output.txt" "${output}")
  file(WRITE "${work}/expected.txt" "${expected}")
  message(FATAL_ERROR "bn-symbolize did not print what was expected. Compare:\n  ${work}/output.txt\n  ${work}/expected.txt")
endif()

# Before the running firmware names itself, the script assumes the last local
# build. If the firmware then turns out to be another build, the script flags
# what it looked up on that assumption.
file(WRITE "${work}/assumed.txt"
"              | MEPC    : 0x4200a1b2  RA      : 0x00000000
              | ELF file SHA256: ${id_second}
              | Saved PC:0x4200a1b2
")
execute_process(
  COMMAND "${PYTHON}" "${SCRIPT}" --archive-dir "${archive}" --addr2line "${addr2line}"
          --assume-elf "${work}/first.elf"
  INPUT_FILE "${work}/assumed.txt"
  RESULT_VARIABLE result
  OUTPUT_VARIABLE output
  ERROR_VARIABLE errors)
if(NOT result EQUAL 0)
  message(FATAL_ERROR "bn-symbolize failed on an assumed ELF file: ${result}\n${output}${errors}")
endif()
set(expected
"              | MEPC    : 0x4200a1b2  RA      : 0x00000000
      0x4200a1b2: Crash() at crash.cpp:7 [the first build]
              | ELF file SHA256: ${id_second}
      [bn-symbolize] using ${shown}/archive/0.1.0+second-${hash_second}.elf
      [bn-symbolize] warning: the lookups above, outside crash reports, used ${shown}/first.elf, which is not this firmware
              | Saved PC:0x4200a1b2
      0x4200a1b2: Crash() at crash.cpp:7 [the second build]
")
if(NOT output STREQUAL expected)
  file(WRITE "${work}/output.txt" "${output}")
  file(WRITE "${work}/expected.txt" "${expected}")
  message(FATAL_ERROR "bn-symbolize did not flag a wrong assumption as expected. Compare:\n  ${work}/output.txt\n  ${work}/expected.txt")
endif()

# --elf overrides the build that the text identifies, with a warning when
# they disagree.
execute_process(
  COMMAND "${PYTHON}" "${SCRIPT}" --archive-dir "${archive}" --addr2line "${addr2line}" --elf "${work}/second.elf"
  INPUT_FILE "${work}/input.txt"
  RESULT_VARIABLE result
  OUTPUT_VARIABLE output
  ERROR_VARIABLE errors)
if(NOT result EQUAL 0)
  message(FATAL_ERROR "bn-symbolize --elf failed: ${result}\n${output}${errors}")
endif()
foreach(wanted
    "warning: ${shown}/second.elf is not firmware ${id_first}"
    "0x4200a1b2: Crash() at crash.cpp:7 [the second build]")
  string(FIND "${output}" "${wanted}" found)
  if(found EQUAL -1)
    message(FATAL_ERROR "bn-symbolize --elf did not print '${wanted}'. It printed:\n${output}")
  endif()
endforeach()
string(FIND "${output}" "[the first build]" found)
if(NOT found EQUAL -1)
  message(FATAL_ERROR "bn-symbolize --elf still used the archive:\n${output}")
endif()

# The script looks up addresses given as arguments exactly. Two of them are
# in source files named by full paths, which the stand-in addr2line builds
# from this repository's path.
execute_process(
  COMMAND "${CMAKE_COMMAND}" -E env "BN_TEST_REPOSITORY=${repository}"
          "${PYTHON}" "${SCRIPT}" --addr2line "${addr2line}" --elf "${work}/first.elf" 0x4200a1b2 4200c3d4 0x42001122
          0x42000100 0x4200d000 0x4200d002
  RESULT_VARIABLE result
  OUTPUT_VARIABLE output
  ERROR_VARIABLE errors)
if(NOT result EQUAL 0)
  message(FATAL_ERROR "bn-symbolize with addresses failed: ${result}\n${output}${errors}")
endif()
set(expected
"0x4200a1b2: Crash() at crash.cpp:7 [the first build]
0x4200c3d4: bn::reader::App::Tick() at reader/src/app.cpp:83 [the first build]
 (inlined by) app_main at app/firmware/main/app_main.cpp:150
0x42001122: AnnounceSavedCrash() at app_main.cpp:45 [the first build]
0x42000100: not in ${shown}/first.elf
0x4200d000: InHere() at reader/src/app.cpp:9
0x4200d002: Elsewhere() at /elsewhere${repository}/src/x.cpp:1
")
if(NOT output STREQUAL expected)
  message(FATAL_ERROR "bn-symbolize with addresses printed:\n${output}\nbut this was expected:\n${expected}")
endif()
message(STATUS "symbolize: ok")
