# Copies the fonts image IMAGE to OUT for flashing, if IMAGE is a fonts
# image and the fonts partition, of PARTITION_BYTES bytes, has room for it:
#
#   cmake -DIMAGE=... -DOUT=... -DPARTITION_BYTES=... -P fonts_image.cmake
#
# PARTITION_BYTES is in the form that ESP-IDF's partition tool prints a size
# in: hex, with a 0x prefix.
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
  # BuiltinFace locates the v7 directory on page 80. A conventional
  # BNFN image or an older built-in pack cannot start this reader.
  math(EXPR bn_directory "80 * 65536")
  math(EXPR bn_update_bytes "13 * 1024 * 1024")
  math(EXPR bn_full_bytes "14 * 1024 * 1024")
  if(NOT (bn_image_bytes EQUAL bn_update_bytes OR bn_image_bytes EQUAL bn_full_bytes))
    message(FATAL_ERROR "This reader needs a complete builtin-fonts image or its cache-preserving update.")
  endif()
  file(READ "${IMAGE}" bn_directory_magic OFFSET ${bn_directory} LIMIT 4 HEX)
  if(NOT bn_directory_magic STREQUAL "424e4607")
    message(FATAL_ERROR "This reader needs the version 7 pack. Rebuild builtin-fonts.")
  endif()
endif()
file(COPY_FILE "${IMAGE}" "${OUT}" ONLY_IF_DIFFERENT)
message(STATUS "The fonts image: ${bn_image_bytes} bytes of the partition's ${bn_partition_bytes}.")
