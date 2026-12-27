# bn-trace: decodes the diagnostic stream a device (or a desktop run) sends,
# prints it, and writes a timeline for ui.perfetto.dev.
#
# The decoder is a library, so the tests can drive it without the program.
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
  # SetupAPI, which lists the COM ports and what drives each.
  target_link_libraries(bn_trace_tool PRIVATE setupapi)
else()
  target_sources(bn_trace_tool PRIVATE input_posix.cpp)
endif()
# Sources include each other as "trace/<file>.h".
target_include_directories(bn_trace_tool PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
# The library links bn_reader, bn_ui, bn_epub and bn_hw for their lists of
# trace ids. Add here each part that gains trace ids.
target_link_libraries(bn_trace_tool
  PUBLIC bn_core bn_reader bn_ui bn_epub bn_hw
  PRIVATE bn_options)

add_executable(bn-trace main.cpp)
target_link_libraries(bn-trace PRIVATE bn_trace_tool bn_options)
