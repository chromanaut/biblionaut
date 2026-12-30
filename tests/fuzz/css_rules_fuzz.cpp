// The fuzz target for the rule table and the cascade (epub/css_rules.h),
// for the computed style of each element (epub/style_stack.h), and for the
// blocks that a document is divided into (epub/document_blocks.h).
//
// The input:
//
//   byte 0   bits 0 to 1: how much memory the table has
//            bits 2 to 3: how much the cascade has, for the open elements
//            bits 4 to 5: how the document's list of sheets is ordered, and
//                         whether one is left out of it
//            bits 6 to 7: how many open elements the style stack and
//                         DocumentBlocks keep
//   the rest up to four sheets and then a document, separated by zero
//            bytes: whatever comes last is the document
//
// A document is not XML, which has its own target, but one line for each
// call a parser would make: `<name|attribute|value|...` for an element
// that opens, with as many attributes as it has, `>` for one that closes,
// `"` followed by text for text, and `#` for a picture. The target skips
// any other line.
//
// The target reads all the sheets but the last into a table, records the
// table's position, reads the last sheet, and walks the document with a
// cascade, beside a simple computation of the same rules (the reference in
// tests/support). It then rolls the table back to the recorded position
// and walks the document again. What has to hold, whatever the bytes:
//
//   - the table stays inside its memory, and its counts describe what it
//     holds: no more nodes or sheets than its header allows;
//   - if the table left no rule out, the cascade assigns every element, and
//     its first letter, exactly what the reference assigns, however little
//     memory the cascade has. That holds up to the first element that has more
//     tests of its attributes than the cascade makes: the reference makes them
//     all;
//   - no element requires more work than MostWorkFor() allows, the bytes
//     that its attributes' tests compare included, and TooManyTests() counts an
//     element once, and only if its tests did kMostTestWork;
//   - every value set names a property, a keyword and a unit that exist,
//     and has a number within kCssMaxNumber;
//   - a table that was rolled back is as it was: it has the same size, and
//     walking the document with it produces what a table that never read
//     the last sheet produces;
//   - a style stack beside the cascade counts the open elements, keeps no
//     more of them and no more languages than it has room for, counts each
//     element nested deeper than that, and does no more work for an
//     element than MostWorkFor() allows. What it reports for an element
//     uses only kinds and bits that exist. An element inside an element
//     whose display is `none` has display `none` too. A block's own text is
//     neither raised nor lowered, and no text is both. A line height has an
//     amount of its own kind and none of the other kind. The stack reports
//     a first letter exactly where a rule set something for one. What it
//     reports that an open element passes on to the elements inside it is
//     what it reported for that element as it opened. The target works out
//     for itself what `visibility` and `opacity` hide, and an element whose
//     text is hidden generates no mark, and one whose pictures are hidden
//     has no line along it. The second walk of the document produces the
//     same results;
//   - DocumentBlocks reports for each element what the style stack reports.
//     A block ends only where one is open, and only as an element opens or
//     closes. A block begins only where none is open. White space begins no
//     block, and other text and a picture are always part of a block,
//     unless they are inside an element whose display is `none`, where
//     nothing happens at all, or the book hides them in another way, where
//     they are not shown; a hidden `br` begins no block. In a drawing (an
//     `svg`), text, a line end and a rule begin nothing and are not shown,
//     and a picture is as anywhere else; DrawingsLeftOut() counts the
//     drawings that had text, a line end or a rule in them, or no picture,
//     except for what is hidden. A block's record has a kind that exists. A
//     heading, and only a heading, has a level, and a horizontal rule has
//     no marker and no first letter. A block has outer markers only if it
//     has a marker of its own, at most kMostOuterMarkers of them, and none
//     that is none. The block of an empty item begins and ends as the item
//     closes, where no block is open: it is a list item's or a heading's,
//     with a marker that is not none. Floated text ends only in a block that
//     began with it. A block in a table cell has spans of 1 to 255 and a
//     table depth of 1 to kMostOpenTables, and a block outside any cell
//     records nothing about a cell. A block is a note's text exactly where
//     it begins inside an element that the target itself finds marked as a
//     note, and that DocumentBlocks keeps. No call does more work than
//     MostWorkFor() allows. Where a reversed list needs a second walk
//     (NeedsAgain()), the target walks the document again from
//     BeginAgain(): no call of that walk needs a third, and it reports the
//     same changes and leaves out the same lists as the first.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/byte_source.h"
#include "css_reference.h"
#include "epub/css.h"
#include "epub/css_rules.h"
#include "epub/document_blocks.h"
#include "epub/style_stack.h"
#include "epub/xml.h"
#include "fuzz_support.h"

namespace {

using bn::epub::CssCascade;
using bn::epub::CssProperty;
using bn::epub::CssReader;
using bn::epub::CssRules;
using bn::epub::CssStyle;
using bn::epub::CssUnit;
using bn::epub::CssValue;

constexpr std::array<std::size_t, 4> kTableBytes = {65535, 4096, 300, 40};
constexpr std::array<std::size_t, 4> kCascadeBytes = {4096, 96, 6, 0};
constexpr std::array<std::size_t, 4> kStyleLevels = {32, 3, 1, 0};
constexpr std::size_t kMostSheets = 4;
// The target truncates a document that has more elements than this, and
// passes an element no more attributes than this: it tests the table, not
// how long a test can be made to take.
constexpr std::size_t kMostElements = 200;
constexpr std::size_t kMostAttributes = 24;

// One element of a document: its name and attributes, or that it closes.
struct Step {
  bool opens = false;
  bool text = false;     // Text: `name` is the text.
  bool picture = false;  // A picture.
  std::string name;
  std::vector<std::pair<std::string, std::string>> attributes;
};

// Whether `name` is `small` in letters of either case.
bool Named(std::string_view name, std::string_view small) {
  return name.size() == small.size() && std::equal(name.begin(), name.end(), small.begin(), [](char a, char b) {
           return (a >= 'A' && a <= 'Z' ? static_cast<char>(a - 'A' + 'a') : a) == b;
         });
}

std::vector<Step> StepsOf(std::string_view document) {
  std::vector<Step> steps;
  std::size_t opened = 0;
  std::size_t depth = 0;
  while (!document.empty()) {
    const std::size_t end = std::min(document.find('\n'), document.size());
    std::string_view line = document;
    line.remove_suffix(document.size() - end);
    document.remove_prefix(std::min(end + 1, document.size()));
    if (line == ">" && depth > 0) {
      steps.push_back({});
      --depth;
    } else if (!line.empty() && line.front() == '"') {
      Step step;
      step.text = true;
      step.name = line.substr(1);
      steps.push_back(std::move(step));
    } else if (line == "#") {
      Step step;
      step.picture = true;
      steps.push_back(std::move(step));
    } else if (!line.empty() && line.front() == '<' && opened < kMostElements) {
      Step step;
      step.opens = true;
      line.remove_prefix(1);
      std::vector<std::string> fields;
      while (true) {
        const std::size_t bar = std::min(line.find('|'), line.size());
        std::string_view field = line;
        field.remove_suffix(line.size() - bar);
        fields.emplace_back(field);
        if (bar == line.size()) {
          break;
        }
        line.remove_prefix(bar + 1);
      }
      step.name = fields.front();
      for (std::size_t i = 1; i + 1 < fields.size() && step.attributes.size() < kMostAttributes; i += 2) {
        // A parser reports each attribute name only once.
        const bool again =
            std::ranges::any_of(step.attributes, [&](const auto& has) { return has.first == fields[i]; });
        if (!again) {
          step.attributes.emplace_back(fields[i], fields[i + 1]);
        }
      }
      steps.push_back(std::move(step));
      ++opened;
      ++depth;
    }
  }
  // Whatever is open at the end closes.
  for (; depth > 0; --depth) {
    steps.push_back({});
  }
  return steps;
}

void Read(std::string_view sheet, bn::epub::CssHandler& handler) {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): characters, as the bytes they are.
  bn::core::MemoryByteSource source({reinterpret_cast<const std::uint8_t*>(sheet.data()), sheet.size()});
  CssReader reader;
  (void)reader.Read(source, handler);
}

void CheckValues(const CssStyle& style) {
  BN_FUZZ_CHECK((style.set >> bn::epub::kCssProperties) == 0, "a property set that there is not");
  for (std::size_t property = 0; property < bn::epub::kCssProperties; ++property) {
    if (((style.set >> property) & 1U) == 0) {
      continue;
    }
    const CssValue& value = style.values[property];
    BN_FUZZ_CHECK(value.kind <= CssValue::Kind::kFamilies, "a kind of value that there is not");
    if (value.kind == CssValue::Kind::kKeyword) {
      BN_FUZZ_CHECK(std::size_t{std::to_underlying(value.keyword)} < bn::epub::kCssKeywords, "a keyword there is not");
    } else if (value.kind == CssValue::Kind::kLength) {
      BN_FUZZ_CHECK(value.unit <= CssUnit::kPercent, "a unit there is not");
      BN_FUZZ_CHECK(value.number >= -bn::epub::kCssMaxNumber && value.number <= bn::epub::kCssMaxNumber,
                    "a number further from zero than a number can be");
    } else {
      BN_FUZZ_CHECK(value.familyClass >= bn::epub::CssFamilyClass::kSerif &&
                        value.familyClass <= bn::epub::CssFamilyClass::kOther,
                    "a list of families that comes to no kind of face");
      BN_FUZZ_CHECK(value.families.empty(), "a cascade gave the names of a list of families");
    }
  }
}

// Whether a document_blocks.h's rules make an element a note: a prefixed
// `type` with one of the words of a note, or a `role` with one of a note's
// roles. The target splits the words itself, so that it shares nothing with
// the code it tests.
bool MarksNote(const std::vector<std::pair<std::string, std::string>>& attributes) {
  const auto has = [](const std::string& value, std::initializer_list<std::string_view> words) {
    std::vector<std::string> split(1);
    for (const char ch : value) {
      if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') {
        split.emplace_back();
      } else {
        split.back() += ch;
      }
    }
    return std::ranges::any_of(split, [&words](const std::string& word) {
      return std::ranges::find(words, std::string_view(word)) != words.end();
    });
  };
  return std::ranges::any_of(attributes, [&has](const auto& attribute) {
    const auto& [name, value] = attribute;
    const std::size_t colon = name.rfind(':');
    if (colon != std::string::npos && name.compare(colon + 1, std::string::npos, "type") == 0) {
      return has(value, {"footnote", "endnote", "rearnote"});
    }
    return name == "role" && has(value, {"doc-footnote", "doc-endnote"});
  });
}

// A digest of everything the cascade reported for a document, to compare
// one walk with another.
struct Said {
  std::uint32_t digest = 0;
  void Add(std::uint32_t value) noexcept { digest = (digest * 31U) + value; }
  void Add(const CssStyle& style) noexcept {
    Add(static_cast<std::uint32_t>(style.set));
    Add(static_cast<std::uint32_t>(style.set >> 32U));
    for (std::size_t property = 0; property < bn::epub::kCssProperties; ++property) {
      if (((style.set >> property) & 1U) != 0) {
        const CssValue& value = style.values[property];
        Add(std::uint32_t{std::to_underlying(value.kind)} + std::uint32_t{std::to_underlying(value.keyword)} +
            static_cast<std::uint32_t>(value.number) + std::uint32_t{std::to_underlying(value.unit)} +
            std::uint32_t{std::to_underlying(value.familyClass)});
      }
    }
  }
};

// Checks that a text style's values exist, and adds the style to the digest.
void CheckText(const bn::epub::TextStyle& text, const bn::epub::StyleStack& stack, Said& said) {
  constexpr auto kNoSuchBits = static_cast<std::uint16_t>(~bn::epub::kTextBits);
  BN_FUZZ_CHECK((text.bits & kNoSuchBits) == 0 && (text.fromBook & kNoSuchBits) == 0,
                "a bit of how text is set that there is not");
  BN_FUZZ_CHECK((text.bits & bn::epub::kTextRaised) == 0 || (text.bits & bn::epub::kTextLowered) == 0,
                "text that is both raised and lowered");
  BN_FUZZ_CHECK(text.family <= bn::epub::CssFamilyClass::kOther, "a kind of face there is not");
  BN_FUZZ_CHECK(text.language <= stack.Languages(), "a language that is not kept");
  said.Add(text.bits + (std::uint32_t{text.fromBook} << 8U) + (std::uint32_t{text.size} << 16U));
  said.Add(static_cast<std::uint16_t>(text.letterSpacing));
  said.Add(std::uint32_t{std::to_underlying(text.family)} + (text.familyFromBook ? 16U : 0U) +
           (text.sizeFromBook ? 32U : 0U) + (std::uint32_t{text.language} << 8U));
}

void Add(const bn::epub::StyleLength& length, Said& said) {
  said.Add(static_cast<std::uint16_t>(length.em) + (std::uint32_t{static_cast<std::uint16_t>(length.px)} << 16U));
  said.Add(static_cast<std::uint16_t>(length.percent));
}

// Checks an element's computed style against what its header promises,
// and adds it to the digest. `insideNothing` is whether an element it is
// inside has display `none`.
void CheckElement(const bn::epub::ElementStyle& element, const CssStyle& firstLetter, bool insideNothing,
                  const bn::epub::StyleStack& stack, Said& said) {
  using bn::epub::StyleDisplay;
  BN_FUZZ_CHECK(element.display <= StyleDisplay::kListItem, "a way of being on a page that there is not");
  BN_FUZZ_CHECK(!insideNothing || element.display == StyleDisplay::kNone,
                "an element inside one that is nothing is something");
  said.Add(std::uint32_t{std::to_underlying(element.display)});
  BN_FUZZ_CHECK(element.before <= bn::epub::StyleQuote::kNoClose && element.after <= bn::epub::StyleQuote::kNoClose,
                "a quote that there is not");
  if (element.display == StyleDisplay::kNone) {
    BN_FUZZ_CHECK(element.before == bn::epub::StyleQuote::kNone && element.after == bn::epub::StyleQuote::kNone,
                  "an element that is nothing generates a quote");
    return;
  }
  said.Add(std::uint32_t{std::to_underlying(element.before)} +
           (std::uint32_t{std::to_underlying(element.after)} << 4U) + (element.noQuotes ? 256U : 0U) +
           (element.invisible ? 512U : 0U) + (element.transparent ? 1024U : 0U));
  BN_FUZZ_CHECK(element.ShowsText() ||
                    (element.before != bn::epub::StyleQuote::kOpen && element.before != bn::epub::StyleQuote::kClose &&
                     element.after != bn::epub::StyleQuote::kOpen && element.after != bn::epub::StyleQuote::kClose),
                "an element whose text is hidden generates a mark");
  BN_FUZZ_CHECK(element.ShowsPictures() || element.borders == 0, "a hidden element has a line along it");
  CheckText(element.text, stack, said);
  constexpr auto kMoved = static_cast<std::uint16_t>(bn::epub::kTextRaised | bn::epub::kTextLowered);
  BN_FUZZ_CHECK(element.display == StyleDisplay::kInline || (element.text.bits & kMoved) == 0,
                "a block whose text is raised or lowered");
  BN_FUZZ_CHECK(element.align <= bn::epub::StyleAlign::kEnd && element.marker <= bn::epub::StyleMarker::kUpperRoman &&
                    element.lineHeight.kind <= bn::epub::StyleLineHeight::Kind::kLength &&
                    element.floated <= bn::epub::StyleFloat::kRight,
                "an alignment, a marker, a kind of line height or a side that there is not");
  BN_FUZZ_CHECK((element.marginFromBook & 0xF0U) == 0 && (element.paddingFromBook & 0xF0U) == 0,
                "a side that there is not");
  BN_FUZZ_CHECK(
      (element.lineHeight.kind == bn::epub::StyleLineHeight::Kind::kMultiple || element.lineHeight.multiple == 0) &&
          (element.lineHeight.kind == bn::epub::StyleLineHeight::Kind::kLength || element.lineHeight.length.IsZero()),
      "a distance between lines that is of one kind and has an amount of another");
  BN_FUZZ_CHECK(element.hasFirstLetter == (firstLetter.set != 0),
                "a first letter told of that no rule set, or one that a rule set not told of");
  said.Add(std::uint32_t{std::to_underlying(element.align)} +
           (std::uint32_t{std::to_underlying(element.marker)} << 4U) +
           (std::uint32_t{std::to_underlying(element.lineHeight.kind)} << 8U) +
           (std::uint32_t{std::to_underlying(element.floated)} << 12U) +
           (std::uint32_t{element.lineHeight.multiple} << 16U));
  said.Add((element.alignFromBook ? 1U : 0U) + (element.hasIndent ? 2U : 0U) + (element.indentFromBook ? 4U : 0U) +
           (element.lineHeightFromBook ? 8U : 0U) + (element.markerFromBook ? 16U : 0U) +
           (element.rightToLeft ? 32U : 0U) + (std::uint32_t{std::to_underlying(element.whiteSpace)} << 20U) +
           (element.marginLeftAuto ? 128U : 0U) + (element.marginRightAuto ? 256U : 0U) +
           (element.hasWidth ? 512U : 0U) + (element.hasHeight ? 1024U : 0U) + (element.breakBefore ? 2048U : 0U) +
           (element.breakAfter ? 4096U : 0U) + (element.keepWithNext ? 8192U : 0U) +
           (element.keepTogether ? 16384U : 0U) + (element.keepWithNextFromBook ? 32768U : 0U) +
           (std::uint32_t{element.marginFromBook} << 16U) + (std::uint32_t{element.paddingFromBook} << 24U));
  said.Add(element.keepWithPrevious ? 1U : 0U);
  Add(element.indent, said);
  Add(element.lineHeight.length, said);
  Add(element.width, said);
  Add(element.height, said);
  for (std::size_t side = 0; side < 4; ++side) {
    Add(element.margin.at(side), said);
    Add(element.padding.at(side), said);
  }
  if (element.hasFirstLetter) {
    CheckText(element.firstLetter, stack, said);
    said.Add(element.firstLetterFloated ? 1U : 0U);
  }
}

// Checks a block's record against what its header promises, and adds it to
// the digest.
void CheckRecord(const bn::epub::BlockRecord& record, const bn::epub::StyleStack& stack, Said& said) {
  using bn::epub::BlockKind;
  BN_FUZZ_CHECK(record.kind <= BlockKind::kTableCell, "a kind of block that there is not");
  BN_FUZZ_CHECK(record.kind == BlockKind::kHeading ? record.headingLevel >= 1 && record.headingLevel <= 6
                                                   : record.headingLevel == 0,
                "a heading with no level, or a level on what is no heading");
  BN_FUZZ_CHECK(record.align <= bn::epub::StyleAlign::kEnd && record.marker <= bn::epub::StyleMarker::kUpperRoman &&
                    record.lineHeight.kind <= bn::epub::StyleLineHeight::Kind::kLength,
                "an alignment, a marker or a kind of line height that there is not");
  BN_FUZZ_CHECK(record.hasMarker ||
                    (record.marker == bn::epub::StyleMarker::kNone && record.number == 0 && !record.markerFromBook),
                "a marker's number on a block that has no marker");
  BN_FUZZ_CHECK(record.outerMarkers <= bn::epub::kMostOuterMarkers && (record.hasMarker || record.outerMarkers == 0),
                "more outer markers than a block keeps, or outer markers on a block with no marker of its own");
  for (std::size_t i = 0; i < record.outer.size(); ++i) {
    const bn::epub::BlockOuterMarker& outer = record.outer.at(i);
    BN_FUZZ_CHECK(
        i < record.outerMarkers
            ? outer.marker != bn::epub::StyleMarker::kNone && outer.marker <= bn::epub::StyleMarker::kUpperRoman
            : outer.marker == bn::epub::StyleMarker::kNone && outer.number == 0 && outer.offset.IsZero(),
        "an outer marker that is none or that there is not, or one past those the block has");
    said.Add(std::uint32_t{std::to_underlying(outer.marker)} + (static_cast<std::uint32_t>(outer.number) << 4U));
    Add(outer.offset, said);
  }
  BN_FUZZ_CHECK(record.centred || record.width.IsZero(), "a width on a block that is not centred");
  BN_FUZZ_CHECK(record.hasFirstLetter || !record.firstLetterFloated, "a first letter floated that there is not");
  BN_FUZZ_CHECK(
      record.kind != BlockKind::kRule || (!record.hasMarker && !record.hasFirstLetter && !record.beginsFloated),
      "a rule with a marker, a first letter or floated text");
  if (record.inCell) {
    BN_FUZZ_CHECK(record.rowSpan >= 1 && record.columnSpan >= 1 && record.tableDepth >= 1 &&
                      record.tableDepth <= bn::epub::DocumentBlocks::kMostOpenTables,
                  "a cell's span of nothing, or its table no depth or deeper than are followed");
  } else {
    BN_FUZZ_CHECK(record.table == 0 && record.row == 0 && record.column == 0 && record.rowSpan == 1 &&
                      record.columnSpan == 1 && !record.headerCell && record.tableDepth == 0,
                  "where a cell is, on a block in none");
  }
  said.Add(record.table + (std::uint32_t{record.row} << 16U));
  said.Add(record.column + (std::uint32_t{record.rowSpan} << 16U) + (std::uint32_t{record.columnSpan} << 24U));
  said.Add((record.inCell ? 1U : 0U) + (record.headerCell ? 2U : 0U) + (std::uint32_t{record.tableDepth} << 8U));
  said.Add(std::uint32_t{std::to_underlying(record.kind)} + (std::uint32_t{record.headingLevel} << 4U) +
           (std::uint32_t{std::to_underlying(record.align)} << 8U) +
           (std::uint32_t{std::to_underlying(record.marker)} << 12U) +
           (std::uint32_t{std::to_underlying(record.lineHeight.kind)} << 16U) +
           (std::uint32_t{record.quoteDepth} << 20U));
  said.Add((record.alignFromBook ? 1U : 0U) + (record.rightToLeft ? 2U : 0U) + (record.spacesAsWritten ? 4U : 0U) +
           (record.sizeFromBook ? 8U : 0U) + (record.lineHeightFromBook ? 16U : 0U) + (record.hasIndent ? 32U : 0U) +
           (record.indentFromBook ? 64U : 0U) + (record.marginLeftFromBook ? 128U : 0U) +
           (record.marginRightFromBook ? 256U : 0U) + (record.spaceBeforeFromBook ? 512U : 0U) +
           (record.breakBefore ? 1024U : 0U) + (record.keepWithNext ? 2048U : 0U) +
           (record.keepWithNextFromBook ? 4096U : 0U) + (record.keepTogether ? 8192U : 0U) +
           (record.floated ? 16384U : 0U) + (record.centred ? 32768U : 0U) + (record.hasMarker ? 65536U : 0U) +
           (record.markerFromBook ? 131072U : 0U) + (record.hasFirstLetter ? 262144U : 0U) +
           (record.firstLetterFloated ? 524288U : 0U) + (record.beginsFloated ? 1048576U : 0U) +
           (record.note ? 2097152U : 0U) + (std::uint32_t{record.listDepth} << 24U));
  BN_FUZZ_CHECK(record.keepWithPrevious || !record.keepWithPreviousFromBook,
                "the book's keep with the block before, on a block that is not kept with it");
  said.Add((record.keepWithPrevious ? 1U : 0U) + (record.keepWithPreviousFromBook ? 2U : 0U));
  said.Add(record.size + (std::uint32_t{record.lineHeight.multiple} << 16U));
  said.Add(static_cast<std::uint32_t>(record.number));
  Add(record.lineHeight.length, said);
  Add(record.indent, said);
  Add(record.marginLeft, said);
  Add(record.marginRight, said);
  Add(record.spaceBefore, said);
  Add(record.width, said);
  if (record.hasFirstLetter) {
    CheckText(record.firstLetter, stack, said);
  }
}

// Checks the change that a call of DocumentBlocks reported against what the
// header promises. `open` is whether a block was open before the call, and
// the function sets it to whether one is open after it. `element` is
// whether the call was for an element, since only an element can end a
// block. `floated` is whether the open block began floated.
void CheckChange(const bn::epub::BlockChange& change, const bn::epub::DocumentBlocks& blocks, bool element, bool& open,
                 bool& floated, Said& said) {
  BN_FUZZ_CHECK(!change.ends || (open && element),
                "a block ends where none is open, or where no element opens or closes");
  open = open && !change.ends;
  floated = floated && !change.ends;
  BN_FUZZ_CHECK(!change.empty || (!open && element && !change.begins),
                "an empty item's block where a block is open, or where no element closes");
  if (change.empty) {
    const bn::epub::BlockRecord& record = blocks.Record();
    CheckRecord(record, blocks.Styles(), said);
    BN_FUZZ_CHECK((record.kind == bn::epub::BlockKind::kListItem || record.kind == bn::epub::BlockKind::kHeading) &&
                      record.hasMarker && record.marker != bn::epub::StyleMarker::kNone,
                  "an empty item's block that is not an item's, or has no marker");
  }
  BN_FUZZ_CHECK(!change.begins || !open, "a block begins where one is open");
  if (change.begins) {
    open = true;
    CheckRecord(blocks.Record(), blocks.Styles(), said);
    floated = blocks.Record().beginsFloated;
  }
  BN_FUZZ_CHECK(blocks.HasBlock() == open, "whether a block is open is not what the calls said");
  BN_FUZZ_CHECK((!change.lineEnds && !change.shown) || open, "a line ends, or something is shown, in no block");
  BN_FUZZ_CHECK(!change.floatEnds || (open && floated), "floated text ends in a block that did not begin with any");
  floated = floated && !change.floatEnds;
  said.Add((change.ends ? 1U : 0U) + (change.begins ? 2U : 0U) + (change.lineEnds ? 4U : 0U) +
           (change.floatEnds ? 8U : 0U) + (change.shown ? 16U : 0U) + (change.empty ? 32U : 0U));
}

void Walk(const std::vector<Step>& steps, const CssRules& rules, CssCascade& cascade, bn::epub::StyleStack& stack,
          bn::epub::DocumentBlocks& blocks, std::size_t styleLevels, bn::test::CssReference* reference, bool secondWalk,
          Said& said, Said& changes);

// Walks the document with a cascade over `rules`, with a style stack beside
// it that keeps `styleLevels` open elements, and with a DocumentBlocks that
// keeps as many; and walks it a second time if DocumentBlocks needs that. If
// `reference` is given, the function runs it beside the cascade, and the two
// must agree.
Said Go(const CssRules& rules, std::span<const std::uint8_t> sheets, const std::vector<Step>& steps,
        std::size_t cascadeBytes, std::size_t styleLevels, bn::test::CssReference* reference) {
  std::vector<std::uint8_t> memory(cascadeBytes);
  CssCascade cascade(rules, memory);
  cascade.Begin(sheets);
  if (reference != nullptr) {
    reference->Begin({sheets.begin(), sheets.end()}, cascade.Levels());
  }
  // The stack's memory, exact to the byte, so that a write past it is caught.
  std::vector<std::uint8_t> styleMemory(
      styleLevels == 0 ? 0 : bn::epub::StyleStack::kLanguagesBytes + (styleLevels * bn::epub::StyleStack::kLevelBytes));
  bn::epub::StyleStack stack(styleMemory);
  BN_FUZZ_CHECK(stack.Levels() == styleLevels,
                "the stack of styles keeps another number of elements than it has room for");
  stack.Begin();
  std::vector<std::uint8_t> blocksMemory(styleLevels == 0 ? 0
                                                          : bn::epub::StyleStack::kLanguagesBytes +
                                                                (styleLevels * bn::epub::DocumentBlocks::kLevelBytes));
  bn::epub::DocumentBlocks blocks(blocksMemory);
  BN_FUZZ_CHECK(blocks.Levels() == styleLevels,
                "what finds the blocks keeps another number of elements than it has room for");
  blocks.Begin();
  Said said;
  // The changes that DocumentBlocks reported in the first walk, without the
  // records, and the reversed lists it left out.
  Said firstChanges;
  std::uint32_t firstListsLeftOut = 0;
  for (bool second = false;; second = true) {
    Said changes;
    Walk(steps, rules, cascade, stack, blocks, styleLevels, reference, second, said, changes);
    if (second) {
      // The second walk numbers some items otherwise, and changes nothing else.
      BN_FUZZ_CHECK(changes.digest == firstChanges.digest && blocks.ListsLeftOut() == firstListsLeftOut,
                    "what finds the blocks reports other blocks, or leaves out other lists, in its second walk");
      break;
    }
    if (!blocks.NeedsAgain()) {
      break;
    }
    firstChanges = changes;
    firstListsLeftOut = blocks.ListsLeftOut();
    cascade.Begin(sheets);
    if (reference != nullptr) {
      reference->Begin({sheets.begin(), sheets.end()}, cascade.Levels());
    }
    stack.Begin();
    blocks.BeginAgain();
  }
  for (std::size_t kind = 0; kind < bn::epub::kStyleLeftOutKinds; ++kind) {
    said.Add(stack.LeftOut(static_cast<bn::epub::StyleLeftOut>(kind)));
  }
  return said;
}

// One walk through the document, for Go(): `secondWalk` is true for the
// second walk of DocumentBlocks. `changes` receives the changes that
// DocumentBlocks reports, without the records.
void Walk(const std::vector<Step>& steps, const CssRules& rules, CssCascade& cascade, bn::epub::StyleStack& stack,
          bn::epub::DocumentBlocks& blocks, std::size_t styleLevels, bn::test::CssReference* reference, bool secondWalk,
          Said& said, Said& changes) {
  bool blockOpen = false;
  bool blockFloated = false;
  std::vector<bool> nothing;  // For each open element, whether it or one it is inside has display `none`.
  // For each open element, whether it is shown and is a drawing or inside one;
  // and, for the outermost open drawing, whether something inside it was left
  // out, and whether a picture inside it was shown.
  std::vector<bool> drawing;
  bool drawingDropped = false;
  bool drawingPictured = false;
  std::uint32_t drawingsLeftOut = 0;
  // For each open element, what hides what is directly inside it, where an
  // element nested deeper than the levels kept has the values of the deepest
  // kept element: `visibility`, `opacity`, and a font size of zero, which
  // hides only text.
  struct Hiding {
    bool invisible = false;
    bool transparent = false;
    bool noSize = false;
  };
  std::vector<Hiding> hiding;
  const auto hidesPicture = [&hiding] {
    return !hiding.empty() && (hiding.back().invisible || hiding.back().transparent);
  };
  const auto hidesText = [&hiding, &hidesPicture] {
    return hidesPicture() || (!hiding.empty() && hiding.back().noSize);
  };
  // For each open element, whether a block that begins inside it is a note's
  // text: whether it or one it is inside is a note, where an element nested
  // deeper than the levels kept has the values of the deepest kept element.
  std::vector<bool> notes;
  const auto inNote = [&notes] { return !notes.empty() && notes.back(); };
  std::uint32_t tooDeep = 0;
  // Adds the change that a call reported, without the record, to `changes`.
  const auto add = [&changes](const bn::epub::BlockChange& change) {
    changes.Add((change.ends ? 1U : 0U) + (change.begins ? 2U : 0U) + (change.lineEnds ? 4U : 0U) +
                (change.floatEnds ? 8U : 0U) + (change.shown ? 16U : 0U) + (change.empty ? 32U : 0U));
  };
  for (const Step& step : steps) {
    if (step.text || step.picture) {
      const bool hidden = (!nothing.empty() && nothing.back()) || (step.picture ? hidesPicture() : hidesText());
      const bool inDrawing = !drawing.empty() && drawing.back();
      const bool blank = step.picture ? false : step.name.find_first_not_of(" \t\n\r\f") == std::string::npos;
      const bool was = blockOpen;
      const bn::epub::BlockChange change = step.picture ? blocks.Picture() : blocks.Text(step.name);
      BN_FUZZ_CHECK(blocks.Work() <= bn::epub::DocumentBlocks::MostWorkFor(0, step.name.size(), blocks.Levels()),
                    "text took more work of what finds the blocks than the most it says");
      CheckChange(change, blocks, false, blockOpen, blockFloated, said);
      add(change);
      BN_FUZZ_CHECK(!change.begins || blocks.Record().note == inNote(),
                    "a block that begins at text is a note's text where it is not inside a note, or the reverse");
      BN_FUZZ_CHECK(!change.lineEnds && !change.floatEnds, "a line or floated text ends at text");
      if (hidden || (inDrawing && step.text)) {
        BN_FUZZ_CHECK(!change.begins && !change.shown,
                      "what is hidden or inside something that is nothing, or a "
                      "drawing's text, is shown");
        BN_FUZZ_CHECK(!step.text || blocks.InNothing(), "text that is not shown is not said to be in nothing");
        drawingDropped = drawingDropped || (!hidden && !blank);
      } else if (blank) {
        BN_FUZZ_CHECK(!change.begins && change.shown == was, "white space begins a block, or is shown in none");
      } else {
        BN_FUZZ_CHECK(change.shown && change.begins == !was, "text or a picture is not part of a block");
        drawingPictured = drawingPictured || inDrawing;
        const bn::epub::TextStyle now = blocks.TextNow();
        Said scratch;
        CheckText(now, blocks.Styles(), scratch);
        said.Add(scratch.digest);
      }
      continue;
    }
    if (!step.opens) {
      cascade.Close();
      const std::size_t open = stack.Depth();
      stack.Close();
      BN_FUZZ_CHECK(stack.Depth() == (open == 0 ? 0 : open - 1),
                    "an element closed and the stack of styles does not count it so");
      const bool hidden = !nothing.empty() && nothing.back();
      // The outermost drawing closes: one that is in no other.
      const bool drawingCloses =
          !drawing.empty() && drawing.back() && (drawing.size() == 1 || !drawing[drawing.size() - 2]);
      const bn::epub::BlockChange change = blocks.Close();
      BN_FUZZ_CHECK(blocks.Depth() == stack.Depth(), "what finds the blocks counts other elements open than there are");
      BN_FUZZ_CHECK(blocks.Work() <= bn::epub::DocumentBlocks::MostWorkFor(0, 0, blocks.Levels()),
                    "a closing took more work of what finds the blocks than the most it says");
      CheckChange(change, blocks, true, blockOpen, blockFloated, said);
      add(change);
      BN_FUZZ_CHECK(!hidden || (!change.ends && !change.floatEnds), "what is nothing ends a block as it closes");
      BN_FUZZ_CHECK(!change.begins && !change.lineEnds && !change.shown, "a closing begins something");
      BN_FUZZ_CHECK(!change.empty || !hidesText(), "an item whose text is hidden shows its marker");
      if (drawingCloses && (drawingDropped || (!drawingPictured && !hidesPicture()))) {
        ++drawingsLeftOut;
      }
      BN_FUZZ_CHECK(blocks.DrawingsLeftOut() == drawingsLeftOut,
                    "the drawings left out are not those with something not shown in them, or with no picture");
      if (!nothing.empty()) {
        nothing.pop_back();
        notes.pop_back();
        hiding.pop_back();
      }
      if (!drawing.empty()) {
        drawing.pop_back();
      }
      if (reference != nullptr) {
        reference->Close();
      }
      continue;
    }
    std::vector<const char*> pairs;
    pairs.reserve((2 * step.attributes.size()) + 1);
    for (const auto& [name, value] : step.attributes) {
      pairs.push_back(name.c_str());
      pairs.push_back(value.c_str());
    }
    pairs.push_back(nullptr);
    const bn::epub::XmlAttributes attributes(pairs.data());
    // The attributes as a parser would report them, and as the code reads
    // them: each name and value ends at its first zero byte.
    std::vector<std::pair<std::string, std::string>> given;
    given.reserve(attributes.Count());
    for (std::size_t i = 0; i < attributes.Count(); ++i) {
      given.emplace_back(attributes.Name(i), attributes.Value(i));
    }
    const std::size_t open = cascade.Depth();
    const std::uint32_t tooManyTests = cascade.TooManyTests();
    CssStyle style;
    CssStyle firstLetter;
    cascade.Open(step.name, attributes, style, firstLetter);
    BN_FUZZ_CHECK(cascade.Depth() == open + 1, "an element opened and the cascade does not count it open");
    std::size_t bytes = step.name.size();
    for (const auto& [name, value] : given) {
      bytes += name.size() + value.size();
    }
    BN_FUZZ_CHECK(cascade.Work() <= CssCascade::MostWorkFor(rules.Names(), rules.Nodes(), rules.Selectors(),
                                                            attributes.Count(), bytes, open),
                  "an element took more work than the most there can be");
    BN_FUZZ_CHECK(cascade.TooManyTests() == tooManyTests ||
                      (cascade.TooManyTests() == tooManyTests + 1 && cascade.Work() >= CssCascade::kMostTestWork),
                  "an element is counted for tests not made that its tests' work allows, or is counted twice");
    CheckValues(style);
    CheckValues(firstLetter);
    said.Add(style);
    said.Add(firstLetter);
    {
      const std::size_t deep = stack.Depth();
      bn::epub::ElementStyle element;
      stack.Open(step.name, attributes, style, firstLetter, element);
      BN_FUZZ_CHECK(stack.Depth() == deep + 1, "an element opened and the stack of styles does not count it open");
      BN_FUZZ_CHECK(stack.Work() <= bn::epub::StyleStack::MostWorkFor(attributes.Count()),
                    "an element took more work of the stack of styles than the most it says");
      tooDeep += deep >= styleLevels ? 1 : 0;
      BN_FUZZ_CHECK(stack.LeftOut(bn::epub::StyleLeftOut::kTooDeep) == tooDeep,
                    "the elements too deep to keep are not counted as they came");
      BN_FUZZ_CHECK(
          stack.Languages() <= bn::epub::StyleStack::kMaxLanguages && (styleLevels != 0 || stack.Languages() == 0),
          "more languages are kept than there is room for");
      for (std::size_t language = 1; language <= stack.Languages(); ++language) {
        const std::string_view tag = stack.Language(static_cast<std::uint8_t>(language));
        BN_FUZZ_CHECK(!tag.empty() && tag.size() <= bn::epub::StyleStack::kMaxLanguageBytes,
                      "a language's tag is empty, or longer than one may be");
        (void)bn::fuzz::Touch(tag);
      }
      const bool insideNothing = !nothing.empty() && nothing.back();
      CheckElement(element, firstLetter, insideNothing, stack, said);
      nothing.push_back(insideNothing || element.display == bn::epub::StyleDisplay::kNone);
      Hiding hides = hiding.empty() ? Hiding{} : hiding.back();
      if (!nothing.back()) {
        if (style.Has(CssProperty::kVisibility) &&
            style[CssProperty::kVisibility].keyword != bn::epub::CssKeyword::kInherit) {
          const bn::epub::CssKeyword word = style[CssProperty::kVisibility].keyword;
          hides.invisible = word != bn::epub::CssKeyword::kVisible && word != bn::epub::CssKeyword::kInitial;
        }
        hides.transparent = hides.transparent || (style.Has(CssProperty::kOpacity) &&
                                                  style[CssProperty::kOpacity].kind == CssValue::Kind::kLength &&
                                                  style[CssProperty::kOpacity].number == 0);
        hides.noSize = element.text.size == 0;
        BN_FUZZ_CHECK(element.invisible == hides.invisible && element.transparent == hides.transparent,
                      "an element is hidden where nothing hides it, or the reverse");
      }
      hiding.push_back(deep < styleLevels ? hides : hiding.empty() ? Hiding{} : hiding.back());
      // A drawing begins at an `svg` that is shown; a line end or a rule in
      // one is left out.
      const bool inDrawing = !drawing.empty() && drawing.back();
      const bool shown = !nothing.back();
      // An `svg` with or without a prefix, tested here apart from IsDrawing().
      const std::string_view unprefixed = step.name.find(':') == std::string::npos
                                              ? std::string_view(step.name)
                                              : std::string_view(step.name).substr(step.name.rfind(':') + 1);
      const bool svg = Named(unprefixed, "svg");
      if (shown && !inDrawing && svg) {
        drawingDropped = false;
        drawingPictured = false;
      }
      drawing.push_back(shown && (inDrawing || svg));
      const bool br = Named(step.name, "br");
      drawingDropped = drawingDropped || (shown && inDrawing && br && !hidesText()) ||
                       (shown && inDrawing && Named(step.name, "hr") && !hidesPicture());
      notes.push_back(inNote() || (deep < styleLevels && MarksNote(given)));

      // Where the stack keeps the element, what it passes on is what it
      // reported for the element.
      if (element.display != bn::epub::StyleDisplay::kNone && deep < styleLevels) {
        bn::epub::ElementStyle passes;
        stack.Passes(deep, passes);
        BN_FUZZ_CHECK(passes.text == element.text && passes.align == element.align &&
                          passes.alignFromBook == element.alignFromBook && passes.hasIndent == element.hasIndent &&
                          passes.indent == element.indent && passes.indentFromBook == element.indentFromBook &&
                          passes.lineHeight == element.lineHeight &&
                          passes.lineHeightFromBook == element.lineHeightFromBook && passes.marker == element.marker &&
                          passes.markerFromBook == element.markerFromBook &&
                          passes.rightToLeft == element.rightToLeft && passes.whiteSpace == element.whiteSpace &&
                          passes.noQuotes == element.noQuotes && passes.invisible == element.invisible &&
                          passes.transparent == element.transparent,
                      "what an open element is said to pass on is not what was said of it as it opened");
        BN_FUZZ_CHECK(stack.After(deep) == element.after,
                      "what an open element generates after its content is not what was said of it as it opened");
      }
      // An element that the stack does not store, or that is not shown,
      // generates nothing, at its start or at its end.
      if (deep >= styleLevels || element.display == bn::epub::StyleDisplay::kNone) {
        BN_FUZZ_CHECK(element.before == bn::epub::StyleQuote::kNone && element.after == bn::epub::StyleQuote::kNone &&
                          stack.After(deep) == bn::epub::StyleQuote::kNone,
                      "an element too deep to keep, or not shown, generates a quote");
      }

      // DocumentBlocks reports the same for the element, and what its header
      // promises holds for the rest.
      bn::epub::ElementStyle again;
      const bool was = blockOpen;
      const bn::epub::BlockChange change = blocks.Open(step.name, attributes, style, firstLetter, again);
      BN_FUZZ_CHECK(blocks.Depth() == stack.Depth(), "what finds the blocks counts other elements open than there are");
      BN_FUZZ_CHECK(blocks.Work() <= bn::epub::DocumentBlocks::MostWorkFor(attributes.Count(), 0, blocks.Levels()),
                    "an element took more work of what finds the blocks than the most it says");
      Said one;
      Said two;
      CheckElement(element, firstLetter, insideNothing, stack, one);
      CheckElement(again, firstLetter, insideNothing, blocks.Styles(), two);
      BN_FUZZ_CHECK(one.digest == two.digest,
                    "what finds the blocks says something else of an element than the stack of styles");
      CheckChange(change, blocks, true, blockOpen, blockFloated, said);
      add(change);
      // A `br` or an `hr` begins a block as it opens, inside itself.
      BN_FUZZ_CHECK(!change.begins || blocks.Record().note == inNote(),
                    "a block that begins at an element is a note's text where it is not inside a note, or the reverse");
      BN_FUZZ_CHECK(!secondWalk || !blocks.NeedsAgain(), "what finds the blocks needs a third walk");
      BN_FUZZ_CHECK(!nothing.back() || (!change.ends && !change.begins && !change.lineEnds),
                    "what is nothing ends or begins a block as it opens");
      BN_FUZZ_CHECK(!inDrawing || (!change.begins && !change.lineEnds),
                    "a line end or a rule in a drawing begins a block or ends a line");
      BN_FUZZ_CHECK(
          !br || !shown || inDrawing || (change.begins == (!was && !hidesText()) && change.lineEnds == blockOpen),
          "a line end begins a block though it is hidden, or ends no line of an open block");
      BN_FUZZ_CHECK(!change.mayEnd || !hidesText(), "a line may end at something hidden");
      BN_FUZZ_CHECK(!change.floatEnds && !change.shown, "floated text ends, or text is shown, as an element opens");
    }
    if (reference != nullptr) {
      CssStyle plain;
      CssStyle plainFirstLetter;
      reference->Open(step.name, given, plain, plainFirstLetter);
      // The reference makes every test of an element's attributes. Where the
      // cascade does not, the two can differ on that element and on every
      // element after it, whose rules may test it.
      const bool alike = cascade.TooManyTests() == 0;
      BN_FUZZ_CHECK(!alike || bn::test::CssReference::Same(style, plain),
                    "the cascade gives an element something else than the plain working-out does");
      BN_FUZZ_CHECK(!alike || bn::test::CssReference::Same(firstLetter, plainFirstLetter),
                    "the cascade gives a first letter something else than the plain working-out does");
    }
  }
  BN_FUZZ_CHECK(cascade.Depth() == 0, "the document ended and the cascade has an element open");
  said.Add(blocks.DrawingsLeftOut());
}

void CheckTable(const CssRules& rules, std::size_t bytes) {
  BN_FUZZ_CHECK(rules.Bytes() <= std::max<std::size_t>(bytes, 2) && rules.Capacity() <= CssRules::kMaxBytes,
                "the table says it holds more than it has room for");
  BN_FUZZ_CHECK(rules.Nodes() <= CssRules::kMaxNodes && rules.Sheets() <= CssRules::kMaxSheets,
                "the table has more nodes or sheets than it takes");
  BN_FUZZ_CHECK(rules.Selectors() >= rules.Rules(), "a rule is kept that has no selector");
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const unsigned choices = input.Byte();
  const std::span<const std::uint8_t> rest = input.Rest();
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): bytes, as the characters they are.
  std::string_view text(reinterpret_cast<const char*>(rest.data()), rest.size());

  // The sheets, then the document.
  std::vector<std::string_view> sheets;
  while (sheets.size() < kMostSheets) {
    const std::size_t zero = text.find('\0');
    if (zero == std::string_view::npos) {
      break;
    }
    std::string_view sheet = text;
    sheet.remove_suffix(text.size() - zero);
    sheets.push_back(sheet);
    text.remove_prefix(zero + 1);
  }
  const std::vector<Step> steps = StepsOf(text);

  const std::size_t tableBytes = kTableBytes[choices & 3U];
  const std::size_t cascadeBytes = kCascadeBytes[(choices >> 2U) & 3U];
  const std::size_t styleLevels = kStyleLevels[(choices >> 6U) & 3U];
  std::vector<std::uint8_t> memory(tableBytes);
  CssRules rules(memory);
  bn::test::CssReference reference;

  // Reads all but the last sheet, records the table's position, and then
  // reads the last sheet.
  std::vector<std::uint8_t> numbers;
  CssRules::Place place;
  std::size_t bytesBefore = 0;
  for (std::size_t i = 0; i < sheets.size(); ++i) {
    if (i + 1 == sheets.size()) {
      place = rules.Here();
      bytesBefore = rules.Bytes();
    }
    std::uint8_t number = 0xFF;
    BN_FUZZ_CHECK(rules.BeginSheet(number) && number == i, "a sheet was not begun, or not given the next number");
    Read(sheets[i], rules);
    rules.EndSheet();
    CheckTable(rules, tableBytes);
    reference.BeginSheet();
    Read(sheets[i], reference);
    reference.EndSheet();
    numbers.push_back(number);
  }
  const bool whole = rules.LeftOutForRoom() == 0 && rules.LeftOutForNodes() == 0;

  // The order in which the document receives the sheets: as they were read,
  // in reverse, or with the first repeated at the end; or with the first
  // left out and a number that belongs to no sheet added.
  std::vector<std::uint8_t> given = numbers;
  switch ((choices >> 4U) & 3U) {
    case 1:
      std::ranges::reverse(given);
      break;
    case 2:
      if (!given.empty()) {
        given.push_back(given.front());
      }
      break;
    case 3:
      if (!given.empty()) {
        given.erase(given.begin());
      }
      given.push_back(200);
      break;
    default:
      break;
  }

  const Said all = Go(rules, given, steps, cascadeBytes, styleLevels, whole ? &reference : nullptr);
  BN_FUZZ_CHECK(Go(rules, given, steps, cascadeBytes, styleLevels, nullptr).digest == all.digest,
                "a document gone through again came to something else");

  // Rolls the table back to before the last sheet. The table is as it was,
  // and produces for the document what a table that never read that sheet
  // produces.
  if (!sheets.empty()) {
    rules.BackTo(place);
    CheckTable(rules, tableBytes);
    BN_FUZZ_CHECK(rules.Bytes() == bytesBefore && rules.Sheets() == sheets.size() - 1,
                  "a table taken back is not the size it was");
    const Said back = Go(rules, given, steps, cascadeBytes, styleLevels, nullptr);

    std::vector<std::uint8_t> otherMemory(tableBytes);
    CssRules other(otherMemory);
    for (std::size_t i = 0; i + 1 < sheets.size(); ++i) {
      std::uint8_t number = 0;
      (void)other.BeginSheet(number);
      Read(sheets[i], other);
      other.EndSheet();
    }
    BN_FUZZ_CHECK(other.Bytes() == rules.Bytes() && other.Names() == rules.Names() && other.Nodes() == rules.Nodes() &&
                      other.Rules() == rules.Rules() && other.Selectors() == rules.Selectors(),
                  "a table taken back does not hold what one never told of the last sheet holds");
    const Said never = Go(other, given, steps, cascadeBytes, styleLevels, nullptr);
    BN_FUZZ_CHECK(back.digest == never.digest,
                  "a table taken back says something else of a document than one never told of the last sheet");

    // The table then reads the sheet again, with the same result as the
    // first time.
    std::uint8_t number = 0xFF;
    BN_FUZZ_CHECK(rules.BeginSheet(number) && number == sheets.size() - 1, "a table taken back does not take a sheet");
    Read(sheets.back(), rules);
    rules.EndSheet();
    const Said again = Go(rules, given, steps, cascadeBytes, styleLevels, nullptr);
    BN_FUZZ_CHECK(again.digest == all.digest,
                  "a sheet read again after the table was taken back came to something else");
  }
  return 0;
}
