#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "epub/css.h"
#include "epub/css_rules.h"
#include "epub/style_values.h"
#include "epub/xml.h"

namespace bn::epub {

// How an element is displayed (CSS `display`).
enum class StyleDisplay : std::uint8_t {
  kNone,      // Not at all, and its descendants are not displayed either.
  kInline,    // As part of a line.
  kBlock,     // On separate lines.
  kListItem,  // As a block that is an item of a list.
};

// The side to which an element floats.
enum class StyleFloat : std::uint8_t { kNone, kLeft, kRight };

// The quotation mark that an element generates before or after its content (CSS
// `content`). kNoOpen and kNoClose show no mark, but still count toward how
// deeply quotations are nested.
enum class StyleQuote : std::uint8_t {
  kNone,
  kOpen,     // `open-quote`
  kClose,    // `close-quote`
  kNoOpen,   // `no-open-quote`
  kNoClose,  // `no-close-quote`
};

// How the importer treats an element's white space (CSS `white-space`). The
// lines of every kind wrap.
enum class StyleWhiteSpace : std::uint8_t {
  kCollapsed,  // Each run becomes one space: `normal` and `nowrap`.
  kLineEnds,   // The line ends stay, and each run of other white space becomes one space: `pre-line`.
  kAsWritten,  // All of it stays as written: `pre`, `pre-wrap`, and `break-spaces`.
};

// The case of an element's letters (CSS `text-transform`).
enum class StyleTransform : std::uint8_t {
  kNone,        // As the book writes them.
  kUppercase,   // Each letter in uppercase.
  kLowercase,   // Each letter in lowercase.
  kCapitalize,  // The first letter of each word in titlecase, and the rest as the book writes them.
};

// The text style of an element. The importer converts it to a RunStyle
// (epub/segment.h), whose size is relative to the block's size, and whose
// language number is one that the chapter assigns.
struct TextStyle {
  std::uint16_t bits = 0;      // kTextBold and the other bits of epub/style_values.h.
  std::uint16_t fromBook = 0;  // For each of those bits, whether the book declared its value.
  CssFamilyClass family = CssFamilyClass::kUnset;
  bool familyFromBook = false;
  std::uint32_t familyKey = 0;  // CssFamilyKey of the first family that the book names.
  // The number of the language, for StyleStack::Language(). 0 if no element
  // declares one.
  std::uint8_t language = 0;
  StyleTransform transform = StyleTransform::kNone;
  // The space added after each character, in thousandths of the reader's text
  // size. A negative value moves characters closer together.
  std::int16_t letterSpacing = 0;
  // In thousandths of the reader's text size. 0 hides the text.
  std::uint16_t size = 1000;
  bool sizeFromBook = false;

  friend bool operator==(const TextStyle&, const TextStyle&) = default;
};

// The distance from one line to the next.
struct StyleLineHeight {
  enum class Kind : std::uint8_t {
    kUnset,     // The reader's setting: no declaration, or `normal`.
    kMultiple,  // A multiple of the font size.
    kLength,
  };
  Kind kind = Kind::kUnset;
  std::uint16_t multiple = 0;  // For kMultiple, in thousandths.
  StyleLength length;          // For kLength.

  friend bool operator==(const StyleLineHeight&, const StyleLineHeight&) = default;
};

// The indexes of the four sides, in the order of CssProperty.
inline constexpr std::size_t kStyleTop = 0;
inline constexpr std::size_t kStyleRight = 1;
inline constexpr std::size_t kStyleBottom = 2;
inline constexpr std::size_t kStyleLeft = 3;

// The computed style of an element. A member whose name ends in `FromBook`
// records whether the book declared the value, rather than HTML's defaults for
// the element type.
struct ElementStyle {
  StyleDisplay display = StyleDisplay::kInline;

  // The inherited values.
  TextStyle text;
  StyleAlign align = StyleAlign::kUnset;
  bool alignFromBook = false;
  bool hasIndent = false;  // Whether the book declared the first-line indent, here or where it is inherited from.
  StyleLength indent;
  bool indentFromBook = false;
  StyleLineHeight lineHeight;
  bool lineHeightFromBook = false;
  StyleMarker marker = StyleMarker::kDisc;
  bool markerFromBook = false;
  bool rightToLeft = false;
  StyleWhiteSpace whiteSpace = StyleWhiteSpace::kCollapsed;
  bool invisible = false;    // `visibility: hidden` or `collapse`. A descendant can become visible again.
  bool transparent = false;  // `opacity: 0`, on this element or an ancestor.

  // Return whether the page shows a picture that is this element or is directly
  // inside the element, and whether it shows text directly inside the element.
  bool ShowsPictures() const noexcept { return !invisible && !transparent; }
  bool ShowsText() const noexcept { return ShowsPictures() && text.size != 0; }

  // The values from here on are not inherited.
  //
  // The arrays and the bits have an entry for each side, by kStyleTop and the
  // other indexes. The bit of kStyleTop is the lowest.
  std::array<StyleLength, 4> margin{};
  std::array<StyleLength, 4> padding{};
  std::uint8_t marginFromBook = 0;
  std::uint8_t paddingFromBook = 0;
  bool marginLeftAuto = false;
  bool marginRightAuto = false;
  bool hasWidth = false;
  StyleLength width;
  bool hasHeight = false;
  StyleLength height;
  // The sides along which the page shows a line, only the top and the bottom. A
  // side is in bordersFromBook if the book declared anything about its border,
  // or hid the line together with the element.
  std::uint8_t borders = 0;
  std::uint8_t bordersFromBook = 0;
  StyleFloat floated = StyleFloat::kNone;
  bool breakBefore = false;       // A new page begins before the element.
  bool breakAfter = false;        // A new page begins after the element.
  bool keepWithPrevious = false;  // No page break between the element and the previous one.
  bool keepWithNext = false;      // No page break between the element and the next one.
  bool keepTogether = false;      // No page break inside the element.
  bool keepWithNextFromBook = false;

  // The text style of the first letter, if the book has a rule for it
  // (`p::first-letter`). A rule that floats the letter requests a drop cap.
  bool hasFirstLetter = false;
  TextStyle firstLetter;
  bool firstLetterFloated = false;

  // The quotation marks that the element generates before and after its content.
  // The caller counts how deeply quotations are nested, and chooses the
  // characters.
  StyleQuote before = StyleQuote::kNone;
  StyleQuote after = StyleQuote::kNone;
  // `quotes: none`, which is inherited. The quotes show no marks, but still
  // count toward how deeply quotations are nested.
  bool noQuotes = false;
};

// The kinds of thing that a StyleStack counts because it does not apply them as
// written.
enum class StyleLeftOut : std::uint8_t {
  kTooDeep,       // An element nested deeper than the stack has memory for.
  kPageMargin,    // A margin or a padding of `html` or `body`.
  kInheritOfOwn,  // `inherit` for a property that is not inherited.
  kLanguage,      // A language tag that is too long, or that exceeds kMaxLanguages.
  kNotShown,      // Mathematics, or a ruby annotation, which the stack hides.
  kNowrap,        // `white-space: nowrap`, whose lines wrap.
};

inline constexpr std::size_t kStyleLeftOutKinds = std::size_t{std::to_underlying(StyleLeftOut::kNowrap)} + 1;

// Returns a name for logs, such as "page margin or padding".
const char* StyleLeftOutName(StyleLeftOut kind) noexcept;

// Return names for a tool's output, such as "list-item", "left", and
// "open-quote".
const char* StyleDisplayName(StyleDisplay display) noexcept;
const char* StyleAlignName(StyleAlign align) noexcept;
const char* StyleMarkerName(StyleMarker marker) noexcept;
const char* StyleQuoteName(StyleQuote quote) noexcept;
const char* StyleWhiteSpaceName(StyleWhiteSpace whiteSpace) noexcept;
const char* StyleTransformName(StyleTransform transform) noexcept;

// Computes the complete style of each element of a document. The style combines
// the values that the element inherits, HTML's defaults for its type, and the
// declarations that a CssCascade returns for it. Sizes are relative to the
// reader's text size. docs/element-styles.md explains the rules, and the
// differences from a browser.
//
// Call Begin() once for a document. Then call Open() for each element as the
// parser reports it, and Close() when the element ends.
//
// The stack keeps kLevelBytes for each open element, in the caller's memory.
// It counts what it does not apply as written (LeftOut()). No document or sheet
// can make a call do more work than MostWorkFor() returns.
//
// Used by one task at a time.
class StyleStack final {
 public:
  // The size of the record of one open element.
  static constexpr std::size_t kLevelBytes = 34;
  // The most languages of a document, the longest tag, and the memory for all
  // the tags.
  static constexpr std::size_t kMaxLanguages = 15;
  static constexpr std::size_t kMaxLanguageBytes = 23;
  static constexpr std::size_t kLanguagesBytes = kMaxLanguages * (kMaxLanguageBytes + 1);

  // `memory` needs kLanguagesBytes for the language tags, and kLevelBytes for
  // each open element. It must outlast this object. An element nested deeper
  // than that inherits from the deepest stored element, and the stack counts
  // it. If the memory does not hold even one element, every element has the
  // style of an element without a parent, and no language.
  explicit StyleStack(std::span<std::uint8_t> memory) noexcept;

  StyleStack(const StyleStack&) = delete;
  StyleStack& operator=(const StyleStack&) = delete;
  ~StyleStack() = default;

  // Begins a document, with no element open and every count at zero.
  void Begin() noexcept;

  // Opens an element, and sets `said` to its computed style. `style` and
  // `firstLetter` are the results of CssCascade::Open() for the element.
  void Open(std::string_view name, const XmlAttributes& attributes, const CssStyle& style, const CssStyle& firstLetter,
            ElementStyle& said) noexcept;
  // Closes the most recently opened element that is still open.
  void Close() noexcept;

  // The number of open elements, and the number that the memory can hold.
  std::size_t Depth() const noexcept { return depth_; }
  std::size_t Levels() const noexcept { return levels_; }

  // The next functions describe the open element at `index`, where 0 is the
  // outermost. For an element that is too deep to store, they describe the
  // deepest stored element. If no element at `index` is open, or the stack
  // stores none, they describe the values that an element without a parent
  // inherits.

  // Sets the inherited values in `said` to those that the element passes to its
  // children, and leaves the other values unchanged.
  void Passes(std::size_t index, ElementStyle& said) const noexcept;
  // Returns how many `ul`, `ol`, `menu`, and `dir` lists the element is in,
  // itself included, up to 255.
  std::uint8_t Lists(std::size_t index) const noexcept;
  // Return whether the page shows text and pictures directly inside the
  // element.
  bool ShowsText(std::size_t index) const noexcept;
  bool ShowsPictures(std::size_t index) const noexcept;
  // Returns what the element generates after its content. Call this before
  // Close(). Unlike the functions above, it returns kNone for an element that
  // is too deep to store.
  StyleQuote After(std::size_t index) const noexcept;

  // Returns the tag of the language with this number (TextStyle::language), as
  // the document first writes it. Empty for a number that has no language.
  std::string_view Language(std::uint8_t language) const noexcept;
  std::size_t Languages() const noexcept { return languages_; }

  // Returns the most work that one Open() does for an element with this many
  // attributes. Examining an attribute is one unit, and so is comparing a
  // stored language tag with the element's.
  static constexpr std::uint32_t MostWorkFor(std::size_t attributes) noexcept {
    return static_cast<std::uint32_t>(attributes + kMaxLanguages);
  }
  // The work of the last Open().
  std::uint32_t Work() const noexcept { return work_; }

  // Returns how many things of this kind the stack has counted since Begin().
  std::uint32_t LeftOut(StyleLeftOut kind) const noexcept { return leftOut_[std::to_underlying(kind)]; }

 private:
  struct Level;
  struct Opening;

  Level Load(std::size_t index) const noexcept;
  void Store(std::size_t index, const Level& level) noexcept;
  // Returns the level of the opening element's parent, or of the deepest stored
  // element if the parent is deeper. Returns a level with the default values if
  // the stack stores no element.
  Level Outside() const noexcept;
  // Returns the level that describes the open element at `index` (Passes()).
  Level At(std::size_t index) const noexcept;
  // Returns the number of the language with this tag, which it stores if the
  // tag is new. Returns `outside` if the tag does not fit.
  std::uint8_t LanguageOf(std::string_view tag, std::uint8_t outside) noexcept;
  void Count(StyleLeftOut kind) noexcept { ++leftOut_[std::to_underlying(kind)]; }
  // Returns whether the book declares `inherit` for this property, which must
  // be one that is not inherited, and counts it if so.
  bool CountInherit(const CssStyle& style, CssProperty property) noexcept;

  // The parts of Open(). Inherit() fills `said` with the inherited values, and
  // each part then changes only the values that it is named for. The parts
  // after SetTextOf() may read the text style.
  static void Inherit(const Level& level, ElementStyle& said) noexcept;
  StyleDisplay DisplayOf(const Opening& opening) noexcept;
  // Stores an element that is not displayed, which hides its descendants.
  void OpenHidden(const Opening& opening) noexcept;
  // `text` must hold the values that the element inherits.
  void SetTextOf(const Opening& opening, TextStyle& text) noexcept;
  static void SetAlign(const Opening& opening, ElementStyle& said) noexcept;
  void SetIndent(const Opening& opening, ElementStyle& said) const noexcept;
  void SetLineHeight(const Opening& opening, ElementStyle& said) const noexcept;
  static void SetMarker(const Opening& opening, ElementStyle& said) noexcept;
  static void SetDirection(const Opening& opening, ElementStyle& said) noexcept;
  void SetWhiteSpace(const Opening& opening, ElementStyle& said) noexcept;
  // Sets ElementStyle::invisible and ElementStyle::transparent.
  void SetHiding(const Opening& opening, ElementStyle& said) noexcept;
  void SetQuotes(const Opening& opening, ElementStyle& said) noexcept;
  // Sets the margins and the padding.
  void SetSpace(const Opening& opening, ElementStyle& said) noexcept;
  void SetBorders(const Opening& opening, ElementStyle& said) noexcept;
  // Sets the width, the height, and the side to which the element floats.
  void SetBox(const Opening& opening, ElementStyle& said) noexcept;
  // Sets where a page may end.
  void SetBreaks(const Opening& opening, ElementStyle& said) noexcept;
  void SetFirstLetter(const CssStyle& firstLetter, ElementStyle& said) const noexcept;
  // Returns the level that the stack stores for the element.
  static Level LevelOf(const Opening& opening, const ElementStyle& said) noexcept;

  std::uint8_t* tags_ = nullptr;    // The language tags, each preceded by its length.
  std::uint8_t* memory_ = nullptr;  // The levels.
  std::size_t levels_ = 0;
  std::size_t depth_ = 0;
  std::size_t languages_ = 0;
  std::uint16_t rootSize_ = 1000;  // The font size of the document's root element, for a rem.
  // The depth of an open element that is not displayed and is too deep to
  // store, which hides its descendants. kNotHidden if there is none.
  static constexpr std::size_t kNotHidden = static_cast<std::size_t>(-1);
  std::size_t hiddenFrom_ = kNotHidden;
  std::uint32_t work_ = 0;
  std::array<std::uint32_t, kStyleLeftOutKinds> leftOut_{};
};

}  // namespace bn::epub
