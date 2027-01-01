// FreeType opens a font file by its path with this function. The device's build
// omits the original with the rest of ftsystem.c
// (third_party/freetype/device.cmake). The firmware never opens a font by its
// path, but FreeType's code for opening a face still refers to the function.
// NOLINTNEXTLINE(readability-identifier-naming): the name is FreeType's.
extern "C" int FT_Stream_Open(void* /*stream*/, const char* /*path*/) {
  return 1;  // FT_Err_Cannot_Open_Resource
}
