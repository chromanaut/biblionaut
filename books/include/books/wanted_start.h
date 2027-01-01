#pragma once

#include <cstdint>
#include <string>

namespace bn::reader {

// How much of a chapter to import for the page that the reader waits for:
// `characters` characters from the chapter's beginning, or from `id` if it is
// not empty. If `characters` is 0, the whole chapter. The page finder
// (books/page_finder.h) chooses the amount, and the shelf importer
// (books/shelf_importer.h) imports it. The chapter importer uses
// epub::ChapterStart instead, which does not own the id.
struct WantedStart {
  std::uint32_t characters = 0;
  std::string id;
};

}  // namespace bn::reader
