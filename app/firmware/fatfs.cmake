# Makes ESP-IDF's FatFS component compile a patched copy of ff.c from the build
# directory, and leaves the installed ESP-IDF unchanged (docs/building.md, Device
# build). fatfs.patch makes FatFS clear a new directory cluster several sectors
# at a time, and adds f_resume(), with which an open file stays usable after the
# firmware mounts the card again.
#
# If the hash below no longer matches after an update of ESP-IDF, review the patch
# against the new ff.c before you change the hash.
idf_component_get_property(fatfs_lib fatfs COMPONENT_LIB)
idf_component_get_property(fatfs_dir fatfs COMPONENT_DIR)
set(fatfs_source "${fatfs_dir}/src/ff.c")
set(fatfs_patch "${CMAKE_CURRENT_LIST_DIR}/fatfs.patch")
set(fatfs_copy "${CMAKE_CURRENT_BINARY_DIR}/fatfs/ff.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${fatfs_source}" "${fatfs_patch}")
file(SHA256 "${fatfs_source}" fatfs_hash)
if(NOT fatfs_hash STREQUAL "b9b79c2c523b9d079b30c19157af15d6c60d0be02ab9ecba353a2e2cde9da253")
  message(FATAL_ERROR "FatFS changed. Review fatfs.patch against ${fatfs_source}.")
endif()

find_program(bn_patch patch REQUIRED NO_CMAKE_FIND_ROOT_PATH)
execute_process(
  COMMAND "${bn_patch}" -s -f -o - "${fatfs_source}" "${fatfs_patch}"
  OUTPUT_VARIABLE fatfs_patched COMMAND_ERROR_IS_FATAL ANY)
file(CONFIGURE OUTPUT "${fatfs_copy}" CONTENT "@fatfs_patched@" @ONLY)
unset(fatfs_patched)

get_target_property(fatfs_sources ${fatfs_lib} SOURCES)
if(NOT fatfs_source IN_LIST fatfs_sources)
  message(FATAL_ERROR "The FatFS component no longer builds src/ff.c.")
endif()
list(REMOVE_ITEM fatfs_sources "${fatfs_source}")
list(APPEND fatfs_sources "${fatfs_copy}")
set_property(TARGET ${fatfs_lib} PROPERTY SOURCES "${fatfs_sources}")
