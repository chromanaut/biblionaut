# bn-trace decodes the diagnostic stream of a device or of a desktop run, prints
# it, and writes a timeline for ui.perfetto.dev.
#
# The decoder is a library, so that the tests can use it without the program.
add_library(bn_trace_tool STATIC
  decoder.cpp
  input.cpp
  memory_summary.cpp
  names.cpp
  output.cpp
  slow_turns.cpp
  summary.cpp)
# Each operating system reads the device's serial line with its own code.
if(WIN32)
  target_sources(bn_trace_tool PRIVATE input_windows.cpp)
  # SetupAPI lists the COM ports and the driver of each.
  target_link_libraries(bn_trace_tool PRIVATE setupapi)
else()
  target_sources(bn_trace_tool PRIVATE input_posix.cpp)
endif()
# Files include the headers as "trace/<file>.h".
target_include_directories(bn_trace_tool PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
# bn_books, bn_ui, bn_epub, and bn_hw provide their lists of trace ids. Add each
# part that gains trace ids.
target_link_libraries(bn_trace_tool
  PUBLIC bn_core bn_books bn_ui bn_epub bn_hw
  PRIVATE bn_options)

add_executable(bn-trace main.cpp)
target_link_libraries(bn-trace PRIVATE bn_trace_tool bn_options)
