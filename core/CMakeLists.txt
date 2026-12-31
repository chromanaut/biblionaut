# core: shared foundation for every other part. Depends on nothing.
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
# The time of the commit, which bounds the times a clock can show
# (core/wall_clock.h). Only this file has it, so that a new commit compiles
# no other file of core again.
set_source_files_properties(src/wall_clock.cpp PROPERTIES COMPILE_DEFINITIONS "BN_COMMIT_TIME=${BN_COMMIT_TIME}")

# Global operator new / delete replacements and the heap-failure hook. An
# OBJECT library, because replacement operators must be linked into the final
# executable unconditionally; a static archive member would only be pulled in
# if something happened to reference it first. Every executable links this.
add_library(bn_core_runtime OBJECT
  src/runtime/new_delete.cpp)
target_include_directories(bn_core_runtime PUBLIC include)
target_link_libraries(bn_core_runtime PRIVATE bn_options)
