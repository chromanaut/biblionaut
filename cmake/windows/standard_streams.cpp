// Compiled into every program Biblionaut builds on Windows
// (cmake/BnWindows.cmake).
//
// It puts standard output and standard error in binary mode, so that they
// carry exactly the bytes the program writes, as on every other system.
// Windows opens them in text mode, which writes each "\n" as "\r\n", so a
// tool that writes a file's bytes, or lines that another program compares,
// would output bytes it did not write.

#include <fcntl.h>
#include <io.h>

#include <cstdio>
#include <initializer_list>

namespace {

bool MakeStandardStreamsBinary() {
  bool binary = true;
  for (std::FILE* stream : {stdout, stderr}) {
    const int descriptor = _fileno(stream);
    // A program started without a destination for a stream has no
    // descriptor for that stream.
    if (descriptor >= 0) {
      binary = _setmode(descriptor, _O_BINARY) != -1 && binary;
    }
  }
  return binary;
}

// Runs as the program starts, before main().
[[maybe_unused]] const bool kStandardStreamsBinary = MakeStandardStreamsBinary();

}  // namespace
