#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>
#include <utility>

#include "core/text_search.h"
#include "epub/css.h"
#include "epub/xml.h"

// Stores a book's rules, and finds the values that they set for each element of
// a document. docs/css-cascade.md describes both classes.
//
// CssRules is a table of the rules that CssReader reports. CssCascade walks a
// document alongside its parser, and returns the winning value of each property
// for each element. It returns the values as CssReader reported them, such as
// `inherit` or `1.5em`: StyleStack resolves them (epub/style_stack.h).

namespace bn::epub {

// The winning values for one element, or for its first letter: one for each
// property that a declaration sets.
struct CssStyle {
  // In the order of CssProperty. Only the values for which Has() returns true
  // are valid.
  std::array<CssValue, kCssProperties> values{};
  // A bit for each property that has a value. The first property has the lowest
  // bit.
  std::uint64_t set = 0;
  // If this fails, `set` needs a wider type.
  static_assert(kCssProperties <= std::numeric_limits<decltype(set)>::digits);

  bool Has(CssProperty property) const noexcept { return ((set >> unsigned{std::to_underlying(property)}) & 1U) != 0; }
  const CssValue& operator[](CssProperty property) const noexcept { return values[std::to_underlying(property)]; }
};

// The rules of a book's sheets, in the caller's memory.
//
// To add a sheet, call BeginSheet(), pass this table to CssReader::Read() as the
// handler, and call EndSheet(). The table ignores every `@import`.
//
// If a rule does not fit, or would bring the table to more than kMaxNodes nodes,
// the table leaves out the whole rule and counts it. The earlier rules stay
// unchanged. The table does not count a rule for which the caller reports no
// selector: DocumentSheets withholds the selectors that a document cannot use
// (epub/document_sheets.h).
//
// Used by one task at a time.
class CssRules final : public CssHandler {
 public:
  // The most sheets in a table.
  static constexpr std::size_t kMaxSheets = 64;
  // The most nodes in a table. A node is a distinct condition that selectors
  // test on an ancestor or an earlier sibling: "div.note" in "div.note > p" and
  // in "div.note p" is one node. CssCascade needs two bits for each node for
  // every open element.
  static constexpr std::size_t kMaxNodes = 255;
  // The most memory that a table uses, because its offsets have 16 bits.
  static constexpr std::size_t kMaxBytes = 65535;

  // `memory` must outlast this object.
  explicit CssRules(std::span<std::uint8_t> memory) noexcept;

  CssRules(const CssRules&) = delete;
  CssRules& operator=(const CssRules&) = delete;
  ~CssRules() = default;

  // Removes every sheet.
  void Clear() noexcept;

  // Begins a sheet, and sets `sheet` to its number for CssCascade::Begin().
  // Returns false if the table already has kMaxSheets sheets, or if the last
  // sheet has not ended.
  [[nodiscard]] bool BeginSheet(std::uint8_t& sheet) noexcept;
  // Ends the sheet. Discards a rule that has not ended.
  void EndSheet() noexcept;

  // The position of the table's end, which Here() returns. BackTo() discards
  // every sheet and rule that the table added after it, such as the rules of a
  // document's own `<style>` elements. Do not call either function between
  // BeginSheet() and EndSheet(). Clear(), and BackTo() with an earlier Place,
  // make a Place invalid.
  struct Place {
    std::uint16_t top = 0;
    std::uint16_t names = 0;
    std::uint16_t nodes = 0;
    std::uint8_t sheets = 0;
    std::uint32_t rules = 0;
    std::uint32_t selectors = 0;
  };
  Place Here() const noexcept;
  void BackTo(const Place& place) noexcept;

  // The contents of the table.
  std::size_t Sheets() const noexcept { return sheets_; }
  std::uint32_t Rules() const noexcept { return rules_; }
  std::uint32_t Selectors() const noexcept { return selectors_; }
  std::size_t Names() const noexcept { return names_; }
  std::size_t Nodes() const noexcept { return nodes_; }
  // The bytes in use, and the bytes that the table can use.
  std::size_t Bytes() const noexcept;
  std::size_t Capacity() const noexcept { return size_; }
  // The rules left out since the last Clear(), for lack of memory and for lack
  // of nodes.
  std::uint32_t LeftOutForRoom() const noexcept { return leftOutForRoom_; }
  std::uint32_t LeftOutForNodes() const noexcept { return leftOutForNodes_; }

  // CssReader calls these.
  void OnRuleBegin() noexcept override;
  void OnSelector(const CssSelector& selector) noexcept override;
  void OnDeclaration(const CssDeclaration& declaration) noexcept override;
  void OnRuleEnd() noexcept override;
  void OnImport(std::string_view url) noexcept override;
  void OnDropped(CssDropped dropped, std::string_view text) noexcept override;

 private:
  friend class CssCascade;

  // The reason to leave out the current rule, if there is one.
  enum class LeftOut : std::uint8_t { kNo, kRoom, kNodes };

  std::uint16_t Load(std::size_t at) const noexcept;
  // Returns the offset stored at `place`, which links to an older item, or 0 if
  // it is not lower than `place`. So a walk along these links always ends.
  std::uint16_t Older(std::uint16_t place) const noexcept;
  void Store(std::size_t at, std::uint16_t value) noexcept;
  // Returns whether `bytes` more fit.
  bool Fits(std::size_t bytes) const noexcept;
  void Push8(std::uint8_t value) noexcept;
  void Push16(std::uint16_t value) noexcept;

  // Returns where the table stores the offset of the `index`-th name.
  std::size_t IndexAt(std::size_t index) const noexcept;
  std::string_view NameAt(std::uint16_t name) const noexcept;
  // Returns the offset of a name, or 0 if the table does not have the name. Sets
  // `index` to the name's position in name order, or to the position where a new
  // name belongs. If `lowered`, reads `text` as lowercase. Adds to `work` each
  // name that it looks at and each byte of `text` that it compares.
  std::uint16_t Find(std::string_view text, bool lowered, std::size_t& index, std::uint64_t& work) const noexcept;
  // Returns the offset of a name, and adds the name if it is new. Returns 0 if
  // it does not fit.
  std::uint16_t Intern(std::string_view text) noexcept;

  // Writes `compound` to `out` in the table's format, and returns its length, or
  // 0 if one of its names does not fit in the table. `out` must have
  // kMaxCompoundBytes.
  std::size_t Encode(const CssCompound& compound, std::span<std::uint8_t> out) noexcept;
  // Sets `node` to the number of the node for `compound` directly after the node
  // `prev` (kNoNode for none), and adds the node if it is new. Returns false and
  // sets `leftOut_` if the node does not fit.
  bool NodeFor(const CssCompound& compound, std::uint8_t prev, std::uint8_t& node) noexcept;
  void LeaveOut(LeftOut why) noexcept;

  std::uint8_t* memory_ = nullptr;
  std::size_t size_ = 0;     // The bytes of the block that the table can use.
  std::uint16_t top_ = 0;    // The offset at which the table adds the next item.
  std::uint16_t names_ = 0;  // The number of names. Their offsets are at the end of the block, in name order.
  std::uint16_t nodes_ = 0;
  std::uint16_t newestNode_ = 0;  // The offset of the newest node. Each node links to the previous one.
  std::uint16_t keyless_ = 0;     // The newest selector without an element name, an ID, or a class.
  std::uint8_t sheets_ = 0;
  std::uint32_t rules_ = 0;
  std::uint32_t selectors_ = 0;
  std::uint32_t leftOutForRoom_ = 0;
  std::uint32_t leftOutForNodes_ = 0;

  // The current sheet and rule.
  bool inSheet_ = false;
  bool inRule_ = false;
  // Whether the rule has a selector for an element or its first letter, and
  // whether it has one for a `::before` or an `::after`.
  bool ruleStyles_ = false;
  bool ruleGenerates_ = false;
  bool ruleOffered_ = false;  // Whether the caller reported a selector of the rule.
  LeftOut leftOut_ = LeftOut::kNo;
  Place ruleStart_;
  std::uint8_t sheet_ = 0;
  std::uint16_t rule_ = 0;  // The offset of the rule.
  std::uint16_t ruleSelectors_ = 0;
  // For each property, the winning declaration of the rule so far.
  struct Setting {
    bool set = false;
    bool important = false;
    CssValue::Kind kind = CssValue::Kind::kKeyword;
    CssKeyword keyword = CssKeyword::kNone;
    CssUnit unit = CssUnit::kNumber;
    CssFamilyClass familyClass = CssFamilyClass::kUnset;
    std::int32_t number = 0;
  };
  std::array<Setting, kCssProperties> settings_{};
};

// Finds the values that the rules set for the elements of one document.
//
// Call Begin() for a document, and then Open() and Close() for each element, in
// document order.
//
// The cascade needs LevelBytes() of its memory for each open element, and
// TooDeep() counts the elements that do not fit. If an element's parent does not
// fit, the element gets only the rules that test the element alone.
//
// During a document, do not call CssRules::Clear(), and do not call
// CssRules::BackTo() with a Place before the table's end at Begin(). The cascade
// ignores rules that the caller adds after Begin().
//
// Used by one task at a time.
class CssCascade final {
 public:
  // The most classes of one element that the cascade tests. It ignores the rest.
  static constexpr std::size_t kMaxClasses = 16;

  // The budget for the attribute tests of one element, in the units of Work().
  // When the tests have used it, every further test fails for that element, and
  // TooManyTests() counts the element. Rules without attribute tests still
  // apply. The cascade tests the selectors before the nodes, so the element's
  // depth does not change which selectors' tests fit in the budget.
  static constexpr std::uint64_t kMostTestWork = 1000000;

  // Returns the most work that one Open() can do, in the units of Work(). The
  // table has `names` names, `nodes` nodes, and `selectors` selectors. The
  // element has `attributes` attributes, and is inside `open` open elements.
  // `bytes` is the length of its name and of all its attributes together.
  //
  // The bound is the sum of these parts:
  // - a binary search for the name, the ID, and each class;
  // - a test of each node and selector, with at most kMaxAttributes attribute
  //   tests each, or the budget kMostTestWork and the one test that exceeds it;
  // - for each selector, a look at each open element for each of its parts, and
  //   one assignment of each property.
  //
  // An attribute test reads each byte of the attributes once, and compares it at
  // most core::kMostComparedPerByte times.
  //
  // The bound leaves out the parsing of the `style` attribute, whose time is
  // proportional to its length. It also leaves out the search for the colon in
  // an attribute's name, which reads each byte of the name at most once a test.
  static constexpr std::uint64_t MostWorkFor(std::size_t names, std::size_t nodes, std::size_t selectors,
                                             std::size_t attributes, std::size_t bytes, std::size_t open) noexcept {
    std::uint64_t looks = 1;
    for (std::size_t left = names; left > 0; left /= 2) {
      ++looks;
    }
    const std::uint64_t test = attributes + ((1 + core::kMostComparedPerByte) * static_cast<std::uint64_t>(bytes));
    const std::uint64_t tests = std::min<std::uint64_t>(
        static_cast<std::uint64_t>(nodes + selectors) * CssReader::kMaxAttributes * test, kMostTestWork + test);
    return (looks * (kMaxClasses + 2 + static_cast<std::uint64_t>(bytes))) + tests + nodes +
           (selectors * (1 + (CssReader::kMaxCompounds * static_cast<std::uint64_t>(open)) + kCssProperties));
  }

  // `rules` and `memory` must outlast this object. `memory` holds the record of
  // the open elements.
  CssCascade(const CssRules& rules, std::span<std::uint8_t> memory) noexcept;

  CssCascade(const CssCascade&) = delete;
  CssCascade& operator=(const CssCascade&) = delete;
  ~CssCascade() = default;

  // Begins a document. `sheets` has the numbers of its sheets from
  // CssRules::BeginSheet(), in the order of the document, so a later sheet wins
  // over an earlier one. Begin() skips an unknown number.
  void Begin(std::span<const std::uint8_t> sheets) noexcept;

  // Opens an element. Sets `style` to the values for the element, including its
  // `style` attribute, and `firstLetter` to the values for its first letter.
  // The `content` of its `::before` and `::after` is in `style`, as
  // CssProperty::kBeforeContent and kAfterContent.
  void Open(std::string_view name, const XmlAttributes& attributes, CssStyle& style, CssStyle& firstLetter) noexcept;
  // Closes the innermost open element.
  void Close() noexcept;

  // The number of open elements.
  std::size_t Depth() const noexcept { return depth_; }
  // The bytes that the cascade needs for each open element, and the number of
  // open elements for which it has memory.
  std::size_t LevelBytes() const noexcept { return 2 * maskBytes_; }
  std::size_t Levels() const noexcept { return levels_; }
  // The number of elements in this document that did not fit in the memory.
  std::uint32_t TooDeep() const noexcept { return tooDeep_; }
  // The number of elements in this document with more than kMaxClasses classes.
  std::uint32_t TooManyClasses() const noexcept { return tooManyClasses_; }
  // The number of elements in this document whose tests exceeded kMostTestWork.
  std::uint32_t TooManyTests() const noexcept { return tooManyTests_; }

  // The work of the last Open(), and the most work of any Open() in this
  // document. One unit is an item that Open() looks at, or a byte that it reads
  // or compares.
  std::uint64_t Work() const noexcept { return work_; }
  std::uint64_t MostWork() const noexcept { return mostWork_; }

 private:
  // The element that is opening, with its names as offsets in the table.
  struct Element {
    std::uint16_t name =
        0;  // 0 if the table does not have the name, and the same for `id`. `classes` has only names in the table.
    std::uint16_t id = 0;
    std::array<std::uint16_t, kMaxClasses> classes{};
    std::size_t classCount = 0;
    const XmlAttributes* attributes = nullptr;
  };
  // The precedence of a declaration: the higher one wins.
  using Rank = std::uint64_t;
  struct Ranks {
    std::array<Rank, kCssProperties> of{};
  };

  std::span<std::uint8_t> Self(std::size_t level) noexcept;
  std::span<std::uint8_t> LastChild(std::size_t level) noexcept;
  // Returns whether the compound at `at` matches the element, and sets `length`
  // to the compound's length in bytes.
  bool Matches(std::size_t at, const Element& element, std::size_t& length) noexcept;
  bool Asks(std::size_t at, const XmlAttributes& attributes) noexcept;
  // Returns whether the open elements match the `count` steps at `at`.
  bool StepsMatch(std::size_t at, std::size_t count) noexcept;
  void Try(std::uint16_t chain, const Element& element, CssStyle& style, Ranks& ranks, CssStyle& firstLetter,
           Ranks& firstLetterRanks) noexcept;
  // Applies the declarations at `declarations` to `style`, for the part of the
  // element that `pseudoElement` names.
  void Apply(std::uint16_t declarations, Rank rank, CssPseudoElement pseudoElement, CssStyle& style,
             Ranks& ranks) const noexcept;

  const CssRules& rules_;
  std::span<std::uint8_t> memory_;
  std::array<std::uint8_t, CssRules::kMaxSheets>
      order_{};                // The position of each sheet in this document, from 1. 0 for a sheet that is not in it.
  std::uint16_t top_ = 0;      // The end of the table at Begin(). The cascade ignores everything after it.
  std::size_t nodes_ = 0;      // The number of nodes at Begin().
  std::size_t maskBytes_ = 0;  // The bytes for a set of bits with one bit for each node.
  std::size_t levels_ = 0;
  std::size_t depth_ = 0;
  // Whether the next element to open has a previous sibling. That is so if the
  // last call was a Close(), except for the outermost element.
  bool afterSibling_ = false;
  std::uint32_t tooDeep_ = 0;
  std::uint32_t tooManyClasses_ = 0;
  std::uint32_t tooManyTests_ = 0;
  bool testsLeftOut_ = false;   // Whether the current element exceeded kMostTestWork.
  std::uint64_t testWork_ = 0;  // The work of the current element's attribute tests, which Open() adds to `work_`.
  std::uint64_t work_ = 0;
  std::uint64_t mostWork_ = 0;
};

}  // namespace bn::epub
