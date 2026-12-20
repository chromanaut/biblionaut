# Only the A4 needs a SPARC assembler. Homebrew keeps LLVM off PATH.
set(gsl_llvm_paths /opt/homebrew/opt/llvm/bin /usr/local/opt/llvm/bin)
find_program(gsl_mc llvm-mc PATHS ${gsl_llvm_paths} NO_CMAKE_FIND_ROOT_PATH REQUIRED)
find_program(gsl_objcopy llvm-objcopy PATHS ${gsl_llvm_paths} NO_CMAKE_FIND_ROOT_PATH REQUIRED)

include("${bn_root}/cmake/BnDownload.cmake")
set(gsl_version "v0.2.0")
set(gsl_source "gslx680-a4-${gsl_version}")
bn_download("https://github.com/chromanaut/gslx680-lab/releases/download/${gsl_version}/${gsl_source}.tar.gz"
            "8747fad0e8012b7baa61ad1b0a79ed87c6220afd302c928a88c36cf121945136" gsl_archive)
set(gsl_dir "${CMAKE_CURRENT_BINARY_DIR}/${gsl_source}")
file(ARCHIVE_EXTRACT INPUT "${gsl_archive}" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}")
idf_build_get_property(gsl_python PYTHON)
set(gsl_packer "${CMAKE_CURRENT_LIST_DIR}/pack_gslx680.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${gsl_packer}")
execute_process(
  COMMAND "${gsl_mc}" -triple=sparc -filetype=obj -I firmware firmware/combined.s -o combined.o
  WORKING_DIRECTORY "${gsl_dir}" COMMAND_ERROR_IS_FATAL ANY)
execute_process(
  COMMAND "${gsl_objcopy}" -O binary -j .text combined.o combined.text
  WORKING_DIRECTORY "${gsl_dir}" COMMAND_ERROR_IS_FATAL ANY)
execute_process(
  COMMAND "${gsl_python}" "${gsl_packer}" combined.text gslx680.bin
  WORKING_DIRECTORY "${gsl_dir}" COMMAND_ERROR_IS_FATAL ANY)

# Require the exact 22 pages tested on both A4 variants.
file(SHA256 "${gsl_dir}/gslx680.bin" gsl_hash)
if(NOT gsl_hash STREQUAL "f8b60cf911fb495fe8c20c624e0293222f4eb0ef4895171b137aee3765fe718b")
  message(FATAL_ERROR "Unexpected packed GSLX680 program: ${gsl_hash}")
endif()
target_add_binary_data(${COMPONENT_LIB} "${gsl_dir}/gslx680.bin" BINARY RENAME_TO kGslx680Program)
