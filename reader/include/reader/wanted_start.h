#pragma once

#include <cstdint>
#include <string>

namespace bn::reader {

// How much of a chapter the page that the reader waits for needs, as the page
// finder (reader/page_finder.h) works it out and the shelf importer
// (reader/shelf_importer.h) imports it: so many characters from the chapter's
// beginning, or from an id in it. No characters ask for the whole chapter.
// epub::ChapterStart is the same for the chapter importer, which does not own
// the id.
struct WantedStart {
  std::uint32_t characters = 0;
  std::string id;
};

}  // namespace bn::reader
