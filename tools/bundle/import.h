#pragma once

#include <string>

// How bn-bundle imports a book: it turns the book's chapters into segments
// of its bundle.

namespace bn::tools {

// Imports chapters of the EPUB at `bookPath` into the bundle at
// `bundlePath`, which was built from that EPUB: the chapter whose number is
// `which`, or every chapter if `which` is "all". Commits each chapter
// before it goes on to the next. Prints a line for each chapter, and one for
// the memory that the import was given. Returns the program's exit status.
int ImportChapters(const std::string& bookPath, const std::string& bundlePath, const std::string& which);

}  // namespace bn::tools
