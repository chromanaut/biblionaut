# Copies the fonts image IMAGE to OUT for flashing. Stops the build if IMAGE is
# not a fonts image or does not fit in the partition of PARTITION_BYTES bytes:
#
#   cmake -DIMAGE=... -DOUT=... -DPARTITION_BYTES=... -P fonts_image.cmake
#
# PARTITION_BYTES is hexadecimal with a 0x prefix, as ESP-IDF's partition tool
# prints it. With REQUIRE_BUILTINS, check_fonts.py also checks the font files
# against CHECKSUMS. If CHECKSUMS is not set, it uses the checksums of the Noto
# files.
file(SIZE "${IMAGE}" bn_image_bytes)
math(EXPR bn_partition_bytes "${PARTITION_BYTES}")
if(bn_image_bytes GREATER bn_partition_bytes)
  message(FATAL_ERROR "The fonts image ${IMAGE} is ${bn_image_bytes} bytes, and the fonts partition has "
                      "${bn_partition_bytes}.")
endif()
# "BNFN", as hex.
file(READ "${IMAGE}" bn_image_magic LIMIT 4 HEX)
if(NOT bn_image_magic STREQUAL "424e464e")
  message(FATAL_ERROR "${IMAGE} is not a fonts image: it does not begin with BNFN. bn-font makes one.")
endif()
if(REQUIRE_BUILTINS)
  if(NOT PYTHON)
    find_program(PYTHON NAMES python3 python REQUIRED)
  endif()
  if(NOT CHECKSUMS)
    set(CHECKSUMS "${CMAKE_CURRENT_LIST_DIR}/../../tools/font/presets/builtin.crc")
  endif()
  execute_process(COMMAND "${PYTHON}" "${CMAKE_CURRENT_LIST_DIR}/check_fonts.py" "${IMAGE}" "${CHECKSUMS}"
                  COMMAND_ERROR_IS_FATAL ANY)
endif()
file(COPY_FILE "${IMAGE}" "${OUT}" ONLY_IF_DIFFERENT)
message(STATUS "The fonts image: ${bn_image_bytes} bytes of the partition's ${bn_partition_bytes}.")
