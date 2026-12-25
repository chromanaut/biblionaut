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

// Stores a book's rules, and computes what they set for each element.
//
// CssRules stores the rules that a CssReader reports, from all of a book's
// sheets, in one block of memory that the caller provides. A CssReader
// receives it as its handler.
//
// CssCascade walks a document alongside its parser. Its caller reports
// each element to it as the element opens and closes, and the cascade
// returns what the rules set for that element: for each property, the
// value of the declaration that wins by CSS's own ordering. A document
// receives the sheets it references, in the order it references them, and
// the cascade skips the rules of every other sheet in the table.
//
// For one property of one element, the first of these that differs
// decides which declaration wins:
//
//   1. a declaration marked `!important` over one that is not;
//   2. the element's own `style` attribute over any rule;
//   3. the selector that ranks higher (CssSelector::specificity);
//   4. the sheet that comes later in the document's list;
//   5. what was written later in the sheet.
//
// The cascade returns values as the sheets wrote them, and computes
// nothing from them: it returns a value of `inherit`, an em or a size of
// "larger" unchanged. What an element inherits from its parent is for the
// code that keeps the styles of the open elements to compute.
//
// The cascade stores none of a document except a few bytes for each open
// element, which record the rules' selectors that the element and the
// element before it could be part of (see CssCascade). So a selector may
// test anything about an element's ancestors and the elements before it,
// however many: "hgroup > h2 + p + p".

namespace bn::epub {

// What the rules set for one element: for each property that any
// declaration set, the value that won.
struct CssStyle {
  // In CssProperty's order. An entry is meaningful only if Has() reports
  // the property as set.
  std::array<CssValue, kCssProperties> values{};
  // A bit for each property that was set, the first property's the lowest.
  std::uint64_t set = 0;
  // A shift past the type's last bit is undefined, so `set` needs a wider
  // type before CssProperty has more properties than it has bits.
  static_assert(kCssProperties <= std::numeric_limits<decltype(set)>::digits);

  bool Has(CssProperty property) const noexcept { return ((set >> unsigned{std::to_underlying(property)}) & 1U) != 0; }
  const CssValue& operator[](CssProperty property) const noexcept { return values[std::to_underlying(property)]; }
};

// The rules of a book's sheets.
//
// To add a sheet, call BeginSheet(), then report the sheet's rules to the
// table, as CssReader::Read(source, rules) does, then call EndSheet(). The
// table ignores an `@import` and anything that CssReader skipped.
//
// The table stores everything in the caller's block, and each name once:
// about 12 bytes for a selector, 4 for a declaration, and the name's length
// plus 6 for each distinct name. When a rule sets one property more than
// once, the table keeps only the declaration that would win. In 520 books
// that averages about 48 bytes a rule, 4 KB for the rules of a book at the
// median and 24 KB for the book with the most.
//
// If a rule does not fit, the table leaves out the whole rule and counts
// it, and the rules before it stay unchanged. It does the same with a rule
// that would push the table past kMaxNodes (below). It does not count a rule
// for which the caller reports no selector, since no element could use it: a
// caller that knows which selectors a document can use withholds the others
// (DocumentSheets, epub/document_sheets.h).
//
// Used by one task at a time.
class CssRules final : public CssHandler {
 public:
  // The most sheets a table holds. One book of 520 had 18.
  static constexpr std::size_t kMaxSheets = 64;
  // The most distinct conditions, or nodes, that selectors can test on the
  // elements around the one they style: on an ancestor, or on an element
  // before it. "div.note" in "div.note > p" and in "div.note p + p" is one
  // such node, and "p" in the second another. Each costs a CssCascade two
  // bits for every open element. One book of 520 had 141.
  static constexpr std::size_t kMaxNodes = 255;
  // The most of the block that the table uses: it stores places in 16 bits.
  static constexpr std::size_t kMaxBytes = 65535;

  // `memory` must stay alive and untouched as long as this is.
  explicit CssRules(std::span<std::uint8_t> memory) noexcept;

  CssRules(const CssRules&) = delete;
  CssRules& operator=(const CssRules&) = delete;
  ~CssRules() = default;

  // Forgets every sheet.
  void Clear() noexcept;

  // Begins a sheet, whose rules follow. Sets `sheet` to the number that
  // identifies the sheet to CssCascade::Begin(). Returns false, and begins
  // nothing, if the table already has kMaxSheets sheets or a sheet has
  // begun and not ended.
  [[nodiscard]] bool BeginSheet(std::uint8_t& sheet) noexcept;
  // Ends the sheet, once all its rules have been reported. Leaves out a
  // rule that is still being reported.
  void EndSheet() noexcept;

  // A place to return to: BackTo() discards every sheet and rule added
  // since Here() returned it. That is how the table keeps a document's own
  // rules, from its `<style>` elements, only while the document is being
  // read. Do not call either between BeginSheet() and EndSheet(). A place
  // is invalid once the table has been taken back past it, or cleared:
  // pass BackTo() only a place that Here() returned, while the table below
  // that place is unchanged.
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

  // What the table holds.
  std::size_t Sheets() const noexcept { return sheets_; }
  std::uint32_t Rules() const noexcept { return rules_; }
  std::uint32_t Selectors() const noexcept { return selectors_; }
  std::size_t Names() const noexcept { return names_; }
  std::size_t Nodes() const noexcept { return nodes_; }
  // How much of the block is in use, and how much there is.
  std::size_t Bytes() const noexcept;
  std::size_t Capacity() const noexcept { return size_; }
  // Rules left out since the table was created or cleared: for lack of
  // room, and for lack of nodes.
  std::uint32_t LeftOutForRoom() const noexcept { return leftOutForRoom_; }
  std::uint32_t LeftOutForNodes() const noexcept { return leftOutForNodes_; }

  // The calls that a CssReader makes.
  void OnRuleBegin() noexcept override;
  void OnSelector(const CssSelector& selector) noexcept override;
  void OnDeclaration(const CssDeclaration& declaration) noexcept override;
  void OnRuleEnd() noexcept override;
  void OnImport(std::string_view url) noexcept override;
  void OnDropped(CssDropped dropped, std::string_view text) noexcept override;

 private:
  friend class CssCascade;

  // Why the table will leave out the rule being reported, if it will.
  enum class LeftOut : std::uint8_t { kNo, kRoom, kNodes };

  std::uint16_t Load(std::size_t at) const noexcept;
  // The place stored at `place`, which belongs to something added before
  // the thing at `place`, and so is lower; 0 if it is not lower. So a walk
  // from each thing to the one before it this way always ends.
  std::uint16_t Older(std::uint16_t place) const noexcept;
  void Store(std::size_t at, std::uint16_t value) noexcept;
  // Whether there is room for `bytes` more.
  bool Fits(std::size_t bytes) const noexcept;
  void Push8(std::uint8_t value) noexcept;
  void Push16(std::uint16_t value) noexcept;

  // Where the table stores the place of the `index`-th name, in order.
  std::size_t IndexAt(std::size_t index) const noexcept;
  std::string_view NameAt(std::uint16_t name) const noexcept;
  // Returns the name's place, or 0 if the table does not have it. With
  // `lowered`, it treats uppercase letters in `text` as the lowercase
  // letters that the table stores. Adds to `work` each name that it looks at,
  // and each byte of `text` that it compares with one.
  std::uint16_t Find(std::string_view text, bool lowered, std::size_t& index, std::uint64_t& work) const noexcept;
  // Returns the name's place, adding it if it is new; 0 if there is no room.
  std::uint16_t Intern(std::string_view text) noexcept;

  // Writes `compound` at `out`, which has room for kMaxCompoundBytes, in
  // the form that the table stores, and returns its length. Returns 0 if
  // there is no room for one of its names.
  std::size_t Encode(const CssCompound& compound, std::span<std::uint8_t> out) noexcept;
  // Sets `node` to the number of the node for `compound` after the node
  // `prev` (kNoNode for none), adding the node if it is new. Returns false
  // if there is no room, or no number left: `leftOut_` records which.
  bool NodeFor(const CssCompound& compound, std::uint8_t prev, std::uint8_t& node) noexcept;
  void LeaveOut(LeftOut why) noexcept;

  std::uint8_t* memory_ = nullptr;
  std::size_t size_ = 0;     // Of the block, as much as the table uses.
  std::uint16_t top_ = 0;    // Where the next thing stored goes.
  std::uint16_t names_ = 0;  // How many names. Their places are stored in order at the block's end.
  std::uint16_t nodes_ = 0;
  std::uint16_t newestNode_ = 0;  // The place of the node added last; each stores the place of the one before.
  std::uint16_t keyless_ = 0;     // The newest selector tried on every element, whatever its name, id and classes.
  std::uint8_t sheets_ = 0;
  std::uint32_t rules_ = 0;
  std::uint32_t selectors_ = 0;
  std::uint32_t leftOutForRoom_ = 0;
  std::uint32_t leftOutForNodes_ = 0;

  // The sheet and the rule being reported.
  bool inSheet_ = false;
  bool inRule_ = false;
  // Whether the rule has a selector for an element or its first letter, and
  // whether it has one for a `::before` or an `::after`.
  bool ruleStyles_ = false;
  bool ruleGenerates_ = false;
  bool ruleOffered_ = false;  // The caller has reported a selector of the rule.
  LeftOut leftOut_ = LeftOut::kNo;
  Place ruleStart_;
  std::uint8_t sheet_ = 0;
  std::uint16_t rule_ = 0;  // The place of the rule's record.
  std::uint16_t ruleSelectors_ = 0;
  // What the rule has set so far: for each property, the declaration that
  // would win among those reported.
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

// Computes what the rules set for the elements of one document.
//
// Call Begin() once for a document, then Open() and Close() for each of
// its elements as its parser reports them, in document order.
//
// For each open element, it keeps two sets of bits, with a bit for each of
// the table's nodes: one set records which nodes the element matches, and
// the other records which nodes the last element to close inside it
// matched. That is LevelBytes() for each open element, out of the memory
// that the cascade was given. An element nested deeper than the memory
// allows still receives the rules that test nothing about the elements
// around it, which are most rules, and the cascade counts it.
//
// While the cascade walks the document, nothing may roll the rules back
// past where they stood at Begin(), or clear them. The cascade ignores
// rules added after Begin() until the next Begin().
//
// Used by one task at a time.
class CssCascade final {
 public:
  // The most classes of one element that the cascade considers: it
  // ignores any written after those. One element in 520 books had 10.
  static constexpr std::size_t kMaxClasses = 16;

  // The work that testing the attributes of one element may do, counted as
  // Work() counts it. Once the tests have done this much, no further test of an
  // attribute passes for that element, in a node or in a selector, and
  // TooManyTests() counts the element. Everything that tests no attribute still
  // applies. The selectors' tests come first, so which of them the cascade makes
  // depends only on the element, the table and the sheets that the document
  // receives. No element of the books in `corpus/` needs a thousandth of this,
  // and an ESP32-C3 at 160 MHz does it in less than half a second (calculated).
  static constexpr std::uint64_t kMostTestWork = 1000000;

  // The most work that one Open() can do, counted as Work() counts it: in
  // a table of `names` names, `nodes` nodes and `selectors` selectors, for
  // an element with `attributes` attributes, inside `open` open elements.
  // `bytes` is the length of the element's name and of its attributes' names
  // and values together. Each thing that Open() looks at counts one, and so
  // does each byte that it compares or searches, and each byte of an attribute
  // that a test reads to find where its name or its value ends.
  //
  // Open() looks up the element's name, its id and each of its classes
  // among the table's names, halving the range at each probe. A probe
  // compares each byte of what it looks up at most once. Then Open()
  // tests every node on the element, and every selector that could style
  // it. Each makes at most 8 tests of the element's attributes, a selector
  // looks at each open element once for each of its parts, and a selector
  // that matches the element sets each property at most once. A test reads
  // each byte of the attributes once, and compares it at most
  // core::kMostComparedPerByte times, however long the value is that the
  // selector asks for. All the tests together do less work than kMostTestWork
  // before the last of them begins.
  //
  // The count leaves out the parsing of the element's own `style`
  // attribute, whose time is proportional to the attribute's length. It also
  // leaves out looking for the colon in an attribute's name, which reads each
  // of the name's bytes at most once a test.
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

  // `memory` holds what the cascade keeps of the open elements. It must
  // stay alive and untouched as long as this is. So must `rules`.
  CssCascade(const CssRules& rules, std::span<std::uint8_t> memory) noexcept;

  CssCascade(const CssCascade&) = delete;
  CssCascade& operator=(const CssCascade&) = delete;
  ~CssCascade() = default;

  // A document begins, with no element open. `sheets` lists the sheets
  // that the document receives, by the numbers that CssRules::BeginSheet()
  // returned for them. The rules of the first apply first, and so lose to
  // those of the later ones. Begin() skips a number that is no sheet's.
  void Begin(std::span<const std::uint8_t> sheets) noexcept;

  // An element opens. Sets `style` to what the rules and the element's own
  // `style` attribute set for it, and `firstLetter` to what the rules set
  // for its first letter ("p::first-letter"). Of the rules for its
  // `::before` and `::after`, it reads only `content`, which it returns in
  // `style` as CssProperty::kBeforeContent and kAfterContent. For a list of
  // font families, it returns the family class that the list resolves to,
  // not the names.
  void Open(std::string_view name, const XmlAttributes& attributes, CssStyle& style, CssStyle& firstLetter) noexcept;
  // Closes the element that opened last and has not closed yet.
  void Close() noexcept;

  // How many elements are open.
  std::size_t Depth() const noexcept { return depth_; }
  // How many bytes the cascade keeps for each open element, with the rules
  // as they were at Begin(), and how many open elements it has room for.
  std::size_t LevelBytes() const noexcept { return 2 * maskBytes_; }
  std::size_t Levels() const noexcept { return levels_; }
  // How many elements of this document opened deeper than that.
  std::uint32_t TooDeep() const noexcept { return tooDeep_; }
  // How many elements of this document had more classes than kMaxClasses.
  std::uint32_t TooManyClasses() const noexcept { return tooManyClasses_; }
  // How many elements of this document had tests of attributes left that
  // kMostTestWork did not allow.
  std::uint32_t TooManyTests() const noexcept { return tooManyTests_; }

  // The work the last Open() did, and the most any has done for this
  // document: never more than MostWorkFor() returns.
  std::uint64_t Work() const noexcept { return work_; }
  std::uint64_t MostWork() const noexcept { return mostWork_; }

 private:
  // What is known of the element that is opening.
  struct Element {
    std::uint16_t name =
        0;  // The places of its name and its id among the table's names; 0 if the table does not have them.
    std::uint16_t id = 0;
    std::array<std::uint16_t, kMaxClasses> classes{};
    std::size_t classCount = 0;
    const XmlAttributes* attributes = nullptr;
  };
  // What decides between two declarations of one property: the greater
  // wins.
  using Rank = std::uint64_t;
  struct Ranks {
    std::array<Rank, kCssProperties> of{};
  };

  std::span<std::uint8_t> Self(std::size_t level) noexcept;
  std::span<std::uint8_t> LastChild(std::size_t level) noexcept;
  // Whether the compound stored at `at` matches the element. Sets `length`
  // to the number of bytes that the compound occupies.
  bool Matches(std::size_t at, const Element& element, std::size_t& length) noexcept;
  bool Asks(std::size_t at, const XmlAttributes& attributes) noexcept;
  // Whether the parts of a selector that test the elements around the one
  // it styles all match: `count` steps stored at `at`.
  bool StepsMatch(std::size_t at, std::size_t count) noexcept;
  void Try(std::uint16_t chain, const Element& element, CssStyle& style, Ranks& ranks, CssStyle& firstLetter,
           Ranks& firstLetterRanks) noexcept;
  // Sets in `style` what the declarations stored at `declarations` set
  // for the part of an element that `pseudoElement` names.
  void Apply(std::uint16_t declarations, Rank rank, CssPseudoElement pseudoElement, CssStyle& style,
             Ranks& ranks) const noexcept;

  const CssRules& rules_;
  std::span<std::uint8_t> memory_;
  std::array<std::uint8_t, CssRules::kMaxSheets>
      order_{};                // Each sheet's position in this document, from 1; 0 for a sheet it did not receive.
  std::uint16_t top_ = 0;      // Where the rules ended at Begin(): the cascade ignores anything stored after it.
  std::size_t nodes_ = 0;      // How many nodes there were then.
  std::size_t maskBytes_ = 0;  // The number of bytes that hold a bit for each of them.
  std::size_t levels_ = 0;
  std::size_t depth_ = 0;
  // Whether an element comes before the next one to open, in the same
  // parent: whether the last thing to happen was that an element closed. No
  // element comes before one that has no parent, as for `+`.
  bool afterSibling_ = false;
  std::uint32_t tooDeep_ = 0;
  std::uint32_t tooManyClasses_ = 0;
  std::uint32_t tooManyTests_ = 0;
  bool testsLeftOut_ = false;   // For the element that is opening.
  std::uint64_t testWork_ = 0;  // The work of its tests of attributes, which Open() then adds to `work_`.
  std::uint64_t work_ = 0;
  std::uint64_t mostWork_ = 0;
};

}  // namespace bn::epub
