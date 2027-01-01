# Two files make the programs behave on Windows as they do on other systems:
#
#   windows/program.manifest      selects UTF-8 as the code page of arguments,
#                                 environment variables, and file names, in
#                                 place of the system's "ANSI" code page
#   windows/standard_streams.cpp  puts standard output and standard error in
#                                 binary mode, so that Windows does not write
#                                 "\n" as "\r\n"
#
# bn_windows_programs(directory) adds both files to every executable of the
# directory and its subdirectories. The root CMakeLists.txt calls it last,
# after it has defined every program.
function(bn_windows_programs directory)
  get_property(targets DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
  foreach(target IN LISTS targets)
    get_target_property(type ${target} TYPE)
    if(type STREQUAL "EXECUTABLE")
      target_sources(${target} PRIVATE
        "${BN_ROOT}/cmake/windows/program.manifest"
        "${BN_ROOT}/cmake/windows/standard_streams.cpp")
    endif()
  endforeach()
  get_property(inside DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
  foreach(child IN LISTS inside)
    bn_windows_programs("${child}")
  endforeach()
endfunction()
