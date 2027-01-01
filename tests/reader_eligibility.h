#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <string_view>

#include "font/reader_measure.h"

namespace bn::test {
namespace viewer {
struct Fixture;
}

// The text that the pager offers to the trial measure (ReaderMeasure) after one
// restart, up to the first resolution of a page's glyphs. It includes
// paragraphs that the pager lays out ahead of the page.
struct Restart {
  using Reason = font_tool::ReaderMeasure::Eligibility;
  // The reason for each offered text. An offer is the only text item of its
  // paragraph, so its text identifies the paragraph.
  std::map<std::string, Reason, std::less<>> offered;
  std::string eligibleText;
  void Record(Reason reason, std::string_view text);
};

class EligibilityReport {
 public:
  void Add(viewer::Fixture& viewer, const Restart& restart);
  void Print() const;

 private:
  struct Counts {
    std::size_t characters = 0;
    std::size_t noOffers = 0;
    std::size_t excluded = 0;
  };
  std::map<std::string_view, Counts> totals_;
};
}  // namespace bn::test
