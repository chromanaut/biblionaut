// Puts standard output and standard error in binary mode, in every program
// that Biblionaut builds on Windows (cmake/BnWindows.cmake).
//
// Windows opens both streams in text mode, which writes each "\n" as "\r\n".
// That would change the bytes of a file that a tool writes to its output, and
// the lines that a test compares.

#include <fcntl.h>
#include <io.h>

#include <cstdio>
#include <initializer_list>

namespace {

bool MakeStandardStreamsBinary() {
  bool binary = true;
  for (std::FILE* stream : {stdout, stderr}) {
    const int descriptor = _fileno(stream);
    // _fileno() returns a negative number for a stream that Windows did not
    // connect to anything.
    if (descriptor >= 0) {
      binary = _setmode(descriptor, _O_BINARY) != -1 && binary;
    }
  }
  return binary;
}

// Runs as the program starts, before main().
[[maybe_unused]] const bool kStandardStreamsBinary = MakeStandardStreamsBinary();

}  // namespace
