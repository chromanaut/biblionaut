// Compiled into every program Biblionaut builds on Windows
// (cmake/BnWindows.cmake).
//
// Its standard output and standard error carry the bytes the program
// writes, as on every other system. Windows starts them in text mode, in
// which each "\n" goes out as "\r\n": a tool that writes a file's bytes, or
// lines that another program compares, would give out what it did not
// write.

#include <fcntl.h>
#include <io.h>

#include <cstdio>
#include <initializer_list>

namespace {

bool MakeStandardStreamsBinary() {
  bool binary = true;
  for (std::FILE* stream : {stdout, stderr}) {
    const int descriptor = _fileno(stream);
    // A program started with nowhere for a stream to go has no descriptor for it.
    if (descriptor >= 0) {
      binary = _setmode(descriptor, _O_BINARY) != -1 && binary;
    }
  }
  return binary;
}

// As the program starts, before main().
[[maybe_unused]] const bool kStandardStreamsBinary = MakeStandardStreamsBinary();

}  // namespace
