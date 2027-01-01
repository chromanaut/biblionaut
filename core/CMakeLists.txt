# core: the foundation that every other part uses. It depends on no other part.
add_library(bn_core STATIC
  src/arena.cpp
  src/block_file.cpp
  src/byte_map.cpp
  src/byte_source.cpp
  src/byte_store.cpp
  src/checksum.cpp
  src/crash.cpp
  src/date_time.cpp
  src/file_replacement.cpp
  src/frame.cpp
  src/inflate.cpp
  src/input.cpp
  src/job_run.cpp
  src/light.cpp
  src/log_line.cpp
  src/metrics.cpp
  src/nor_flash.cpp
  src/power.cpp
  src/region_heap.cpp
  src/slot_file.cpp
  src/start.cpp
  src/storage.cpp
  src/text.cpp
  src/text_search.cpp
  src/trace.cpp
  src/trace_stream.cpp
  src/wall_clock.cpp)
target_include_directories(bn_core PUBLIC include)
target_link_libraries(bn_core PRIVATE bn_options)
# The time of the commit, from which wall_clock.cpp calculates the earliest time
# that a clock can correctly show (core/wall_clock.h). Only this file has the
# definition, so a new commit recompiles no other file of core.
set_source_files_properties(src/wall_clock.cpp PROPERTIES COMPILE_DEFINITIONS "BN_COMMIT_TIME=${BN_COMMIT_TIME}")

# The replacements for the global operator new and delete, and the hook for
# failed allocations. This is an OBJECT library, which the linker always uses
# whole. From a static library, the linker could use the standard library's
# operators instead. Every executable links this library.
add_library(bn_core_runtime OBJECT
  src/runtime/new_delete.cpp)
target_include_directories(bn_core_runtime PUBLIC include)
target_link_libraries(bn_core_runtime PRIVATE bn_options)
