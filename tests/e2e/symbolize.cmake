# Tests tools/bn-symbolize. CTest runs it.
#
# A real run needs the device's toolchain and a firmware build. The test
# replaces the ELF file with a few bytes, and addr2line with a script that knows
# these addresses:
#
#   0x4200a1b2  Where a crash happened. bn-symbolize must look it up exactly:
#               the previous address returns a name that must never appear.
#   0x4200c3d4  A return address in the middle of a function. The call is on
#               the previous line.
#   0x42001122  A return address after a call that never returns, at the end
#               of a function. An exact lookup finds the next function.
#   0x4200d000  In a source file given by its full path inside this
#               repository. bn-symbolize shows it relative to the repository.
#   0x4200d002  In a source file elsewhere whose path contains the
#               repository's path. bn-symbolize shows it unchanged.
#
# Needs -DPYTHON=<python3> -DSCRIPT=<tools/bn-symbolize> -DWORK_DIR=<scratch
# directory>.
set(work "${WORK_DIR}/symbolize")
file(REMOVE_RECURSE "${work}")
file(MAKE_DIRECTORY "${work}")

# bn-symbolize names files relative to the repository if they are inside it.
# `shown` is this directory as bn-symbolize prints it.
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
      echo "$address: bn::reader::App::Tick() at app/src/app.cpp:82 [$(cat "$elf")]"
      echo " (inlined by) app_main at app/firmware/main/app_main.cpp:150"
      ;;
    0x4200c3d4)
      echo "$address: bn::reader::App::Tick() at app/src/app.cpp:83 [$(cat "$elf")]"
      echo " (inlined by) app_main at app/firmware/main/app_main.cpp:150"
      ;;
    0x42001121) echo "$address: OnHeapFailure() at app_main.cpp:40 [$(cat "$elf")]" ;;
    0x42001122) echo "$address: AnnounceSavedCrash() at app_main.cpp:45 [$(cat "$elf")]" ;;
    0x4200d000) echo "$address: InHere() at $BN_TEST_REPOSITORY/app/src/app.cpp:9" ;;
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

# A capture like a real capture. The running firmware is the second build. It
# sends a saved crash report from the first build, then crashes, and later sends
# a report from a build that was never archived.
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

# bn-symbolize looks up each address in the build that it belongs to: inside a
# report, the report's build, and elsewhere the running firmware. The notice of
# a saved report names no build, so bn-symbolize leaves its address unchanged.
# It looks up program counters exactly, and every other address as a return
# address.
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
      0x4200c3d4: bn::reader::App::Tick() at app/src/app.cpp:82 [the first build]
       (inlined by) app_main at app/firmware/main/app_main.cpp:150
             sp+0x00c  0x42001122
      0x42001122: OnHeapFailure() at app_main.cpp:40 [the first build]
       (or, if not a return address, the start of AnnounceSavedCrash())
${report_end}
[     1.000000] task 0  reader/heartbeat uptime_s=1
              | MEPC    : 0x4200a1b2  RA      : 0x4200c3d4  SP      : 0x3fc8f6b0
      0x4200a1b2: Crash() at crash.cpp:7 [the second build]
      0x4200c3d4: bn::reader::App::Tick() at app/src/app.cpp:82 [the second build]
       (inlined by) app_main at app/firmware/main/app_main.cpp:150
              | ELF file SHA256: ${id_second}
=== crash report: 3 restarts ago ended in a crash ===
  firmware   0.1.0+lost  (ELF 000000000)
      [bn-symbolize] no ELF file for firmware 000000000 in ${shown}/archive; its addresses stay unchanged
             sp+0x004  0x4200c3d4
${report_end}
              | Saved PC:0x4200c3d4
      0x4200c3d4: bn::reader::App::Tick() at app/src/app.cpp:83 [the second build]
       (inlined by) app_main at app/firmware/main/app_main.cpp:150
")
if(NOT output STREQUAL expected)
  file(WRITE "${work}/output.txt" "${output}")
  file(WRITE "${work}/expected.txt" "${expected}")
  message(FATAL_ERROR "bn-symbolize did not print what was expected. Compare:\n  ${work}/output.txt\n  ${work}/expected.txt")
endif()

# Until the running firmware identifies itself, bn-symbolize assumes the last
# local build. If the firmware is another build, bn-symbolize warns about the
# lookups that it made on that assumption.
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

# --elf overrides the build that the text identifies. bn-symbolize warns if they
# differ.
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

# bn-symbolize looks up addresses given as arguments exactly. For the last two,
# the test's addr2line prints a full path that it builds from this repository's
# path.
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
0x4200c3d4: bn::reader::App::Tick() at app/src/app.cpp:83 [the first build]
 (inlined by) app_main at app/firmware/main/app_main.cpp:150
0x42001122: AnnounceSavedCrash() at app_main.cpp:45 [the first build]
0x42000100: not in ${shown}/first.elf
0x4200d000: InHere() at app/src/app.cpp:9
0x4200d002: Elsewhere() at /elsewhere${repository}/src/x.cpp:1
")
if(NOT output STREQUAL expected)
  message(FATAL_ERROR "bn-symbolize with addresses printed:\n${output}\nbut this was expected:\n${expected}")
endif()
message(STATUS "symbolize: ok")
