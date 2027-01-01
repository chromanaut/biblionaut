# Downloads, assembles, and embeds the program that the Eegoread A4's GSLX680
# touch controller runs (docs/eegoreada4.md, Touch).
#
# The controller is a SPARC, so this needs LLVM's SPARC assembler. Neither
# Homebrew nor LLVM's own packages for Ubuntu (tools/setup-ubuntu.sh) put LLVM on
# PATH. The Ubuntu packages put each major version in a separate directory.
file(STRINGS "${bn_root}/tools/llvm-version" gsl_llvm_version LIMIT_COUNT 1)
set(gsl_llvm_paths /opt/homebrew/opt/llvm/bin /usr/local/opt/llvm/bin "/usr/lib/llvm-${gsl_llvm_version}/bin")
find_program(gsl_mc llvm-mc PATHS ${gsl_llvm_paths} NO_CMAKE_FIND_ROOT_PATH REQUIRED)
find_program(gsl_objcopy llvm-objcopy PATHS ${gsl_llvm_paths} NO_CMAKE_FIND_ROOT_PATH REQUIRED)

include("${bn_root}/cmake/BnDownload.cmake")
set(gsl_version "v0.2.1")
set(gsl_source "gslx680-a4-${gsl_version}")
bn_download("https://github.com/chromanaut/gslx680-lab/releases/download/${gsl_version}/${gsl_source}.tar.gz"
            "b5b6c7614c6af77fb164ff4cdb8e23d7bdbcafd2b29c798939a65ea4b76619cb" gsl_archive)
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

# The result must be exactly the 22 pages of the pinned release.
file(SHA256 "${gsl_dir}/gslx680.bin" gsl_hash)
if(NOT gsl_hash STREQUAL "e8bb0a02196e87552b1972ec6edb425032e7e41e27b14cc7e46de3879b525e32")
  message(FATAL_ERROR "Unexpected packed GSLX680 program: ${gsl_hash}")
endif()
target_add_binary_data(${COMPONENT_LIB} "${gsl_dir}/gslx680.bin" BINARY RENAME_TO kGslx680Program)
