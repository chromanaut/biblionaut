// FreeType opens a font file by its path with this function, which the
// device's build of FreeType leaves out along with the rest of ftsystem.c
// (third_party/freetype/device.cmake). The check opens fonts in memory only,
// so nothing calls it; FreeType's code for opening a face still names it.
// NOLINTNEXTLINE(readability-identifier-naming): the name is FreeType's.
extern "C" int FT_Stream_Open(void* /*stream*/, const char* /*path*/) {
  return 1;  // FT_Err_Cannot_Open_Resource
}
