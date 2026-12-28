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

// One resume through its first glyph resolution, including pager lookahead.
struct Restart {
  using Reason = font_tool::ReaderMeasure::Eligibility;
  // An offer is a paragraph's only text item, so its text identifies it.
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
