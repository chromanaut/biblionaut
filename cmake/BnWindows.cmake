# On Windows, two files make every program this build makes behave as it
# does on the other systems, which it would not do by default:
#
#   windows/program.manifest     its code page is UTF-8, so that its
#                                arguments, its environment and the names
#                                of files are UTF-8, not the "ANSI" code
#                                page Windows would otherwise use;
#   windows/standard_streams.cpp its standard output and error are binary,
#                                so that "\n" goes out as written and not as
#                                "\r\n".
#
# bn_windows_programs(directory) adds both files to every executable defined
# in the directory and in its subdirectories. The root CMakeLists.txt calls
# it last, once every program has been defined.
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
